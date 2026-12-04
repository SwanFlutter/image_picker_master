import Flutter
import UIKit
import MobileCoreServices
import UniformTypeIdentifiers

public class ImagePickerMasterPlugin: NSObject, FlutterPlugin {

    // ─── Channel ──────────────────────────────────────────────────────────
    private var channel: FlutterMethodChannel?

    // ─── Per-call state (reset on every method call) ──────────────────────
    // Keeping call state here (not as loose ivars) prevents state bleeding
    // between sequential calls.
    private var pendingCall: PendingCall?

    /// Wraps one in-flight method call's result + options.
    /// Using a class so it can be captured by reference in closures.
    private class PendingCall {
        let result: FlutterResult
        var allowMultiple:      Bool     = false
        var fileType:           String   = "all"
        var allowedExtensions:  [String]?
        var withData:           Bool     = false
        var allowCompression:   Bool     = false
        var compressionQuality: CGFloat  = 0.8
        var isCapturePhotoMode: Bool     = false
        var temporaryFiles:     [URL]    = []   // per-call temp files (plugin-wide cleanup also exists)

        private var consumed = false

        init(_ result: @escaping FlutterResult) { self.result = result }

        /// Call result exactly once; subsequent calls are no-ops.
        func send(_ value: Any?) {
            guard !consumed else { return }
            consumed = true
            result(value)
        }

        func sendError(_ code: String, _ message: String, _ details: Any? = nil) {
            guard !consumed else { return }
            consumed = true
            result(FlutterError(code: code, message: message, details: details))
        }
    }

    // Plugin-wide temporary files (for clearTemporaryFiles across calls)
    private var allTemporaryFiles: [URL] = []

    // ─── Registration ─────────────────────────────────────────────────────

    public static func register(with registrar: FlutterPluginRegistrar) {
        let channel = FlutterMethodChannel(
            name: "image_picker_master",
            binaryMessenger: registrar.messenger())
        let instance = ImagePickerMasterPlugin()
        instance.channel = channel
        registrar.addMethodCallDelegate(instance, channel: channel)
    }

    // ─── Method dispatch ──────────────────────────────────────────────────

    public func handle(_ call: FlutterMethodCall, result: @escaping FlutterResult) {
        switch call.method {

        case "getPlatformVersion":
            result("iOS " + UIDevice.current.systemVersion)

        case "pickFiles":
            guard let args = call.arguments as? [String: Any] else {
                result(FlutterError(code: "INVALID_ARGUMENTS",
                                    message: "Arguments must be a map", details: nil))
                return
            }
            let pending = PendingCall(result)
            pendingCall = pending
            pickFiles(arguments: args, pending: pending)

        case "capturePhoto":
            guard let args = call.arguments as? [String: Any] else {
                result(FlutterError(code: "INVALID_ARGUMENTS",
                                    message: "Arguments must be a map", details: nil))
                return
            }
            let pending = PendingCall(result)
            pendingCall = pending
            capturePhoto(arguments: args, pending: pending)

        case "clearTemporaryFiles":
            clearAllTemporaryFiles()
            result(nil)

        case "resizeImageForCropper":
            guard let args = call.arguments as? [String: Any] else {
                result(FlutterError(code: "INVALID_ARGUMENTS",
                                    message: "Arguments must be a map", details: nil))
                return
            }
            resizeImageForCropper(arguments: args, result: result)

        case "cropImageNative":
            guard let args = call.arguments as? [String: Any] else {
                result(FlutterError(code: "INVALID_ARGUMENTS",
                                    message: "Arguments must be a map", details: nil))
                return
            }
            cropImageNative(arguments: args, result: result)

        default:
            result(FlutterMethodNotImplemented)
        }
    }

    // ─── View controller helpers ──────────────────────────────────────────

