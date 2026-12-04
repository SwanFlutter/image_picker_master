#include "include/image_picker_master/image_picker_master_plugin.h"

#include <flutter_linux/flutter_linux.h>
#include <gtk/gtk.h>
#include <sys/utsname.h>
#include <glib.h>
#include <gio/gio.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include <cstring>
#include <memory>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <filesystem>

#include "image_picker_master_plugin_private.h"

#define IMAGE_PICKER_MASTER_PLUGIN(obj) \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), image_picker_master_plugin_get_type(), \
                              ImagePickerMasterPlugin))

struct _ImagePickerMasterPlugin {
  GObject parent_instance;
  std::vector<std::string>* temporary_files;
};

G_DEFINE_TYPE(ImagePickerMasterPlugin, image_picker_master_plugin, g_object_get_type())

// ─── Forward declarations ──────────────────────────────────────────────────

static std::vector<uint8_t> read_file_bytes(const std::string& file_path);
static bool is_image_file(const std::string& file_path);
static std::string get_file_extension(const std::string& file_path);
static std::string create_temp_file_path(const std::string& extension);
static bool compress_image(const std::string& input_path,
                           const std::string& output_path,
                           int quality);
static void cleanup_temp_files(ImagePickerMasterPlugin* self);
static FlMethodResponse* create_error_response(const std::string& code,
                                               const std::string& message);
static std::string get_mime_type(const std::string& file_path);
static FlValue* build_file_map(const std::string& file_path,
                               bool with_data,
                               bool allow_compression,
                               int compression_quality,
                               ImagePickerMasterPlugin* self);

// Method handlers
static FlMethodResponse* handle_pick_files(FlValue* arguments,
                                           ImagePickerMasterPlugin* self);
static FlMethodResponse* handle_capture_photo(FlValue* arguments,
                                              ImagePickerMasterPlugin* self);
static FlMethodResponse* handle_clear_temporary_files(ImagePickerMasterPlugin* self);
static FlMethodResponse* handle_resize_image_for_cropper(FlValue* arguments,
                                                         ImagePickerMasterPlugin* self);
static FlMethodResponse* handle_crop_image_native(FlValue* arguments,
                                                   ImagePickerMasterPlugin* self);

// ─── Method dispatch ───────────────────────────────────────────────────────

static void image_picker_master_plugin_handle_method_call(
    ImagePickerMasterPlugin* self,
    FlMethodCall* method_call) {
  g_autoptr(FlMethodResponse) response = nullptr;

  const gchar* method = fl_method_call_get_name(method_call);
  FlValue* arguments   = fl_method_call_get_args(method_call);

  if (strcmp(method, "getPlatformVersion") == 0) {
    response = get_platform_version();
  } else if (strcmp(method, "pickFiles") == 0) {
    response = handle_pick_files(arguments, self);
  } else if (strcmp(method, "capturePhoto") == 0) {
    response = handle_capture_photo(arguments, self);
  } else if (strcmp(method, "clearTemporaryFiles") == 0) {
    response = handle_clear_temporary_files(self);
  } else if (strcmp(method, "resizeImageForCropper") == 0) {
    response = handle_resize_image_for_cropper(arguments, self);
  } else if (strcmp(method, "cropImageNative") == 0) {
    response = handle_crop_image_native(arguments, self);
  } else {
    response = FL_METHOD_RESPONSE(fl_method_not_implemented_response_new());
  }

  fl_method_call_respond(method_call, response, nullptr);
}

// ─── getPlatformVersion ────────────────────────────────────────────────────

