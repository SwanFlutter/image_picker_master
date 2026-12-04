// Prevent Windows.h from defining min/max macros that conflict with std::max/std::min
#define NOMINMAX

#include "image_picker_master_plugin.h"

#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/standard_method_codec.h>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include <map>
#include <filesystem>
#include <fstream>
#include <thread>
#include <mutex>
#include <functional>
#include <objbase.h>   // COM functions
#include <combaseapi.h> // For CoCreateGuid
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wincodec.h>
#include <comdef.h>

#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "rpcrt4.lib")  // UUID library
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "windowscodecs.lib")

using namespace Gdiplus;
namespace image_picker_master {
    namespace fs = std::filesystem;

// static
    void ImagePickerMasterPlugin::RegisterWithRegistrar(
            flutter::PluginRegistrarWindows *registrar) {
        auto channel =
                std::make_unique<flutter::MethodChannel<flutter::EncodableValue>>(
                        registrar->messenger(), "image_picker_master",
                                &flutter::StandardMethodCodec::GetInstance());
        auto plugin = std::make_unique<ImagePickerMasterPlugin>(registrar);
        SetUpPigeonHandlers(registrar->messenger(), plugin.get());
        channel->SetMethodCallHandler(
                [plugin_pointer = plugin.get()](const auto &call, auto result) {
                    plugin_pointer->HandleMethodCall(call, std::move(result));
                });
        registrar->AddPlugin(std::move(plugin));
    }

    void ImagePickerMasterPlugin::SetUpPigeonHandlers(
            flutter::BinaryMessenger* binary_messenger,
            ImagePickerMasterPlugin* plugin) {
        // A static handler keeps the API implementation alive for the lifetime
        // of the registration, matching the generated SetUp contract.
        static PlatformVersionApi api;
        api.set_plugin(plugin);
        ImagePickerMasterPluginApi::SetUp(binary_messenger, &api);
    }

    ImagePickerMasterPlugin::ImagePickerMasterPlugin(flutter::PluginRegistrarWindows *registrar)
            : registrar_(registrar), gdiplusToken_(0), mf_initialized_(false) {
        if (registrar_) {
            // Initialize GDI+
            GdiplusStartupInput gdiplusStartupInput;
            GdiplusStartup(&gdiplusToken_, &gdiplusStartupInput, NULL);

            // Initialize COM
            CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

            // Initialize Media Foundation
            mf_initialized_ = InitializeMediaFoundation();

            // Create a message-only window used to marshal background-thread
            // callbacks back to the platform (UI) thread via PostMessage.
            // WM_APP+1 is our private "run pending callbacks" message.
            WNDCLASSW wc = {};
            wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
                if (msg == WM_APP + 1) {
                    auto* plugin = reinterpret_cast<ImagePickerMasterPlugin*>(
                        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                    if (plugin) {
                        std::vector<std::function<void()>> cbs;
                        {
                            std::lock_guard<std::mutex> lk(plugin->pending_mutex_);
                            cbs.swap(plugin->pending_callbacks_);
                        }
                        for (auto& fn : cbs) fn();
                    }
                    return 0;
                }
                return DefWindowProcW(hwnd, msg, wp, lp);
            };
            wc.hInstance     = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"IPM_DispatchWindow";
            RegisterClassW(&wc);  // may fail if already registered — that is fine
            dispatch_hwnd_ = CreateWindowExW(
                0, L"IPM_DispatchWindow", nullptr, 0,
                0, 0, 0, 0, HWND_MESSAGE, nullptr,
                GetModuleHandleW(nullptr), nullptr);
            if (dispatch_hwnd_) {
                SetWindowLongPtrW(dispatch_hwnd_, GWLP_USERDATA,
                                   reinterpret_cast<LONG_PTR>(this));
            }
        }
    }

    // ── PostToMainThread ───────────────────────────────────────────────────
    // Queue a callback and wake the platform thread via PostMessage.
    // Safe to call from any background std::thread.

    void ImagePickerMasterPlugin::PostToMainThread(std::function<void()> fn) {
        if (!dispatch_hwnd_) {
            fn();
            return;
        }
        {
            std::lock_guard<std::mutex> lk(pending_mutex_);
            pending_callbacks_.push_back(std::move(fn));
        }
        PostMessageW(dispatch_hwnd_, WM_APP + 1, 0, 0);
    }

    ImagePickerMasterPlugin::~ImagePickerMasterPlugin() {
        // Destroy dispatch window first so no more WM_APP+1 arrive
        if (dispatch_hwnd_) {
            DestroyWindow(dispatch_hwnd_);
            dispatch_hwnd_ = nullptr;
        }

        // Drain any pending callbacks that arrived before destroy
        {
            std::lock_guard<std::mutex> lk(pending_mutex_);
            pending_callbacks_.clear();
        }

        // Cleanup temporary files
        CleanupTempFiles();

        // Shutdown Media Foundation
        if (mf_initialized_) {
            ShutdownMediaFoundation();
        }

        // Shutdown GDI+
        if (gdiplusToken_) {
            GdiplusShutdown(gdiplusToken_);
        }

        // Uninitialize COM
        CoUninitialize();
    }

    std::string ImagePickerMasterPlugin::GetPlatformVersion() {
            std::ostringstream version_stream;
            version_stream << "Windows ";
            if (IsWindows10OrGreater()) {
                version_stream << "10+";
            } else if (IsWindows8OrGreater()) {
                version_stream << "8";
            }
            return version_stream.str();
        }

