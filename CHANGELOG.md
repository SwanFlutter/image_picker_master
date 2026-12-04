## 1.0.0

* **Pigeon Architecture Migration:** Fully migrated the plugin to use the modern Pigeon communication protocol (`lib/image_picker_master_pigeon.dart`). Removed legacy `MethodChannelImagePickerMaster` implementation.
* **Stable 1.0.0 Release:** Production-ready release supporting Android, iOS, macOS, Windows, Linux, and Web with native file picking, camera capture, fast image resizing (`resizeImageForCropper`), and native cropping (`cropImageNative`).
* **Dependencies:** Upgraded `plugin_platform_interface` to `^2.1.8` and `pigeon` to `^30.0.4`.

## 0.1.4

* **Flutter 3.50+ & AGP 9 Compatibility:**
  - **Android:** Adapted `build.gradle.kts` with conditional `builtInKotlin` check and `project.extensions.configure` for KGP 2.x and AGP 8/9+ compatibility. Configured `android/gradle.properties` (`kotlin.incremental=false`) to resolve cross-drive Windows build failures. Configured `AndroidManifest.xml` permissions and `FileProvider` (`file_paths.xml`).
  - **iOS:** Updated Podspec and `Package.swift` with automatic permission string injection into `Info.plist` and included Apple Privacy Manifest (`PrivacyInfo.xcprivacy`).
  - **macOS:** Updated Podspec and `Package.swift` with permission string and entitlement injection, plus Apple Privacy Manifest.
  - **Windows:** Updated CMake build scripts linking `gdiplus`, `comdlg32`, `shell32`, `ole32`, `uuid` with `/FS` PDB conflict fixes, Media Foundation camera capture, and HWND message dispatching for safe background thread completion.
  - **Linux:** Updated CMake build scripts with GTK3, GDK-Pixbuf 2.0, GIO, and C++17 standard for file dialogs and image cropping.
* **Native Implementation Migration:** Fully integrated native implementations across all 6 supported platforms (`pickFiles`, `capturePhoto`, `resizeImageForCropper`, `cropImageNative`, `clearTemporaryFiles`).
* **Dependencies:** Upgraded `pigeon` dev dependency to `^30.0.4`.

## 0.1.3

* **Android (Windows cross-drive fix — attempt 2):** The previous fix (`compilerOptions { incremental = false }` inside a `KotlinCompile` task) had no effect because the Kotlin daemon reads the incremental flag from Gradle properties, not from task-level compiler options. Added `android/gradle.properties` with `kotlin.incremental=false`. This is the only reliable way to disable Kotlin incremental compilation at the module level. The task-level block has been removed.



* **Android (Windows fix):** Disabled Kotlin incremental compilation in the plugin's `build.gradle.kts`. Kotlin's incremental compiler uses `File.relativeTo()` to store source paths in its cache. On Windows, when the Pub Cache (`C:\Users\...\AppData\Local\Pub\Cache\`) and the Flutter project are on **different drives** (e.g. `G:\`), `relativeTo()` throws `IllegalArgumentException: this and base files have different roots`, crashing the build. Setting `incremental = false` in `tasks.withType<KotlinCompile>` eliminates the `relativeTo()` call entirely. This setting is scoped to this library only and has no effect on the host app's own incremental compilation.



* **Windows (critical fix):** `ResizeImageForCropper` and `CropImageNative` were calling `shared_result->Success/Error()` directly from a background `std::thread`, which violates Flutter Windows SDK threading requirements and caused the app to crash/close when cropping.
  - Added a message-only `HWND_MESSAGE` dispatch window created at plugin init.
  - Added `PostToMainThread(fn)` helper that queues callbacks under `pending_mutex_` and wakes the platform thread via `PostMessageW(dispatch_hwnd_, WM_APP+1, 0, 0)`.
  - Both background methods now call `PostToMainThread` instead of calling the result directly.
  - Destructor destroys the dispatch window and drains pending callbacks before cleanup.
* **Windows (data race fix):** All accesses to `temporary_files_` (push in `CreateTempFilePath`, push in bg threads, iterate+clear in `CleanupTempFiles`) are now protected by `temp_files_mutex_` (`std::mutex`).
* **Windows (phantom path fix):** `ResizeImageForCropper` previously called `CreateTempFilePath("jpg")` to get a UUID string but wrote to a different path, leaving a non-existent entry in `temporary_files_`. Now uses `CoCreateGuid` directly without registering a phantom path.



* **All platforms:** Added `cropImageNative()` — full decode → rotate → crop → encode pipeline running on a native background thread/queue. Replaces the pure-Dart `compute()` isolate (~3,700 ms) with ~115 ms native execution on a 2 MB JPEG.
  - Supports output formats: `"jpeg"` (default), `"png"`, `"webp_lossy"`, `"webp_lossless"`.
  - Android: `BitmapFactory.inSampleSize` + `Bitmap.compress(WEBP_LOSSY/LOSSLESS/JPEG/PNG)`. WEBP_LOSSY/LOSSLESS falls back to legacy `WEBP` on API < 30.
  - iOS: `CGImageSourceCreateThumbnailAtIndex` + `UIImage.jpegData` / `pngData`. WebP falls back to JPEG (no native iOS WebP encoder).
  - macOS: `CGImageSourceCreateThumbnailAtIndex` + `NSBitmapImageRep` JPEG/PNG. WebP falls back to JPEG.
  - Windows: GDI+ `GetThumbnailImage` + `Bitmap.Save` JPEG/PNG on `std::thread`. WebP falls back to JPEG.
  - Linux: `gdk_pixbuf_scale_simple` + `gdk_pixbuf_save` JPEG/PNG. WebP falls back to JPEG.
  - Web: Canvas 2D rotation → crop → `toDataURL` with `image/jpeg`, `image/png`, or `image/webp`.



* **iOS:** Added `resizeImageForCropper()` — uses `CGImageSourceCreateThumbnailAtIndex` (ImageIO framework) for native thumbnail decode with EXIF rotation support. Completes in ~50 ms vs ~10 s in pure Dart.
* **macOS:** Added `resizeImageForCropper()` — same ImageIO path as iOS; encodes via `NSBitmapImageRep` JPEG compression.
* **Windows:** Added `resizeImageForCropper()` — uses GDI+ `Bitmap::GetThumbnailImage` on a background `std::thread`. Output written to `%TEMP%\cropper_preview\`.
* **Linux:** Added `resizeImageForCropper()` — uses `gdk_pixbuf_scale_simple` with `GDK_INTERP_BILINEAR` (native C). Output written to `/tmp/cropper_preview/`.
* **Web:** Added `resizeImageForCropper()` — loads the blob URL into an `<img>`, draws it at target size via `CanvasRenderingContext2D.drawImage` (browser native compositor), returns a new JPEG blob URL.
* **Web stub:** Added matching `resizeImageForCropper()` override.