    private func getRootViewController() -> UIViewController? {
        if #available(iOS 13.0, *) {
            let scenes = UIApplication.shared.connectedScenes
                .filter { $0.activationState == .foregroundActive }
                .compactMap { $0 as? UIWindowScene }
            if let window = scenes.first?.windows.first(where: { $0.isKeyWindow })
                            ?? scenes.first?.windows.first {
                return window.rootViewController
            }
        }
        return UIApplication.shared.keyWindow?.rootViewController
    }

    private func topMostViewController(base: UIViewController?) -> UIViewController? {
        guard let base = base else { return nil }
        if let nav = base as? UINavigationController {
            return topMostViewController(base: nav.visibleViewController)
        }
        if let tab = base as? UITabBarController {
            return topMostViewController(base: tab.selectedViewController)
        }
        if let presented = base.presentedViewController {
            return topMostViewController(base: presented)
        }
        return base
    }

    // ─── pickFiles ────────────────────────────────────────────────────────

    private func pickFiles(arguments: [String: Any], pending: PendingCall) {
        pending.isCapturePhotoMode = false
        pending.fileType           = arguments["type"]             as? String ?? "all"
        pending.allowMultiple      = arguments["allowMultiple"]    as? Bool   ?? false
        pending.allowedExtensions  = arguments["allowedExtensions"] as? [String]
        pending.withData           = arguments["withData"]          as? Bool   ?? false
        pending.allowCompression   = arguments["allowCompression"]   as? Bool   ?? false

        if let quality = arguments["compressionQuality"] as? Int {
            pending.compressionQuality = CGFloat(quality) / 100.0
        }

        DispatchQueue.main.async { [weak self] in
            self?.presentPicker(pending: pending)
        }
    }

    private func presentPicker(pending: PendingCall) {
        guard let root = getRootViewController(),
              let top  = topMostViewController(base: root) else {
            pending.sendError("NO_VIEW_CONTROLLER", "Cannot find root view controller")
            return
        }

        if #available(iOS 14.0, *) {
            var config = PHPickerConfiguration()
            config.selectionLimit = pending.allowMultiple ? 0 : 1

            switch pending.fileType {
            case "image":    config.filter = .images
            case "video":    config.filter = .videos
            case "audio":    config.filter = .any(of: [.livePhotos, .videos])
            case "document": config.filter = nil
            case "custom":   config.filter = nil
            default:         config.filter = nil
            }

            let picker = PHPickerViewController(configuration: config)
            picker.delegate = self
            top.present(picker, animated: true)
        } else {
            let docPicker = UIDocumentPickerViewController(
                documentTypes: getDocumentTypes(for: pending),
                in: .import)
            docPicker.delegate = self
            docPicker.allowsMultipleSelection = pending.allowMultiple
            top.present(docPicker, animated: true)
        }
    }

    // ─── capturePhoto ─────────────────────────────────────────────────────

    private func capturePhoto(arguments: [String: Any], pending: PendingCall) {
        pending.isCapturePhotoMode = true
        pending.allowCompression   = arguments["allowCompression"] as? Bool ?? false
        pending.withData           = arguments["withData"]         as? Bool ?? false

        if let quality = arguments["compressionQuality"] as? Int {
            pending.compressionQuality = CGFloat(quality) / 100.0
        }

        DispatchQueue.main.async { [weak self] in
            guard let self = self else { return }

            guard UIImagePickerController.isSourceTypeAvailable(.camera) else {
                pending.sendError("NO_CAMERA", "Camera is not available on this device")
                return
            }

            guard let root = self.getRootViewController(),
                  let top  = self.topMostViewController(base: root) else {
                pending.sendError("NO_VIEW_CONTROLLER", "Cannot find root view controller")
                return
            }

            let picker = UIImagePickerController()
            picker.sourceType    = .camera
            picker.mediaTypes    = [kUTTypeImage as String]
            picker.allowsEditing = false
            picker.delegate      = self
            top.present(picker, animated: true)
        }
    }

    // ─── clearTemporaryFiles ──────────────────────────────────────────────

    private func clearAllTemporaryFiles() {
        for url in allTemporaryFiles {
            try? FileManager.default.removeItem(at: url)
        }
        allTemporaryFiles.removeAll()
    }

    // ─── resizeImageForCropper ────────────────────────────────────────────

    private func resizeImageForCropper(arguments: [String: Any], result: @escaping FlutterResult) {
        guard let path = arguments["path"] as? String else {
            result(FlutterError(code: "INVALID_ARGUMENTS", message: "path is required", details: nil))
            return
        }
        let maxSize = arguments["maxSize"] as? Int ?? 1024

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let fileURL = URL(fileURLWithPath: path)

            guard let imageSource = CGImageSourceCreateWithURL(fileURL as CFURL, nil) else {
                DispatchQueue.main.async { result(path) }
                return
            }

            let options: [CFString: Any] = [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceThumbnailMaxPixelSize: maxSize,
                kCGImageSourceCreateThumbnailWithTransform: true
            ]

            guard let thumbnail = CGImageSourceCreateThumbnailAtIndex(imageSource, 0, options as CFDictionary) else {
                DispatchQueue.main.async { result(path) }
                return
            }

            let uiImage = UIImage(cgImage: thumbnail)
            guard let jpegData = uiImage.jpegData(compressionQuality: 0.85) else {
                DispatchQueue.main.async { result(path) }
                return
            }

            let tempDir = FileManager.default.temporaryDirectory.appendingPathComponent("cropper_preview")
            try? FileManager.default.createDirectory(at: tempDir, withIntermediateDirectories: true)
            let outFile = tempDir.appendingPathComponent("preview_\(UUID().uuidString).jpg")

            do {
                try jpegData.write(to: outFile)
                self?.allTemporaryFiles.append(outFile)
                DispatchQueue.main.async { result(outFile.path) }
            } catch {
                DispatchQueue.main.async { result(path) }
            }
        }
    }

    // ─── cropImageNative ──────────────────────────────────────────────────

    private func cropImageNative(arguments: [String: Any], result: @escaping FlutterResult) {
        guard let path = arguments["path"] as? String else {
            result(FlutterError(code: "INVALID_ARGUMENTS", message: "path is required", details: nil))
            return
        }
        let cropX      = CGFloat((arguments["cropX"]      as? NSNumber)?.doubleValue ?? 0.0)
        let cropY      = CGFloat((arguments["cropY"]      as? NSNumber)?.doubleValue ?? 0.0)
        let cropW      = CGFloat((arguments["cropW"]      as? NSNumber)?.doubleValue ?? 1.0)
        let cropH      = CGFloat((arguments["cropH"]      as? NSNumber)?.doubleValue ?? 1.0)
        let containerW = CGFloat((arguments["containerW"] as? NSNumber)?.doubleValue ?? 1.0)
        let containerH = CGFloat((arguments["containerH"] as? NSNumber)?.doubleValue ?? 1.0)
        let rotation   = (arguments["rotation"] as? Int) ?? 0
        let quality    = CGFloat((arguments["quality"] as? Int) ?? 85) / 100.0
        let format     = (arguments["format"] as? String ?? "jpeg").lowercased()
        let maxSize    = (arguments["maxSize"] as? Int) ?? 1200

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let fileURL = URL(fileURLWithPath: path)
            guard let imageSource = CGImageSourceCreateWithURL(fileURL as CFURL, nil) else {
                DispatchQueue.main.async {
                    result(FlutterError(code: "DECODE_FAILED", message: "Cannot open image source", details: nil))
                }
                return
            }

            let options: [CFString: Any] = [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceThumbnailMaxPixelSize: maxSize,
                kCGImageSourceCreateThumbnailWithTransform: true
            ]

            guard let cgImage = CGImageSourceCreateThumbnailAtIndex(imageSource, 0, options as CFDictionary) else {
                DispatchQueue.main.async {
                    result(FlutterError(code: "DECODE_FAILED", message: "Cannot decode thumbnail", details: nil))
                }
                return
            }

            var image = UIImage(cgImage: cgImage)

            if rotation != 0 {
                let radians = CGFloat(rotation) * .pi / 180.0
                var newSize = CGRect(origin: .zero, size: image.size)
                    .applying(CGAffineTransform(rotationAngle: radians)).size
                newSize.width  = floor(newSize.width)
                newSize.height = floor(newSize.height)

                UIGraphicsBeginImageContextWithOptions(newSize, false, image.scale)
                if let context = UIGraphicsGetCurrentContext() {
                    context.translateBy(x: newSize.width / 2.0, y: newSize.height / 2.0)
                    context.rotate(by: radians)
                    image.draw(in: CGRect(x: -image.size.width / 2.0,
                                          y: -image.size.height / 2.0,
                                          width: image.size.width,
                                          height: image.size.height))
                    if let rotated = UIGraphicsGetImageFromCurrentImageContext() {
                        image = rotated
                    }
                }
                UIGraphicsEndImageContext()
            }

            let imgW = image.size.width
            let imgH = image.size.height
            let imgAspect  = imgW / imgH
            let contAspect = containerW / containerH
            var displayedW: CGFloat = 0
            var displayedH: CGFloat = 0
            var offsetX:    CGFloat = 0
            var offsetY:    CGFloat = 0

            if imgAspect > contAspect {
                displayedW = containerW
                displayedH = containerW / imgAspect
                offsetY    = (containerH - displayedH) / 2.0
            } else {
                displayedH = containerH
                displayedW = containerH * imgAspect
                offsetX    = (containerW - displayedW) / 2.0
            }

            let scaleX = imgW / displayedW
            let scaleY = imgH / displayedH

            let sx = max(0, (cropX - offsetX) * scaleX)
            let sy = max(0, (cropY - offsetY) * scaleY)
            let sw = min(imgW - sx, cropW * scaleX)
            let sh = min(imgH - sy, cropH * scaleY)

            let cropRect = CGRect(x: sx, y: sy, width: sw, height: sh)

            guard let cgSrc = image.cgImage,
                  let croppedCg = cgSrc.cropping(to: cropRect) else {
                DispatchQueue.main.async {
                    result(FlutterError(code: "CROP_FAILED", message: "CGImage cropping failed", details: nil))
                }
                return
            }

            let croppedImage = UIImage(cgImage: croppedCg)

            let encodedData: Data?
            let ext: String
            if format == "png" {
                encodedData = croppedImage.pngData()
                ext = "png"
            } else {
                encodedData = croppedImage.jpegData(compressionQuality: quality)
                ext = "jpg"
            }

            guard let dataToSave = encodedData else {
                DispatchQueue.main.async {
                    result(FlutterError(code: "ENCODE_FAILED", message: "Failed to encode image", details: nil))
                }
                return
            }

            let tempDir = FileManager.default.temporaryDirectory.appendingPathComponent("cropper_output")
            try? FileManager.default.createDirectory(at: tempDir, withIntermediateDirectories: true)
            let outFile = tempDir.appendingPathComponent("crop_\(UUID().uuidString).\(ext)")

            do {
                try dataToSave.write(to: outFile)
                self?.allTemporaryFiles.append(outFile)
                DispatchQueue.main.async { result(outFile.path) }
            } catch {
                DispatchQueue.main.async {
                    result(FlutterError(code: "WRITE_FAILED", message: error.localizedDescription, details: nil))
                }
            }
        }
    }

    // ─── File processing ──────────────────────────────────────────────────

    private func processFileURL(_ url: URL, pending: PendingCall) -> [String: Any]? {
        let path     = url.path
        let name     = url.lastPathComponent
        let size     = (try? FileManager.default.attributesOfItem(atPath: path)[.size] as? Int) ?? 0
        let mimeType = getMimeType(for: url)

        var map: [String: Any] = [
            "path":     path,
            "name":     name,
            "size":     size,
            "mimeType": mimeType,
            "bytes":    NSNull()
        ]

        if pending.withData {
            if let data = try? Data(contentsOf: url) {
                if pending.allowCompression, mimeType.hasPrefix("image/"),
                   let image = UIImage(data: data),
                   let compressed = image.jpegData(compressionQuality: pending.compressionQuality) {
                    map["bytes"] = FlutterStandardTypedData(bytes: compressed)
                } else {
                    map["bytes"] = FlutterStandardTypedData(bytes: data)
                }
            }
        }
        return map
    }

    private func getMimeType(for url: URL) -> String {
        let ext = url.pathExtension.lowercased()
        if #available(iOS 14.0, *), let uti = UTType(filenameExtension: ext) {
            return uti.preferredMIMEType ?? "application/octet-stream"
        }
        if let unmanaged = UTTypeCreatePreferredIdentifierForTag(
            kUTTagClassFilenameExtension, ext as CFString, nil) {
            let uti = unmanaged.takeRetainedValue()
            if let mime = UTTypeCopyPreferredTagWithClass(uti, kUTTagClassMIMEType) {
                return mime.takeRetainedValue() as String
            }
        }
        return "application/octet-stream"
    }

    private func getDocumentTypes(for pending: PendingCall) -> [String] {
        switch pending.fileType {
        case "image":    return [kUTTypeImage as String]
        case "video":    return [kUTTypeMovie as String]
        case "audio":    return [kUTTypeAudio as String]
        case "document": return [kUTTypePDF as String, kUTTypeText as String, kUTTypeSpreadsheet as String]
        case "custom":
            return pending.allowedExtensions?.compactMap { ext in
                if let uti = UTTypeCreatePreferredIdentifierForTag(
                    kUTTagClassFilenameExtension, ext as CFString, nil)?.takeRetainedValue() {
                    return uti as String
                }
                return nil
            } ?? [kUTTypeItem as String]
        default:         return [kUTTypeItem as String]
        }
    }
}