    void ImagePickerMasterPlugin::HandleMethodCall(
            const flutter::MethodCall<flutter::EncodableValue> &method_call,
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {

        const std::string& method_name = method_call.method_name();

        if (method_name == "getPlatformVersion") {
            result->Success(flutter::EncodableValue(GetPlatformVersion()));
        }
        else if (method_name == "pickFiles") {
            const auto* arguments = std::get_if<flutter::EncodableMap>(method_call.arguments());
            if (!arguments) {
                SendError(std::move(result), "INVALID_ARGUMENTS", "Arguments must be a map");
                return;
            }
            PickFiles(*arguments, std::move(result));
        }
        else if (method_name == "capturePhoto") {
            const auto* arguments = std::get_if<flutter::EncodableMap>(method_call.arguments());
            if (!arguments) {
                SendError(std::move(result), "INVALID_ARGUMENTS", "Arguments must be a map");
                return;
            }
            CapturePhoto(*arguments, std::move(result));
        }
        else if (method_name == "clearTemporaryFiles") {
            CleanupTempFiles();
            result->Success(flutter::EncodableValue());
        }
        else if (method_name == "resizeImageForCropper") {
            const auto* arguments = std::get_if<flutter::EncodableMap>(method_call.arguments());
            if (!arguments) {
                SendError(std::move(result), "INVALID_ARGUMENTS", "Arguments must be a map");
                return;
            }
            ResizeImageForCropper(*arguments, std::move(result));
        }
        else if (method_name == "cropImageNative") {
            const auto* arguments = std::get_if<flutter::EncodableMap>(method_call.arguments());
            if (!arguments) {
                SendError(std::move(result), "INVALID_ARGUMENTS", "Arguments must be a map");
                return;
            }
            CropImageNative(*arguments, std::move(result));
        }
        else {
            result->NotImplemented();
        }
    }

    void ImagePickerMasterPlugin::PickFiles(
            const flutter::EncodableMap& arguments,
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {

        std::string file_type = "all";
        bool allow_multiple = false;
        std::vector<std::string> allowed_extensions;
        bool with_data = false;
        bool allow_compression = false;
        int compression_quality = DEFAULT_COMPRESSION_QUALITY;

        // Parse arguments
        auto type_it = arguments.find(flutter::EncodableValue("type"));
        if (type_it != arguments.end() && std::holds_alternative<std::string>(type_it->second)) {
            file_type = std::get<std::string>(type_it->second);
        }

        auto multiple_it = arguments.find(flutter::EncodableValue("allowMultiple"));
        if (multiple_it != arguments.end() && std::holds_alternative<bool>(multiple_it->second)) {
            allow_multiple = std::get<bool>(multiple_it->second);
        }

        auto ext_it = arguments.find(flutter::EncodableValue("allowedExtensions"));
        if (ext_it != arguments.end() && std::holds_alternative<flutter::EncodableList>(ext_it->second)) {
            const auto& ext_list = std::get<flutter::EncodableList>(ext_it->second);
            for (const auto& ext : ext_list) {
                if (std::holds_alternative<std::string>(ext)) {
                    allowed_extensions.push_back(std::get<std::string>(ext));
                }
            }
        }

        auto data_it = arguments.find(flutter::EncodableValue("withData"));
        if (data_it != arguments.end() && std::holds_alternative<bool>(data_it->second)) {
            with_data = std::get<bool>(data_it->second);
        }

        auto comp_it = arguments.find(flutter::EncodableValue("allowCompression"));
        if (comp_it != arguments.end() && std::holds_alternative<bool>(comp_it->second)) {
            allow_compression = std::get<bool>(comp_it->second);
        }

        auto quality_it = arguments.find(flutter::EncodableValue("compressionQuality"));
        if (quality_it != arguments.end() && std::holds_alternative<int>(quality_it->second)) {
            compression_quality = std::get<int>(quality_it->second);
        }

        ShowFilePicker(file_type, allow_multiple, allowed_extensions,
                       with_data, allow_compression, compression_quality,
                       std::move(result));
    }

    void ImagePickerMasterPlugin::CapturePhoto(
            const flutter::EncodableMap& arguments,
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {

        bool allow_compression = false;
        int compression_quality = DEFAULT_COMPRESSION_QUALITY;
        bool with_data = false;

        // Parse arguments
        auto comp_it = arguments.find(flutter::EncodableValue("allowCompression"));
        if (comp_it != arguments.end() && std::holds_alternative<bool>(comp_it->second)) {
            allow_compression = std::get<bool>(comp_it->second);
        }

        auto quality_it = arguments.find(flutter::EncodableValue("compressionQuality"));
        if (quality_it != arguments.end() && std::holds_alternative<int>(quality_it->second)) {
            compression_quality = std::get<int>(quality_it->second);
        }

        auto data_it = arguments.find(flutter::EncodableValue("withData"));
        if (data_it != arguments.end() && std::holds_alternative<bool>(data_it->second)) {
            with_data = std::get<bool>(data_it->second);
        }

        // Create temporary output path for captured photo
        std::string temp_path = CreateTempFilePath("jpg");
        if (temp_path.empty()) {
            SendError(std::move(result), "TEMP_FILE_ERROR", "Failed to create temporary file for camera capture");
            return;
        }

        // Attempt camera capture
        if (CapturePhotoFromCamera(temp_path, allow_compression, compression_quality)) {
            // Process captured photo
            try {
                auto file_info = fs::space(fs::path(temp_path).parent_path());
                uintmax_t file_size = fs::file_size(temp_path);
                std::string file_name = fs::path(temp_path).filename().string();

                flutter::EncodableMap file_map;
                file_map[flutter::EncodableValue("path")] = flutter::EncodableValue(temp_path);
                file_map[flutter::EncodableValue("name")] = flutter::EncodableValue(file_name);
                file_map[flutter::EncodableValue("size")] = flutter::EncodableValue(static_cast<int64_t>(file_size));
                file_map[flutter::EncodableValue("mimeType")] = flutter::EncodableValue("image/jpeg");

                if (with_data) {
                    std::vector<uint8_t> bytes = ReadFileBytes(temp_path);
                    file_map[flutter::EncodableValue("bytes")] = flutter::EncodableValue(bytes);
                } else {
                    file_map[flutter::EncodableValue("bytes")] = flutter::EncodableValue();
                }

                result->Success(flutter::EncodableValue(file_map));
            } catch (const std::exception& e) {
                SendError(std::move(result), "PROCESSING_ERROR",
                         std::string("Error processing captured photo: ") + e.what());
            }
        } else {
            // Detailed camera error
            std::string error_msg = "Failed to capture photo from camera";
            if (!last_camera_error_.empty()) {
                error_msg += ": " + last_camera_error_;
            }
            SendError(std::move(result), "CAMERA_ERROR", error_msg);
        }
    }

    void ImagePickerMasterPlugin::ShowFilePicker(
            const std::string& file_type,
            bool allow_multiple,
            const std::vector<std::string>& allowed_extensions,
            bool with_data,
            bool allow_compression,
            int compression_quality,
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {

        IFileOpenDialog *pFileOpen;

        // Create the FileOpenDialog object
        HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_ALL,
                                      IID_IFileOpenDialog, reinterpret_cast<void**>(&pFileOpen));

        if (SUCCEEDED(hr)) {
            // Set file dialog options
            SetFileDialogOptions(pFileOpen, file_type, allowed_extensions);

            if (allow_multiple) {
                FILEOPENDIALOGOPTIONS options;
                hr = pFileOpen->GetOptions(&options);
                if (SUCCEEDED(hr)) {
                    pFileOpen->SetOptions(options | FOS_ALLOWMULTISELECT);
                }
            }

            // Show the Open dialog box
            hr = pFileOpen->Show(NULL);

            // Get the file name from the dialog box
            if (SUCCEEDED(hr)) {
                if (allow_multiple) {
                    IShellItemArray *pItems;
                    hr = pFileOpen->GetResults(&pItems);
                    if (SUCCEEDED(hr)) {
                        ProcessSelectedFiles(pItems, with_data, allow_compression, compression_quality, std::move(result));
                        pItems->Release();
                    } else {
                        SendError(std::move(result), "PICK_ERROR", "Failed to get selected files");
                    }
                } else {
                    IShellItem *pItem;
                    hr = pFileOpen->GetResult(&pItem);
                    if (SUCCEEDED(hr)) {
                        ProcessSelectedFile(pItem, with_data, allow_compression, compression_quality, std::move(result));
                        pItem->Release();
                    } else {
                        SendError(std::move(result), "PICK_ERROR", "Failed to get selected file");
                    }
                }
            } else {
                // User cancelled the dialog
                result->Success(flutter::EncodableValue());
            }
            pFileOpen->Release();
        } else {
            SendError(std::move(result), "DIALOG_ERROR", "Failed to create file dialog");
        }
    }

    void ImagePickerMasterPlugin::ProcessSelectedFiles(
            IShellItemArray* pItems,
            bool with_data,
            bool allow_compression,
            int compression_quality,
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {

        DWORD count;
        HRESULT hr = pItems->GetCount(&count);

        if (FAILED(hr) || count == 0) {
            result->Success(flutter::EncodableValue());
            return;
        }

        flutter::EncodableList file_list;

        for (DWORD i = 0; i < count; ++i) {
            IShellItem *pItem;
            hr = pItems->GetItemAt(i, &pItem);
            if (SUCCEEDED(hr)) {
                auto file_data = ProcessFileItem(pItem, with_data, allow_compression, compression_quality);
                if (file_data.has_value()) {
                    file_list.push_back(file_data.value());
                }
                pItem->Release();
            }
        }

        if (file_list.empty()) {
            result->Success(flutter::EncodableValue());
        } else {
            result->Success(flutter::EncodableValue(file_list));
        }
    }

    void ImagePickerMasterPlugin::ProcessSelectedFile(
            IShellItem* pItem,
            bool with_data,
            bool allow_compression,
            int compression_quality,
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {

        auto file_data = ProcessFileItem(pItem, with_data, allow_compression, compression_quality);

        if (file_data.has_value()) {
            flutter::EncodableList file_list;
            file_list.push_back(file_data.value());
            result->Success(flutter::EncodableValue(file_list));
        } else {
            SendError(std::move(result), "PROCESSING_ERROR", "Failed to process selected file");
        }
    }

    std::optional<flutter::EncodableValue> ImagePickerMasterPlugin::ProcessFileItem(
            IShellItem* pItem,
            bool with_data,
            bool allow_compression,
            int compression_quality) {

        PWSTR pszFilePath;
        HRESULT hr = pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath);

        if (FAILED(hr)) {
            return std::nullopt;
        }

        // Convert PWSTR to std::string
        std::wstring ws(pszFilePath);
        std::string file_path(ws.begin(), ws.end());
        CoTaskMemFree(pszFilePath);

        try {
            // Get file info
            uintmax_t file_size = fs::file_size(file_path);
            std::string file_name = fs::path(file_path).filename().string();
            std::string extension = GetFileExtension(file_path);
            std::string mime_type = GetMimeType(extension);

            std::string final_path = file_path;

            // Compress image if requested
            if (allow_compression && IsImageFile(file_path)) {
                auto compressed_path = CompressImage(file_path, compression_quality);
                if (compressed_path.has_value()) {
                    final_path = compressed_path.value();
                    file_size = fs::file_size(final_path);
                }
            }

            flutter::EncodableMap file_map;
            file_map[flutter::EncodableValue("path")] = flutter::EncodableValue(final_path);
            file_map[flutter::EncodableValue("name")] = flutter::EncodableValue(file_name);
            file_map[flutter::EncodableValue("size")] = flutter::EncodableValue(static_cast<int64_t>(file_size));
            file_map[flutter::EncodableValue("mimeType")] = flutter::EncodableValue(mime_type);

            if (with_data) {
                std::vector<uint8_t> bytes = ReadFileBytes(final_path);
                file_map[flutter::EncodableValue("bytes")] = flutter::EncodableValue(bytes);
            } else {
                file_map[flutter::EncodableValue("bytes")] = flutter::EncodableValue();
            }

            return flutter::EncodableValue(file_map);

        } catch (const std::exception& e) {
            return std::nullopt;
        }
    }

    void ImagePickerMasterPlugin::ResizeImageForCropper(
            const flutter::EncodableMap& arguments,
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {

        auto path_it = arguments.find(flutter::EncodableValue("path"));
        if (path_it == arguments.end() || !std::holds_alternative<std::string>(path_it->second)) {
            SendError(std::move(result), "INVALID_ARGUMENTS", "path is required");
            return;
        }
        std::string src_path = std::get<std::string>(path_it->second);

        int max_size = 1024;
        auto size_it = arguments.find(flutter::EncodableValue("maxSize"));
        if (size_it != arguments.end() && std::holds_alternative<int>(size_it->second)) {
            max_size = std::get<int>(size_it->second);
        }

        // Shared ownership for raw result pointer — safety guarded by captured raw pointer
        auto shared_result = std::shared_ptr<flutter::MethodResult<flutter::EncodableValue>>(std::move(result));

        std::thread([this, src_path, max_size, shared_result]() {
            std::wstring wsrc(src_path.begin(), src_path.end());
            Bitmap src_bmp(wsrc.c_str());

            if (src_bmp.GetLastStatus() != Ok) {
                PostToMainThread([shared_result, src_path]() {
                    shared_result->Success(flutter::EncodableValue(src_path));
                });
                return;
            }

            UINT orig_w = src_bmp.GetWidth();
            UINT orig_h = src_bmp.GetHeight();

            if (orig_w <= static_cast<UINT>(max_size) && orig_h <= static_cast<UINT>(max_size)) {
                PostToMainThread([shared_result, src_path]() {
                    shared_result->Success(flutter::EncodableValue(src_path));
                });
                return;
            }

            float scale = static_cast<float>(max_size) / std::max(orig_w, orig_h);
            UINT new_w = static_cast<UINT>(orig_w * scale);
            UINT new_h = static_cast<UINT>(orig_h * scale);

            Image* thumbnail = src_bmp.GetThumbnailImage(new_w, new_h, NULL, NULL);
            if (!thumbnail) {
                PostToMainThread([shared_result, src_path]() {
                    shared_result->Success(flutter::EncodableValue(src_path));
                });
                return;
            }

            CLSID jpeg_clsid;
            if (!GetImageEncoder(L"image/jpeg", &jpeg_clsid)) {
                delete thumbnail;
                PostToMainThread([shared_result, src_path]() {
                    shared_result->Success(flutter::EncodableValue(src_path));
                });
                return;
            }

            // Write output using CoCreateGuid without registering phantom temp files
            GUID guid;
            CoCreateGuid(&guid);
            char guid_str[64];
            snprintf(guid_str, sizeof(guid_str),
                "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                guid.Data1, guid.Data2, guid.Data3,
                guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
                guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);

            fs::path temp_dir = fs::temp_directory_path() / "cropper_preview";
            fs::create_directories(temp_dir);
            std::string out_filename = std::string("preview_") + guid_str + ".jpg";
            fs::path out_path = temp_dir / out_filename;

            // Track created output path safely under temp_files_mutex_
            {
                std::lock_guard<std::mutex> lock(temp_files_mutex_);
                temporary_files_.push_back(out_path.string());
            }

            std::wstring wout = out_path.wstring();
            EncoderParameters encoder_params;
            encoder_params.Count = 1;
            encoder_params.Parameter[0].Guid = EncoderQuality;
            encoder_params.Parameter[0].Type = EncoderParameterValueTypeLong;
            encoder_params.Parameter[0].NumberOfValues = 1;
            ULONG quality = 85;
            encoder_params.Parameter[0].Value = &quality;

            Status status = thumbnail->Save(wout.c_str(), &jpeg_clsid, &encoder_params);
            delete thumbnail;

            std::string final_path = (status == Ok) ? out_path.string() : src_path;

            PostToMainThread([shared_result, final_path]() {
                shared_result->Success(flutter::EncodableValue(final_path));
            });
        }).detach();
    }

    void ImagePickerMasterPlugin::CropImageNative(
            const flutter::EncodableMap& arguments,
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result) {

        auto path_it = arguments.find(flutter::EncodableValue("path"));
        if (path_it == arguments.end() || !std::holds_alternative<std::string>(path_it->second)) {
            SendError(std::move(result), "INVALID_ARGUMENTS", "path is required");
            return;
        }
        std::string src_path = std::get<std::string>(path_it->second);

        auto get_double = [&arguments](const std::string& key, double def) -> double {
            auto it = arguments.find(flutter::EncodableValue(key));
            if (it != arguments.end()) {
                if (std::holds_alternative<double>(it->second)) return std::get<double>(it->second);
                if (std::holds_alternative<int>(it->second)) return static_cast<double>(std::get<int>(it->second));
            }
            return def;
        };

        double cropX      = get_double("cropX", 0.0);
        double cropY      = get_double("cropY", 0.0);
        double cropW      = get_double("cropW", 1.0);
        double cropH      = get_double("cropH", 1.0);
        double containerW = get_double("containerW", 1.0);
        double containerH = get_double("containerH", 1.0);

        int rotation = 0;
        auto rot_it = arguments.find(flutter::EncodableValue("rotation"));
        if (rot_it != arguments.end() && std::holds_alternative<int>(rot_it->second)) {
            rotation = std::get<int>(rot_it->second);
        }

        int quality = 85;
        auto q_it = arguments.find(flutter::EncodableValue("quality"));
        if (q_it != arguments.end() && std::holds_alternative<int>(q_it->second)) {
            quality = std::get<int>(q_it->second);
        }

        std::string format = "jpeg";
        auto fmt_it = arguments.find(flutter::EncodableValue("format"));
        if (fmt_it != arguments.end() && std::holds_alternative<std::string>(fmt_it->second)) {
            format = std::get<std::string>(fmt_it->second);
        }

        int max_size = 1200;
        auto ms_it = arguments.find(flutter::EncodableValue("maxSize"));
        if (ms_it != arguments.end() && std::holds_alternative<int>(ms_it->second)) {
            max_size = std::get<int>(ms_it->second);
        }

        auto shared_result = std::shared_ptr<flutter::MethodResult<flutter::EncodableValue>>(std::move(result));

        std::thread([this, src_path, cropX, cropY, cropW, cropH,
                     containerW, containerH, rotation, quality, format, max_size, shared_result]() {

            std::wstring wsrc(src_path.begin(), src_path.end());
            Bitmap src_bmp(wsrc.c_str());

            if (src_bmp.GetLastStatus() != Ok) {
                PostToMainThread([shared_result]() {
                    shared_result->Error("DECODE_FAILED", "Cannot decode image file");
                });
                return;
            }

            UINT orig_w = src_bmp.GetWidth();
            UINT orig_h = src_bmp.GetHeight();

            Bitmap* work_bmp = nullptr;
            if (orig_w > static_cast<UINT>(max_size) || orig_h > static_cast<UINT>(max_size)) {
                float scale = static_cast<float>(max_size) / std::max(orig_w, orig_h);
                UINT new_w = static_cast<UINT>(orig_w * scale);
                UINT new_h = static_cast<UINT>(orig_h * scale);
                Image* thumb = src_bmp.GetThumbnailImage(new_w, new_h, NULL, NULL);
                if (thumb) {
                    work_bmp = static_cast<Bitmap*>(thumb);
                } else {
                    work_bmp = src_bmp.Clone(0, 0, orig_w, orig_h, PixelFormat32bppARGB);
                }
            } else {
                work_bmp = src_bmp.Clone(0, 0, orig_w, orig_h, PixelFormat32bppARGB);
            }

            if (rotation != 0) {
                RotateFlipType rft = RotateNoneFlipNone;
                if (rotation == 90)   rft = Rotate90FlipNone;
                if (rotation == 180)  rft = Rotate180FlipNone;
                if (rotation == 270)  rft = Rotate270FlipNone;
                work_bmp->RotateFlip(rft);
            }

            float imgW = static_cast<float>(work_bmp->GetWidth());
            float imgH = static_cast<float>(work_bmp->GetHeight());
            float imgAspect  = imgW / imgH;
            float contAspect = static_cast<float>(containerW / containerH);
            float displayedW, displayedH, offsetX, offsetY;

            if (imgAspect > contAspect) {
                displayedW = static_cast<float>(containerW);
                displayedH = static_cast<float>(containerW) / imgAspect;
                offsetX    = 0.0f;
                offsetY    = (static_cast<float>(containerH) - displayedH) / 2.0f;
            } else {
                displayedH = static_cast<float>(containerH);
                displayedW = static_cast<float>(containerH) * imgAspect;
                offsetX    = (static_cast<float>(containerW) - displayedW) / 2.0f;
                offsetY    = 0.0f;
            }

            float scaleX = imgW / displayedW;
            float scaleY = imgH / displayedH;

            int sx = std::max(0, static_cast<int>((cropX - offsetX) * scaleX));
            int sy = std::max(0, static_cast<int>((cropY - offsetY) * scaleY));
            int sw = std::min(static_cast<int>(imgW) - sx, static_cast<int>(cropW * scaleX));
            int sh = std::min(static_cast<int>(imgH) - sy, static_cast<int>(cropH * scaleY));

            sw = std::max(1, sw);
            sh = std::max(1, sh);

            Bitmap* cropped = work_bmp->Clone(sx, sy, sw, sh, PixelFormat32bppARGB);
            delete work_bmp;

            if (!cropped || cropped->GetLastStatus() != Ok) {
                if (cropped) delete cropped;
                PostToMainThread([shared_result]() {
                    shared_result->Error("CROP_FAILED", "Bitmap cropping failed");
                });
                return;
            }

            std::wstring mime_type = L"image/jpeg";
            std::string ext = "jpg";
            if (format == "png") {
                mime_type = L"image/png";
                ext = "png";
            }

            CLSID encoder_clsid;
            if (!GetImageEncoder(mime_type, &encoder_clsid)) {
                mime_type = L"image/jpeg";
                ext = "jpg";
                GetImageEncoder(mime_type, &encoder_clsid);
            }

            GUID guid;
            CoCreateGuid(&guid);
            char guid_str[64];
            snprintf(guid_str, sizeof(guid_str),
                "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                guid.Data1, guid.Data2, guid.Data3,
                guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
                guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);

            fs::path temp_dir = fs::temp_directory_path() / "cropper_output";
            fs::create_directories(temp_dir);
            std::string out_filename = std::string("crop_") + guid_str + "." + ext;
            fs::path out_path = temp_dir / out_filename;

            {
                std::lock_guard<std::mutex> lock(temp_files_mutex_);
                temporary_files_.push_back(out_path.string());
            }

            std::wstring wout = out_path.wstring();
            EncoderParameters encoder_params;
            encoder_params.Count = 1;
            encoder_params.Parameter[0].Guid = EncoderQuality;
            encoder_params.Parameter[0].Type = EncoderParameterValueTypeLong;
            encoder_params.Parameter[0].NumberOfValues = 1;
            ULONG q_val = static_cast<ULONG>(quality);
            encoder_params.Parameter[0].Value = &q_val;

            Status save_status = cropped->Save(wout.c_str(), &encoder_clsid, &encoder_params);
            delete cropped;

            if (save_status != Ok) {
                PostToMainThread([shared_result]() {
                    shared_result->Error("ENCODE_FAILED", "Failed to save cropped image");
                });
                return;
            }

            std::string final_path = out_path.string();
            PostToMainThread([shared_result, final_path]() {
                shared_result->Success(flutter::EncodableValue(final_path));
            });
        }).detach();
    }

    std::optional<std::string> ImagePickerMasterPlugin::CompressImage(
            const std::string& file_path,
            int quality) {

        try {
            std::wstring wpath(file_path.begin(), file_path.end());
            Bitmap image(wpath.c_str());

            if (image.GetLastStatus() != Ok) {
                return std::nullopt;
            }

            CLSID jpegClsid;
            if (!GetImageEncoder(L"image/jpeg", &jpegClsid)) {
                return std::nullopt;
            }

            std::string temp_path = CreateTempFilePath("jpg");
            if (temp_path.empty()) {
                return std::nullopt;
            }

            std::wstring wtemp(temp_path.begin(), temp_path.end());

            EncoderParameters encoderParameters;
            encoderParameters.Count = 1;
            encoderParameters.Parameter[0].Guid = EncoderQuality;
            encoderParameters.Parameter[0].Type = EncoderParameterValueTypeLong;
            encoderParameters.Parameter[0].NumberOfValues = 1;

            ULONG qualityValue = static_cast<ULONG>(quality);
            encoderParameters.Parameter[0].Value = &qualityValue;

            Status status = image.Save(wtemp.c_str(), &jpegClsid, &encoderParameters);

            if (status == Ok) {
                return temp_path;
            }
        } catch (...) {
            // Handle exceptions
        }

        return std::nullopt;
    }

    bool ImagePickerMasterPlugin::GetImageEncoder(
            const std::wstring& format,
            CLSID* pClsid) {

        UINT num = 0;          // number of image encoders
        UINT size = 0;         // size of the image encoder array in bytes

        GetImageEncodersSize(&num, &size);
        if (size == 0) return false;

        std::vector<BYTE> memory(size);
        ImageCodecInfo* pImageCodecInfo = reinterpret_cast<ImageCodecInfo*>(memory.data());

        GetImageEncoders(num, size, pImageCodecInfo);

        for (UINT j = 0; j < num; ++j) {
            if (wcscmp(pImageCodecInfo[j].MimeType, format.c_str()) == 0) {
                *pClsid = pImageCodecInfo[j].Clsid;
                return true;
            }
        }

        return false;
    }

    void ImagePickerMasterPlugin::SetFileDialogOptions(
            IFileOpenDialog* pFileOpen,
            const std::string& file_type,
            const std::vector<std::string>& allowed_extensions) {

        auto filters = CreateFileFilters(file_type, allowed_extensions);
        if (!filters.empty()) {
            pFileOpen->SetFileTypes(static_cast<UINT>(filters.size()), filters.data());
            pFileOpen->SetFileTypeIndex(1);
        }
        // COM copies the strings internally, so release our duplicates now.
        FreeFileFilters(filters);
    }

    // "zip","rar" -> "*.zip;*.rar"
    std::wstring ImagePickerMasterPlugin::JoinExtensions(
            const std::vector<std::string>& allowed_extensions) {
        std::wstring filter_str;
        for (size_t i = 0; i < allowed_extensions.size(); ++i) {
            if (i > 0) filter_str += L";";
            filter_str += L"*." + std::wstring(allowed_extensions[i].begin(),
                                              allowed_extensions[i].end());
        }
        return filter_str;
    }

    std::vector<COMDLG_FILTERSPEC> ImagePickerMasterPlugin::CreateFileFilters(
            const std::string& file_type,
            const std::vector<std::string>& allowed_extensions) {

        std::vector<COMDLG_FILTERSPEC> filters;
        std::vector<std::wstring> owned_specs;
        std::wstring name = L"All Files";
        std::wstring spec = L"*.*";

        if (file_type == "image") {
            name = L"Image Files";
            spec = L"*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tiff;*.webp";
        } else if (file_type == "video") {
            name = L"Video Files";
            spec = L"*.mp4;*.avi;*.mov;*.wmv;*.mkv;*.flv;*.webm";
        } else if (file_type == "audio") {
            name = L"Audio Files";
            spec = L"*.mp3;*.wav;*.wma;*.aac;*.flac;*.m4a;*.ogg";
        } else if (file_type == "document") {
            name = L"Document Files";
            // Matches the documented document set (README) and the platform
            // equivalents on web/Android, archives included.
            spec = allowed_extensions.empty()
                ? std::wstring(L"*.pdf;*.doc;*.docx;*.xls;*.xlsx;*.ppt;*.pptx;"
                              L"*.txt;*.rtf;*.md;*.csv;*.odt;*.ods;*.odp;*.epub;"
                              L"*.html;*.css;*.js;*.json;*.xml;"
                              L"*.zip;*.rar;*.7z;*.tar;*.gz")
                : JoinExtensions(allowed_extensions);
        } else if (file_type == "custom" && !allowed_extensions.empty()) {
            name = L"Custom Files";
            spec = JoinExtensions(allowed_extensions);
        }

        // Every entry is heap-duplicated so callers can release them all with
        // FreeFileFilters regardless of which branch produced them.
        wchar_t* name_buf = _wcsdup(name.c_str());
        wchar_t* spec_buf = _wcsdup(spec.c_str());
        filters.push_back({ name_buf, spec_buf });
        return filters;
    }

    void ImagePickerMasterPlugin::FreeFileFilters(std::vector<COMDLG_FILTERSPEC>& filters) {
        for (auto& filter : filters) {
            free(const_cast<wchar_t*>(filter.pszName));
            free(const_cast<wchar_t*>(filter.pszSpec));
        }
        filters.clear();
    }

    bool ImagePickerMasterPlugin::IsImageFile(const std::string& file_path) {
        std::string ext = GetFileExtension(file_path);
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

        return ext == "jpg" || ext == "jpeg" || ext == "png" ||
               ext == "bmp" || ext == "gif" || ext == "tiff" || ext == "webp";
    }

    std::string ImagePickerMasterPlugin::GetFileExtension(const std::string& file_path) {
        return fs::path(file_path).extension().string().substr(1);
    }

    std::string ImagePickerMasterPlugin::CreateTempFilePath(const std::string& extension) {
        try {
            fs::path temp_dir = fs::temp_directory_path() / TEMP_DIR_PREFIX;
            fs::create_directories(temp_dir);

            std::string file_name = GenerateUUID() + "." + extension;
            fs::path temp_file = temp_dir / file_name;

            std::string path_str = temp_file.string();
            {
                std::lock_guard<std::mutex> lock(temp_files_mutex_);
                temporary_files_.push_back(path_str);
            }
            return path_str;
        } catch (...) {
            return "";
        }
    }

    void ImagePickerMasterPlugin::CleanupTempFiles() {
        std::lock_guard<std::mutex> lock(temp_files_mutex_);
        for (const auto& file_path : temporary_files_) {
            try {
                if (fs::exists(file_path)) {
                    fs::remove(file_path);
                }
            } catch (...) {
                // Ignore cleanup errors
            }
        }
        temporary_files_.clear();
    }

    std::vector<uint8_t> ImagePickerMasterPlugin::ReadFileBytes(const std::string& filePath) {
        std::ifstream file(filePath, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            return {};
        }

        std::streamsize size = file.tellg();
        file.seekg(0, std::ios::beg);

        std::vector<uint8_t> buffer(size);
        if (file.read(reinterpret_cast<char*>(buffer.data()), size)) {
            return buffer;
        }

        return {};
    }

    std::string ImagePickerMasterPlugin::GetMimeType(const std::string& extension) {
        std::string ext = extension;
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

        if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
        if (ext == "png") return "image/png";
        if (ext == "gif") return "image/gif";
        if (ext == "bmp") return "image/bmp";
        if (ext == "pdf") return "application/pdf";
        if (ext == "mp4") return "video/mp4";
        if (ext == "mp3") return "audio/mpeg";
        if (ext == "txt") return "text/plain";
        if (ext == "doc" || ext == "docx") return "application/msword";
        if (ext == "xls" || ext == "xlsx") return "application/vnd.ms-excel";

        return "application/octet-stream";
    }

    std::string ImagePickerMasterPlugin::GenerateUUID() {
        UUID uuid;
        UuidCreate(&uuid);
        RPC_CSTR szUuid = NULL;
        UuidToStringA(&uuid, &szUuid);
        std::string result = (char*)szUuid;
        RpcStringFreeA(&szUuid);
        return result;
    }

    bool ImagePickerMasterPlugin::InitializeMediaFoundation() {
        HRESULT hr = MFStartup(MF_VERSION);
        return SUCCEEDED(hr);
    }

    void ImagePickerMasterPlugin::ShutdownMediaFoundation() {
        MFShutdown();
    }

    bool ImagePickerMasterPlugin::CapturePhotoFromCamera(
            const std::string& output_path,
            bool allow_compression,
            int compression_quality) {

        IMFMediaSource* pSource = NULL;
        IMFSourceReader* pReader = NULL;
        bool success = false;

        last_camera_error_.clear();

        if (!mf_initialized_) {
            last_camera_error_ = "Media Foundation is not initialized";
            return false;
        }

        // Create camera source
        if (!CreateCameraSource(&pSource)) {
            return false;
        }

        // Configure reader
        if (!ConfigureCameraSource(pSource, &pReader)) {
            pSource->Release();
            return false;
        }

        // Capture frame
        success = CaptureFrame(pReader, output_path);

        // Cleanup
        pReader->Release();
        pSource->Release();

        // Compress if requested and capture was successful
        if (success && allow_compression) {
            auto compressed_path = CompressImage(output_path, compression_quality);
            if (compressed_path.has_value()) {
                // Copy compressed content to output_path
                try {
                    fs::copy_file(compressed_path.value(), output_path,
                                 fs::copy_options::overwrite_existing);
                } catch (...) {
                    // Ignore copy failure, keep original uncompressed
                }
            }
        }

        return success;
    }

    bool ImagePickerMasterPlugin::CreateCameraSource(IMFMediaSource** ppSource) {
        IMFAttributes* pAttributes = NULL;
        IMFActivate** ppDevices = NULL;
        UINT32 count = 0;
        HRESULT hr = S_OK;

        *ppSource = NULL;

        // Create attributes store
        hr = MFCreateAttributes(&pAttributes, 1);
        if (FAILED(hr)) {
            last_camera_error_ = GetCameraErrorMessage("ATTR_CREATE_FAILED");
            return false;
        }

        // Request video capture devices
        hr = pAttributes->SetGUID(
            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID
        );
        if (FAILED(hr)) {
            pAttributes->Release();
            last_camera_error_ = GetCameraErrorMessage("ATTR_SET_FAILED");
            return false;
        }

        // Enumerate devices
        hr = MFEnumDeviceSources(pAttributes, &ppDevices, &count);
        pAttributes->Release();

        if (FAILED(hr) || count == 0) {
            last_camera_error_ = "No camera devices found on this system";
            return false;
        }

        // Activate the first camera device
        hr = ppDevices[0]->ActivateObject(IID_PPV_ARGS(ppSource));

        // Release activate objects
        for (DWORD i = 0; i < count; i++) {
            ppDevices[i]->Release();
        }
        CoTaskMemFree(ppDevices);

        if (FAILED(hr)) {
            last_camera_error_ = GetCameraErrorMessage("ACTIVATE_FAILED");
            return false;
        }

        return true;
    }

    bool ImagePickerMasterPlugin::ConfigureCameraSource(
            IMFMediaSource* pSource,
            IMFSourceReader** ppReader) {

        IMFAttributes* pAttributes = NULL;
        HRESULT hr = S_OK;

        *ppReader = NULL;

        // Create attributes for source reader
        hr = MFCreateAttributes(&pAttributes, 1);
        if (FAILED(hr)) {
            last_camera_error_ = GetCameraErrorMessage("READER_ATTR_FAILED");
            return false;
        }

        // Enable video processing
        hr = pAttributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        if (FAILED(hr)) {
            pAttributes->Release();
            last_camera_error_ = GetCameraErrorMessage("VIDEO_PROC_FAILED");
            return false;
        }

        // Create source reader
        hr = MFCreateSourceReaderFromMediaSource(pSource, pAttributes, ppReader);
        pAttributes->Release();

        if (FAILED(hr)) {
            last_camera_error_ = GetCameraErrorMessage("CREATE_READER_FAILED");
            return false;
        }

        // Set output media type to RGB32 or MJPEG
        IMFMediaType* pType = NULL;
        hr = MFCreateMediaType(&pType);
        if (SUCCEEDED(hr)) {
            pType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            pType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);

            hr = (*ppReader)->SetCurrentMediaType(
                (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                NULL,
                pType
            );
            pType->Release();
        }

        if (FAILED(hr)) {
            last_camera_error_ = GetCameraErrorMessage("SET_TYPE_FAILED");
            (*ppReader)->Release();
            *ppReader = NULL;
            return false;
        }

        return true;
    }

    bool ImagePickerMasterPlugin::CaptureFrame(
            IMFSourceReader* pReader,
            const std::string& output_path) {

        IMFSample* pSample = NULL;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        HRESULT hr = S_OK;
        bool success = false;

        // Read sample with timeout retries (skip initial warmup frames)
        int attempts = 0;
        const int max_attempts = 10;

        while (attempts < max_attempts && !pSample) {
            hr = pReader->ReadSample(
                (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                0,
                NULL,
                &flags,
                &timestamp,
                &pSample
            );

            if (FAILED(hr)) {
                last_camera_error_ = GetCameraErrorMessage("READ_SAMPLE_FAILED");
                return false;
            }

            if (flags & MF_SOURCE_READERF_STREAMTICK) {
                attempts++;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }

            if (pSample) {
                break;
            }

            attempts++;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        if (!pSample) {
            last_camera_error_ = "Timeout waiting for camera frame";
            return false;
        }

        // Convert MF sample to WIC Bitmap and save as JPEG
        IMFMediaBuffer* pBuffer = NULL;
        hr = pSample->GetBufferByIndex(0, &pBuffer);

        if (SUCCEEDED(hr)) {
            BYTE* pData = NULL;
            DWORD max_len = 0, current_len = 0;
            hr = pBuffer->Lock(&pData, &max_len, &current_len);

            if (SUCCEEDED(hr) && pData && current_len > 0) {
                // Get media type to read stream dimensions
                IMFMediaType* pMediaType = NULL;
                UINT32 width = 640, height = 480; // Default fallback

                if (SUCCEEDED(pReader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &pMediaType))) {
                    MFGetAttributeSize(pMediaType, MF_MT_FRAME_SIZE, &width, &height);
                    pMediaType->Release();
                }

                // Create WIC Imaging Factory
                IWICImagingFactory* pFactory = NULL;
                hr = CoCreateInstance(
                    CLSID_WICImagingFactory,
                    NULL,
                    CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(&pFactory)
                );

                if (SUCCEEDED(hr)) {
                    IWICBitmap* pBitmap = NULL;
                    UINT stride = width * 4; // RGB32 = 4 bytes/pixel

                    hr = pFactory->CreateBitmapFromMemory(
                        width,
                        height,
                        GUID_WICPixelFormat32bppRGB,
                        stride,
                        current_len,
                        pData,
                        &pBitmap
                    );

                    if (SUCCEEDED(hr)) {
                        success = SaveBitmapToFile(pBitmap, output_path, DEFAULT_COMPRESSION_QUALITY);
                        pBitmap->Release();
                    } else {
                        last_camera_error_ = GetCameraErrorMessage("CREATE_WIC_BITMAP_FAILED");
                    }
                    pFactory->Release();
                } else {
                    last_camera_error_ = GetCameraErrorMessage("WIC_FACTORY_FAILED");
                }

                pBuffer->Unlock();
            } else {
                last_camera_error_ = GetCameraErrorMessage("BUFFER_LOCK_FAILED");
            }
            pBuffer->Release();
        } else {
            last_camera_error_ = GetCameraErrorMessage("GET_BUFFER_FAILED");
        }

        pSample->Release();
        return success;
    }

    bool ImagePickerMasterPlugin::SaveBitmapToFile(
            IWICBitmap* pBitmap,
            const std::string& file_path,
            int quality) {

        IWICImagingFactory* pFactory = NULL;
        IWICBitmapEncoder* pEncoder = NULL;
        IWICBitmapFrameEncode* pFrame = NULL;
        IWICStream* pStream = NULL;
        HRESULT hr = S_OK;

        hr = CoCreateInstance(
            CLSID_WICImagingFactory,
            NULL,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&pFactory)
        );

        if (FAILED(hr)) return false;

        // Create stream
        hr = pFactory->CreateStream(&pStream);
        if (SUCCEEDED(hr)) {
            std::wstring wpath(file_path.begin(), file_path.end());
            hr = pStream->InitializeFromFilename(wpath.c_str(), GENERIC_WRITE);
        }

        // Create JPEG encoder
        if (SUCCEEDED(hr)) {
            hr = pFactory->CreateEncoder(GUID_ContainerFormatJpeg, NULL, &pEncoder);
        }

        // Initialize encoder with stream
        if (SUCCEEDED(hr)) {
            hr = pEncoder->Initialize(pStream, WICBitmapEncoderNoCache);
        }

        // Create new frame
        IPropertyBag2* pPropertyBag = NULL;
        if (SUCCEEDED(hr)) {
            hr = pEncoder->CreateNewFrame(&pFrame, &pPropertyBag);
        }

        // Set quality parameter
        if (SUCCEEDED(hr) && pPropertyBag) {
            PROPBAG2 option = { 0 };
            option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT varValue;
            VariantInit(&varValue);
            varValue.vt = VT_R4;
            varValue.fltVal = static_cast<float>(quality) / 100.0f;
            pPropertyBag->Write(1, &option, &varValue);
        }

        // Initialize frame
        if (SUCCEEDED(hr)) {
            hr = pFrame->Initialize(pPropertyBag);
        }

        // Set frame size
        UINT width = 0, height = 0;
        if (SUCCEEDED(hr)) {
            hr = pBitmap->GetSize(&width, &height);
        }

        if (SUCCEEDED(hr)) {
            hr = pFrame->SetSize(width, height);
        }

        // Set pixel format
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        if (SUCCEEDED(hr)) {
            hr = pFrame->SetPixelFormat(&format);
        }

        // Write pixels
        if (SUCCEEDED(hr)) {
            hr = pFrame->WriteSource(pBitmap, NULL);
        }

        // Commit frame
        if (SUCCEEDED(hr)) {
            hr = pFrame->Commit();
        }

        // Commit encoder
        if (SUCCEEDED(hr)) {
            hr = pEncoder->Commit();
        }

        // Cleanup WIC resources
        if (pPropertyBag) pPropertyBag->Release();
        if (pFrame) pFrame->Release();
        if (pEncoder) pEncoder->Release();
        if (pStream) pStream->Release();
        pFactory->Release();

        return SUCCEEDED(hr);
    }

    std::string ImagePickerMasterPlugin::GetCameraErrorMessage(const std::string& error_code) {
        if (error_code == "ATTR_CREATE_FAILED") return "Failed to create Media Foundation attributes";
        if (error_code == "ATTR_SET_FAILED") return "Failed to set video capture attribute";
        if (error_code == "ACTIVATE_FAILED") return "Failed to activate camera hardware";
        if (error_code == "READER_ATTR_FAILED") return "Failed to create source reader attributes";
        if (error_code == "VIDEO_PROC_FAILED") return "Failed to enable video processing";
        if (error_code == "CREATE_READER_FAILED") return "Failed to create Media Foundation source reader";
        if (error_code == "SET_TYPE_FAILED") return "Failed to set RGB video output type on camera stream";
        if (error_code == "READ_SAMPLE_FAILED") return "Failed to read video frame sample from camera";
        if (error_code == "GET_BUFFER_FAILED") return "Failed to get media buffer from camera frame sample";
        if (error_code == "BUFFER_LOCK_FAILED") return "Failed to lock camera frame memory buffer";
        if (error_code == "WIC_FACTORY_FAILED") return "Failed to initialize WIC Imaging Factory";
        if (error_code == "CREATE_WIC_BITMAP_FAILED") return "Failed to create WIC bitmap from camera frame memory";
        return "Camera error: " + error_code;
    }

    void ImagePickerMasterPlugin::SendError(
            std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result,
            const std::string& error_code,
            const std::string& error_message) {

        result->Error(error_code, error_message);
    }

}  // namespace image_picker_master
