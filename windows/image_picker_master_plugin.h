#ifndef FLUTTER_PLUGIN_IMAGE_PICKER_MASTER_PLUGIN_H_
#define FLUTTER_PLUGIN_IMAGE_PICKER_MASTER_PLUGIN_H_

// Prevent Windows.h from defining min/max macros that conflict with std::max/std::min
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/standard_method_codec.h>
#include <memory>
#include <string>
#include <vector>
#include <optional>
#include <mutex>
#include <functional>
#include <windows.h>
#include <shobjidl.h>
#include <versionhelpers.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wincodec.h>
#include <comdef.h>
#include "messages.g.h"

#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "rpcrt4.lib")  // UUID library
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "windowscodecs.lib")

// Disable GDI+ warnings that are treated as errors
#pragma warning(push)
#pragma warning(disable: 4458)  // GDI+ warning
#pragma warning(disable: 4101)  // Unused variable warning
#include <gdiplus.h>
#pragma warning(pop)

namespace image_picker_master {

    class ImagePickerMasterPlugin : public flutter::Plugin {
    public:
        static void RegisterWithRegistrar(flutter::PluginRegistrarWindows *registrar);

        explicit ImagePickerMasterPlugin(flutter::PluginRegistrarWindows *registrar = nullptr);
        virtual ~ImagePickerMasterPlugin();

        // Disallow copy and assign.
        ImagePickerMasterPlugin(const ImagePickerMasterPlugin&) = delete;
        ImagePickerMasterPlugin& operator=(const ImagePickerMasterPlugin&) = delete;

        // Called when a method is called on this plugin's channel from Dart.
        void HandleMethodCall(
                const flutter::MethodCall<flutter::EncodableValue> &method_call,
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

        // Returns the host platform version string. Shared by the
        // "image_picker_master" method channel and the Pigeon HostApi below.
        std::string GetPlatformVersion();

        // Bridges the Pigeon HostApi channel used by PigeonImagePickerMaster on
        // the Dart side. Without this registration getPlatformVersion() throws
        // "channel-error: Unable to establish connection".
        class PlatformVersionApi : public ImagePickerMasterPluginApi {
        public:
            ErrorOr<std::string> GetPlatformVersion() override {
                return plugin_->GetPlatformVersion();
            }

            void set_plugin(ImagePickerMasterPlugin* plugin) { plugin_ = plugin; }

        private:
            ImagePickerMasterPlugin* plugin_ = nullptr;
        };

        // Registers the Pigeon handlers on the given messenger. Safe to call
        // once per engine; re-registration re-points the handler.
        static void SetUpPigeonHandlers(flutter::BinaryMessenger* binary_messenger,
                                        ImagePickerMasterPlugin* plugin);

        // File dialog helpers — public so the filter matrix can be unit tested
        // without a real IFileOpenDialog.
        std::vector<COMDLG_FILTERSPEC> CreateFileFilters(
                const std::string& file_type,
                const std::vector<std::string>& allowed_extensions);

        static void FreeFileFilters(std::vector<COMDLG_FILTERSPEC>& filters);

        static std::wstring JoinExtensions(
                const std::vector<std::string>& allowed_extensions);

    private:
        // Plugin registrar reference
        flutter::PluginRegistrarWindows* registrar_;

        // GDI+ token for image operations
        ULONG_PTR gdiplusToken_;

        // Media Foundation initialization flag
        bool mf_initialized_;

        // Camera error tracking
        std::string last_camera_error_;

        // Temporary files for cleanup — protected by temp_files_mutex_
        std::mutex               temp_files_mutex_;
        std::vector<std::string> temporary_files_;

        // Platform-thread dispatch via hidden message-only window.
        // Flutter Windows SDK does not expose a public TaskRunner; we use
        // PostMessage to a HWND_MESSAGE window to marshal callbacks safely.
        HWND     dispatch_hwnd_  = nullptr;
        std::mutex               pending_mutex_;
        std::vector<std::function<void()>> pending_callbacks_;

        // Post a callback to be executed on the platform (UI) thread.
        // Safe to call from any thread.
        void PostToMainThread(std::function<void()> fn);

        // Method implementations
        void PickFiles(
                const flutter::EncodableMap& arguments,
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

        void CapturePhoto(
                const flutter::EncodableMap& arguments,
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

        void ResizeImageForCropper(
                const flutter::EncodableMap& arguments,
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

        void CropImageNative(
                const flutter::EncodableMap& arguments,
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

        // Camera capture helpers
        bool InitializeMediaFoundation();
        void ShutdownMediaFoundation();
        bool CapturePhotoFromCamera(
                const std::string& output_path,
                bool allow_compression,
                int compression_quality);
        bool EnumerateCameras(std::vector<std::wstring>& camera_names);
        bool CreateCameraSource(IMFMediaSource** ppSource);
        bool ConfigureCameraSource(IMFMediaSource* pSource, IMFSourceReader** ppReader);
        bool CaptureFrame(IMFSourceReader* pReader, const std::string& output_path);
        bool SaveBitmapToFile(IWICBitmap* pBitmap, const std::string& file_path, int quality);
        std::string GetCameraErrorMessage(const std::string& error_code);

        void ShowFilePicker(
                const std::string& file_type,
                bool allow_multiple,
                const std::vector<std::string>& allowed_extensions,
                bool with_data,
                bool allow_compression,
                int compression_quality,
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

        void ProcessSelectedFiles(
                IShellItemArray* pItems,
                bool with_data,
                bool allow_compression,
                int compression_quality,
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

        void ProcessSelectedFile(
                IShellItem* pItem,
                bool with_data,
                bool allow_compression,
                int compression_quality,
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result);

        std::optional<flutter::EncodableValue> ProcessFileItem(
                IShellItem* pItem,
                bool with_data,
                bool allow_compression,
                int compression_quality);

        // Helper methods for image processing
        std::optional<std::string> CompressImage(
                const std::string& file_path,
                int quality);

        std::optional<std::string> ReadFileAsBase64(
                const std::string& file_path);

        std::string GetFileExtension(const std::string& file_path);

        bool IsImageFile(const std::string& file_path);

        std::string CreateTempFilePath(const std::string& extension);

        void CleanupTempFiles();

        std::vector<uint8_t> ReadFileBytes(const std::string& filePath);

        std::string GetMimeType(const std::string& extension);

        std::string GenerateUUID();

        // Image format conversion helpers
        bool ConvertToJpeg(
                const std::string& input_path,
                const std::string& output_path,
                int quality);

        bool GetImageEncoder(
                const std::wstring& format,
                CLSID* pClsid);

        // File dialog helpers
        void SetFileDialogOptions(
                IFileOpenDialog* pFileOpen,
                const std::string& file_type,
                const std::vector<std::string>& allowed_extensions);

        // Error handling
        void SendError(
                std::unique_ptr<flutter::MethodResult<flutter::EncodableValue>> result,
                const std::string& error_code,
                const std::string& error_message);

        // Constants
        static constexpr int DEFAULT_COMPRESSION_QUALITY = 85;
        static constexpr const char* TEMP_DIR_PREFIX = "flutter_image_picker_";
    };

}  // namespace image_picker_master

#endif  // FLUTTER_PLUGIN_IMAGE_PICKER_MASTER_PLUGIN_H_