// ─── PHPickerViewControllerDelegate ───────────────────────────────────────

@available(iOS 14.0, *)
extension ImagePickerMasterPlugin: PHPickerViewControllerDelegate {
    public func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
        picker.dismiss(animated: true)

        guard let pending = pendingCall else { return }

        if results.isEmpty {
            pending.send(nil)
            return
        }

        let group = DispatchGroup()
        var files: [[String: Any]] = []
        let lock = NSLock()

        for result in results {
            group.enter()
            let provider = result.itemProvider

            if provider.hasItemConformingToTypeIdentifier(UTType.item.identifier) {
                provider.loadFileRepresentation(forTypeIdentifier: UTType.item.identifier) { [weak self] url, error in
                    defer { group.leave() }
                    guard let self = self, let srcURL = url else { return }

                    let tempDir = FileManager.default.temporaryDirectory
                    let destURL = tempDir.appendingPathComponent(UUID().uuidString + "_" + srcURL.lastPathComponent)

                    try? FileManager.default.copyItem(at: srcURL, to: destURL)
                    self.allTemporaryFiles.append(destURL)
                    pending.temporaryFiles.append(destURL)

                    if let fileData = self.processFileURL(destURL, pending: pending) {
                        lock.lock()
                        files.append(fileData)
                        lock.unlock()
                    }
                }
            } else {
                group.leave()
            }
        }