FlMethodResponse* get_platform_version() {
  struct utsname uname_data = {};
  uname(&uname_data);
  g_autofree gchar* version =
      g_strdup_printf("Linux %s", uname_data.version);
  g_autoptr(FlValue) result = fl_value_new_string(version);
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

// ─── clearTemporaryFiles ───────────────────────────────────────────────────

static FlMethodResponse* handle_clear_temporary_files(ImagePickerMasterPlugin* self) {
  cleanup_temp_files(self);
  return FL_METHOD_RESPONSE(fl_method_success_response_new(fl_value_new_null()));
}

// ─── pickFiles ─────────────────────────────────────────────────────────────

static FlMethodResponse* handle_pick_files(FlValue* arguments,
                                           ImagePickerMasterPlugin* self) {
  if (fl_value_get_type(arguments) != FL_VALUE_TYPE_MAP) {
    return create_error_response("INVALID_ARGUMENTS", "Arguments must be a map");
  }

  // ── Parse arguments ──
  FlValue* file_type_value        = fl_value_lookup_string(arguments, "type");
  FlValue* allow_multiple_value   = fl_value_lookup_string(arguments, "allowMultiple");
  FlValue* allowed_ext_value      = fl_value_lookup_string(arguments, "allowedExtensions");
  FlValue* with_data_value        = fl_value_lookup_string(arguments, "withData");
  FlValue* allow_comp_value       = fl_value_lookup_string(arguments, "allowCompression");
  FlValue* comp_quality_value     = fl_value_lookup_string(arguments, "compressionQuality");

  std::string file_type = "all";
  if (file_type_value &&
      fl_value_get_type(file_type_value) == FL_VALUE_TYPE_STRING) {
    file_type = fl_value_get_string(file_type_value);
  }

  bool allow_multiple = false;
  if (allow_multiple_value &&
      fl_value_get_type(allow_multiple_value) == FL_VALUE_TYPE_BOOL) {
    allow_multiple = fl_value_get_bool(allow_multiple_value);
  }

  std::vector<std::string> allowed_extensions;
  if (allowed_ext_value &&
      fl_value_get_type(allowed_ext_value) == FL_VALUE_TYPE_LIST) {
    size_t length = fl_value_get_length(allowed_ext_value);
    for (size_t i = 0; i < length; i++) {
      FlValue* ext = fl_value_get_list_value(allowed_ext_value, i);
      if (fl_value_get_type(ext) == FL_VALUE_TYPE_STRING) {
        allowed_extensions.push_back(fl_value_get_string(ext));
      }
    }
  }

  bool with_data = false;
  if (with_data_value &&
      fl_value_get_type(with_data_value) == FL_VALUE_TYPE_BOOL) {
    with_data = fl_value_get_bool(with_data_value);
  }

  bool allow_compression = false;
  if (allow_comp_value &&
      fl_value_get_type(allow_comp_value) == FL_VALUE_TYPE_BOOL) {
    allow_compression = fl_value_get_bool(allow_comp_value);
  }

  int compression_quality = 85;
  if (comp_quality_value &&
      fl_value_get_type(comp_quality_value) == FL_VALUE_TYPE_INT) {
    compression_quality = fl_value_get_int(comp_quality_value);
  }

  // ── Create GTK FileChooserDialog ──
  GtkFileChooserAction action = GTK_FILE_CHOOSER_ACTION_OPEN;
  GtkWidget* dialog = gtk_file_chooser_dialog_new(
      "Select Files",
      nullptr,
      action,
      "_Cancel", GTK_RESPONSE_CANCEL,
      "_Open",   GTK_RESPONSE_ACCEPT,
      nullptr);

  GtkFileChooser* chooser = GTK_FILE_CHOOSER(dialog);
  gtk_file_chooser_set_select_multiple(chooser, allow_multiple);

  // ── Set file filter ──
  GtkFileFilter* filter = gtk_file_filter_new();
  if (file_type == "image") {
    gtk_file_filter_set_name(filter, "Image Files");
    gtk_file_filter_add_mime_type(filter, "image/*");
  } else if (file_type == "video") {
    gtk_file_filter_set_name(filter, "Video Files");
    gtk_file_filter_add_mime_type(filter, "video/*");
  } else if (file_type == "audio") {
    gtk_file_filter_set_name(filter, "Audio Files");
    gtk_file_filter_add_mime_type(filter, "audio/*");
  } else if (file_type == "document") {
    gtk_file_filter_set_name(filter, "Documents");
    gtk_file_filter_add_mime_type(filter, "application/pdf");
    gtk_file_filter_add_mime_type(filter, "text/plain");
    gtk_file_filter_add_mime_type(filter, "application/msword");
  } else if (file_type == "custom" && !allowed_extensions.empty()) {
    gtk_file_filter_set_name(filter, "Custom Files");
    for (const auto& ext : allowed_extensions) {
      std::string pattern = "*." + ext;
      gtk_file_filter_add_pattern(filter, pattern.c_str());
    }
  } else {
    gtk_file_filter_set_name(filter, "All Files");
    gtk_file_filter_add_pattern(filter, "*");
  }
  gtk_file_chooser_add_filter(chooser, filter);

  gint res = gtk_dialog_run(GTK_DIALOG(dialog));
  if (res != GTK_RESPONSE_ACCEPT) {
    gtk_widget_destroy(dialog);
    return FL_METHOD_RESPONSE(fl_method_success_response_new(fl_value_new_null()));
  }

  GSList* filenames = gtk_file_chooser_get_filenames(chooser);
  gtk_widget_destroy(dialog);

  if (!filenames) {
    return FL_METHOD_RESPONSE(fl_method_success_response_new(fl_value_new_null()));
  }

  FlValue* result_list = fl_value_new_list();

  for (GSList* iter = filenames; iter != nullptr; iter = iter->next) {
    char* filename = static_cast<char*>(iter->data);
    std::string file_path(filename);
    g_free(filename);

    FlValue* file_map = build_file_map(file_path,
                                      with_data,
                                      allow_compression,
                                      compression_quality,
                                      self);
    if (file_map) {
      fl_value_append_take(result_list, file_map);
    }
  }
  g_slist_free(filenames);

  if (fl_value_get_length(result_list) == 0) {
    fl_value_destroy(result_list);
    return FL_METHOD_RESPONSE(fl_method_success_response_new(fl_value_new_null()));
  }

  return FL_METHOD_RESPONSE(fl_method_success_response_new(result_list));
}

// ─── capturePhoto ──────────────────────────────────────────────────────────

static FlMethodResponse* handle_capture_photo(FlValue* arguments,
                                              ImagePickerMasterPlugin* self) {
  // On Linux desktop, standard camera capture uses GTK file picker fallback
  return handle_pick_files(arguments, self);
}

// ─── resizeImageForCropper ─────────────────────────────────────────────────

static FlMethodResponse* handle_resize_image_for_cropper(FlValue* arguments,
                                                         ImagePickerMasterPlugin* self) {
  if (fl_value_get_type(arguments) != FL_VALUE_TYPE_MAP) {
    return create_error_response("INVALID_ARGUMENTS", "Arguments must be a map");
  }

  FlValue* path_value = fl_value_lookup_string(arguments, "path");
  if (!path_value || fl_value_get_type(path_value) != FL_VALUE_TYPE_STRING) {
    return create_error_response("INVALID_ARGUMENTS", "path is required");
  }
  std::string path = fl_value_get_string(path_value);

  int max_size = 1024;
  FlValue* size_value = fl_value_lookup_string(arguments, "maxSize");
  if (size_value && fl_value_get_type(size_value) == FL_VALUE_TYPE_INT) {
    max_size = fl_value_get_int(size_value);
  }

  GError* error = nullptr;
  GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file(path.c_str(), &error);
  if (!pixbuf) {
    if (error) g_error_free(error);
    g_autoptr(FlValue) result = fl_value_new_string(path.c_str());
    return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
  }

  int orig_w = gdk_pixbuf_get_width(pixbuf);
  int orig_h = gdk_pixbuf_get_height(pixbuf);

  if (orig_w <= max_size && orig_h <= max_size) {
    g_object_unref(pixbuf);
    g_autoptr(FlValue) result = fl_value_new_string(path.c_str());
    return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
  }

  float scale = static_cast<float>(max_size) / static_cast<float>(std::max(orig_w, orig_h));
  int new_w = static_cast<int>(orig_w * scale);
  int new_h = static_cast<int>(orig_h * scale);

  GdkPixbuf* scaled = gdk_pixbuf_scale_simple(pixbuf, new_w, new_h, GDK_INTERP_BILINEAR);
  g_object_unref(pixbuf);

  if (!scaled) {
    g_autoptr(FlValue) result = fl_value_new_string(path.c_str());
    return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
  }

  std::string temp_path = create_temp_file_path("jpg");
  if (self->temporary_files) {
    self->temporary_files->push_back(temp_path);
  }

  gboolean saved = gdk_pixbuf_save(scaled, temp_path.c_str(), "jpeg", &error, "quality", "85", NULL);
  g_object_unref(scaled);

  std::string out_path = (saved && !error) ? temp_path : path;
  if (error) g_error_free(error);

  g_autoptr(FlValue) result = fl_value_new_string(out_path.c_str());
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

// ─── cropImageNative ───────────────────────────────────────────────────────

static FlMethodResponse* handle_crop_image_native(FlValue* arguments,
                                                   ImagePickerMasterPlugin* self) {
  if (fl_value_get_type(arguments) != FL_VALUE_TYPE_MAP) {
    return create_error_response("INVALID_ARGUMENTS", "Arguments must be a map");
  }

  FlValue* path_val = fl_value_lookup_string(arguments, "path");
  if (!path_val || fl_value_get_type(path_val) != FL_VALUE_TYPE_STRING) {
    return create_error_response("INVALID_ARGUMENTS", "path is required");
  }
  std::string path = fl_value_get_string(path_val);

  auto get_double = [arguments](const char* key, double def) -> double {
    FlValue* v = fl_value_lookup_string(arguments, key);
    if (v) {
      if (fl_value_get_type(v) == FL_VALUE_TYPE_FLOAT) return fl_value_get_float(v);
      if (fl_value_get_type(v) == FL_VALUE_TYPE_INT)   return static_cast<double>(fl_value_get_int(v));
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
  FlValue* rot_v = fl_value_lookup_string(arguments, "rotation");
  if (rot_v && fl_value_get_type(rot_v) == FL_VALUE_TYPE_INT) rotation = fl_value_get_int(rot_v);

  int quality = 85;
  FlValue* q_v = fl_value_lookup_string(arguments, "quality");
  if (q_v && fl_value_get_type(q_v) == FL_VALUE_TYPE_INT) quality = fl_value_get_int(q_v);

  std::string format = "jpeg";
  FlValue* fmt_v = fl_value_lookup_string(arguments, "format");
  if (fmt_v && fl_value_get_type(fmt_v) == FL_VALUE_TYPE_STRING) format = fl_value_get_string(fmt_v);

  int maxSize = 1200;
  FlValue* ms_v = fl_value_lookup_string(arguments, "maxSize");
  if (ms_v && fl_value_get_type(ms_v) == FL_VALUE_TYPE_INT) maxSize = fl_value_get_int(ms_v);

  GError* error = nullptr;
  GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file(path.c_str(), &error);
  if (!pixbuf) {
    std::string msg = error ? error->message : "Cannot decode image";
    if (error) g_error_free(error);
    return create_error_response("DECODE_FAILED", msg);
  }

  int orig_w = gdk_pixbuf_get_width(pixbuf);
  int orig_h = gdk_pixbuf_get_height(pixbuf);

  if (orig_w > maxSize || orig_h > maxSize) {
    float scale = static_cast<float>(maxSize) / static_cast<float>(std::max(orig_w, orig_h));
    int nw = static_cast<int>(orig_w * scale);
    int nh = static_cast<int>(orig_h * scale);
    GdkPixbuf* scaled = gdk_pixbuf_scale_simple(pixbuf, nw, nh, GDK_INTERP_BILINEAR);
    g_object_unref(pixbuf);
    pixbuf = scaled;
  }

  if (rotation != 0) {
    GdkPixbufRotation rot_enum = GDK_PIXBUF_ROTATE_NONE;
    if (rotation == 90)  rot_enum = GDK_PIXBUF_ROTATE_CLOCKWISE;
    if (rotation == 180) rot_enum = GDK_PIXBUF_ROTATE_UPSIDEDOWN;
    if (rotation == 270) rot_enum = GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE;
    GdkPixbuf* rotated = gdk_pixbuf_rotate_simple(pixbuf, rot_enum);
    g_object_unref(pixbuf);
    pixbuf = rotated;
  }

  float imgW = static_cast<float>(gdk_pixbuf_get_width(pixbuf));
  float imgH = static_cast<float>(gdk_pixbuf_get_height(pixbuf));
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

  GdkPixbuf* cropped = gdk_pixbuf_new_subpixbuf(pixbuf, sx, sy, sw, sh);
  g_object_unref(pixbuf);

  if (!cropped) {
    return create_error_response("CROP_FAILED", "Subpixbuf creation failed");
  }

  std::string ext = (format == "png") ? "png" : "jpg";
  std::string type_str = (format == "png") ? "png" : "jpeg";

  std::string temp_path = create_temp_file_path(ext);
  if (self->temporary_files) {
    self->temporary_files->push_back(temp_path);
  }

  std::string quality_str = std::to_string(quality);
  gboolean saved = FALSE;
  if (format == "png") {
    saved = gdk_pixbuf_save(cropped, temp_path.c_str(), type_str.c_str(), &error, NULL);
  } else {
    saved = gdk_pixbuf_save(cropped, temp_path.c_str(), type_str.c_str(), &error, "quality", quality_str.c_str(), NULL);
  }
  g_object_unref(cropped);

  if (!saved || error) {
    std::string msg = error ? error->message : "Save failed";
    if (error) g_error_free(error);
    return create_error_response("ENCODE_FAILED", msg);
  }

  g_autoptr(FlValue) result = fl_value_new_string(temp_path.c_str());
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

// ─── Helper functions ──────────────────────────────────────────────────────

static FlValue* build_file_map(const std::string& file_path,
                               bool with_data,
                               bool allow_compression,
                               int compression_quality,
                               ImagePickerMasterPlugin* self) {
  std::filesystem::path p(file_path);
  if (!std::filesystem::exists(p)) return nullptr;

  uintmax_t file_size = std::filesystem::file_size(p);
  std::string file_name = p.filename().string();
  std::string mime_type = get_mime_type(file_path);

  std::string final_path = file_path;
  if (allow_compression && is_image_file(file_path)) {
    std::string temp_out = create_temp_file_path("jpg");
    if (compress_image(file_path, temp_out, compression_quality)) {
      final_path = temp_out;
      if (self->temporary_files) {
        self->temporary_files->push_back(temp_out);
      }
      if (std::filesystem::exists(temp_out)) {
        file_size = std::filesystem::file_size(temp_out);
      }
    }
  }

  FlValue* map = fl_value_new_map();
  fl_value_set_string_take(map, "path",     fl_value_new_string(final_path.c_str()));
  fl_value_set_string_take(map, "name",     fl_value_new_string(file_name.c_str()));
  fl_value_set_string_take(map, "size",     fl_value_new_int(static_cast<int64_t>(file_size)));
  fl_value_set_string_take(map, "mimeType", fl_value_new_string(mime_type.c_str()));

  if (with_data) {
    std::vector<uint8_t> bytes = read_file_bytes(final_path);
    fl_value_set_string_take(map, "bytes", fl_value_new_uint8_list(bytes.data(), bytes.size()));
  } else {
    fl_value_set_string_take(map, "bytes", fl_value_new_null());
  }

  return map;
}

static std::vector<uint8_t> read_file_bytes(const std::string& file_path) {
  std::ifstream file(file_path, std::ios::binary | std::ios::ate);
  if (!file.is_open()) return {};

  std::streamsize size = file.tellg();
  file.seekg(0, std::ios::beg);

  std::vector<uint8_t> buffer(size);
  if (file.read(reinterpret_cast<char*>(buffer.data()), size)) {
    return buffer;
  }
  return {};
}

static bool is_image_file(const std::string& file_path) {
  std::string ext = get_file_extension(file_path);
  std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
  return (ext == "jpg" || ext == "jpeg" || ext == "png" ||
          ext == "bmp" || ext == "gif"  || ext == "webp");
}

static std::string get_file_extension(const std::string& file_path) {
  std::filesystem::path p(file_path);
  std::string ext = p.extension().string();
  if (!ext.empty() && ext[0] == '.') ext = ext.substr(1);
  return ext;
}

static std::string create_temp_file_path(const std::string& extension) {
  g_autofree gchar* tmp_dir = g_dir_make_tmp("image_picker_master_XXXXXX", nullptr);
  if (!tmp_dir) return "/tmp/temp." + extension;
  g_autofree gchar* file_path = g_build_filename(tmp_dir, ("file." + extension).c_str(), nullptr);
  return std::string(file_path);
}

static bool compress_image(const std::string& input_path,
                           const std::string& output_path,
                           int quality) {
  GError* error = nullptr;
  GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file(input_path.c_str(), &error);
  if (!pixbuf) {
    if (error) g_error_free(error);
    return false;
  }

  std::string q_str = std::to_string(quality);
  gboolean saved = gdk_pixbuf_save(pixbuf, output_path.c_str(), "jpeg", &error, "quality", q_str.c_str(), NULL);
  g_object_unref(pixbuf);

  if (error) g_error_free(error);
  return saved == TRUE;
}

static void cleanup_temp_files(ImagePickerMasterPlugin* self) {
  if (!self->temporary_files) return;
  for (const auto& path : *(self->temporary_files)) {
    std::filesystem::remove(path);
  }
  self->temporary_files->clear();
}

static FlMethodResponse* create_error_response(const std::string& code,
                                               const std::string& message) {
  return FL_METHOD_RESPONSE(fl_method_error_response_new(code.c_str(), message.c_str(), nullptr));
}

static std::string get_mime_type(const std::string& file_path) {
  g_autofree gchar* content_type = g_content_type_guess(file_path.c_str(), nullptr, 0, nullptr);
  if (!content_type) return "application/octet-stream";

  g_autofree gchar* mime_type = g_content_type_get_mime_type(content_type);
  if (!mime_type) return "application/octet-stream";

  return std::string(mime_type);
}

// ─── GObject boilerplate ───────────────────────────────────────────────────

static void image_picker_master_plugin_dispose(GObject* object) {
  ImagePickerMasterPlugin* self = IMAGE_PICKER_MASTER_PLUGIN(object);
  if (self->temporary_files) {
    cleanup_temp_files(self);
    delete self->temporary_files;
    self->temporary_files = nullptr;
  }
  G_OBJECT_CLASS(image_picker_master_plugin_parent_class)->dispose(object);
}

static void image_picker_master_plugin_class_init(ImagePickerMasterPluginClass* klass) {
  G_OBJECT_CLASS(klass)->dispose = image_picker_master_plugin_dispose;
}

static void image_picker_master_plugin_init(ImagePickerMasterPlugin* self) {
  self->temporary_files = new std::vector<std::string>();
}

void image_picker_master_plugin_register_with_registrar(FlPluginRegistrar* registrar) {
  ImagePickerMasterPlugin* plugin = IMAGE_PICKER_MASTER_PLUGIN(
      g_object_new(image_picker_master_plugin_get_type(), nullptr));

  g_autoptr(FlStandardMethodCodec) codec = fl_standard_method_codec_new();
  g_autoptr(FlMethodChannel) channel = fl_method_channel_new(
      fl_plugin_registrar_get_messenger(registrar),
      "image_picker_master",
      FL_METHOD_CODEC(codec));

  fl_method_channel_set_method_call_handler(
      channel,
      [](FlMethodChannel* channel, FlMethodCall* method_call, gpointer user_data) {
        ImagePickerMasterPlugin* self = IMAGE_PICKER_MASTER_PLUGIN(user_data);
        image_picker_master_plugin_handle_method_call(self, method_call);
      },
      g_object_ref(plugin),
      g_object_unref);

  g_object_unref(plugin);
}