        group.notify(queue: .main) {
            pending.send(files.isEmpty ? nil : files)
        }
    }
}

// ─── UIDocumentPickerDelegate ─────────────────────────────────────────────

extension ImagePickerMasterPlugin: UIDocumentPickerDelegate {
    public func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        guard let pending = pendingCall else { return }

        var files: [[String: Any]] = []
        for url in urls {
            if let fileData = processFileURL(url, pending: pending) {
                files.append(fileData)
            }
        }
        pending.send(files.isEmpty ? nil : files)
    }

    public func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) {
        pendingCall?.send(nil)
    }
}

// ─── UIImagePickerControllerDelegate ──────────────────────────────────────

extension ImagePickerMasterPlugin: UIImagePickerControllerDelegate, UINavigationControllerDelegate {
    public func imagePickerController(_ picker: UIImagePickerController,
                                     didFinishPickingMediaWithInfo info: [UIImagePickerController.InfoKey : Any]) {
        picker.dismiss(animated: true)

        guard let pending = pendingCall else { return }

        if pending.isCapturePhotoMode {
            guard let image = info[.originalImage] as? UIImage else {
                pending.sendError("CAPTURE_ERROR", "Cannot retrieve captured image")
                return
            }

            let quality = pending.allowCompression ? pending.compressionQuality : 1.0
            guard let jpegData = image.jpegData(compressionQuality: quality) else {
                pending.sendError("ENCODE_ERROR", "Cannot encode captured image to JPEG")
                return
            }

            let tempDir = FileManager.default.temporaryDirectory
            let fileName = "captured_\(UUID().uuidString).jpg"
            let destURL  = tempDir.appendingPathComponent(fileName)

            do {
                try jpegData.write(to: destURL)
                allTemporaryFiles.append(destURL)
                pending.temporaryFiles.append(destURL)

                let size = (try? FileManager.default.attributesOfItem(atPath: destURL.path)[.size] as? Int) ?? jpegData.count

                var map: [String: Any] = [
                    "path":     destURL.path,
                    "name":     fileName,
                    "size":     size,
                    "mimeType": "image/jpeg",
                    "bytes":    NSNull()
                ]
                if pending.withData {
                    map["bytes"] = FlutterStandardTypedData(bytes: jpegData)
                }

                pending.send(map)
            } catch {
                pending.sendError("WRITE_ERROR", "Failed to save captured photo: \(error.localizedDescription)")
            }

        } else {
            guard let imageURL = info[.imageURL] as? URL else {
                pending.send(nil)
                return
            }
            if let fileData = processFileURL(imageURL, pending: pending) {
                pending.send([fileData])
            } else {
                pending.send(nil)
            }
        }
    }

    public func imagePickerControllerDidCancel(_ picker: UIImagePickerController) {
        picker.dismiss(animated: true)
        pendingCall?.send(nil)
    }
}
