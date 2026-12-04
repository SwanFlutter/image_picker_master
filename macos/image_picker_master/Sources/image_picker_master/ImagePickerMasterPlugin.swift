import Cocoa
import FlutterMacOS
import UniformTypeIdentifiers
import AVFoundation

public class ImagePickerMasterPlugin: NSObject, FlutterPlugin, AVCapturePhotoCaptureDelegate {
    private var channel: FlutterMethodChannel?
    private var result: FlutterResult?
    private var allowMultiple = false
    private var fileType = "all"
    private var allowedExtensions: [String]?
    private var withData = false
    private var allowCompression = false
    private var compressionQuality: Double = 0.8
    private var temporaryFiles: [URL] = []

    public static func register(with registrar: FlutterPluginRegistrar) {
        let channel = FlutterMethodChannel(name: "image_picker_master", binaryMessenger: registrar.messenger)
        let instance = ImagePickerMasterPlugin()
        instance.channel = channel
        registrar.addMethodCallDelegate(instance, channel: channel)
    }

    public func handle(_ call: FlutterMethodCall, result: @escaping FlutterResult) {
        self.result = result

        switch call.method {
        case "getPlatformVersion":
            result("macOS " + ProcessInfo.processInfo.operatingSystemVersionString)

        case "pickFiles":
            guard let arguments = call.arguments as? [String: Any] else {
                result(FlutterError(code: "INVALID_ARGUMENTS", message: "Invalid arguments", details: nil))
                return
            }
            pickFiles(arguments: arguments)

        case "clearTemporaryFiles":
            clearTemporaryFiles()
            result(nil)

        case "capturePhoto":
            guard let arguments = call.arguments as? [String: Any] else {
                result(FlutterError(code: "INVALID_ARGUMENTS", message: "Invalid arguments", details: nil))
                return
            }
            capturePhoto(arguments: arguments)

        case "resizeImageForCropper":
            guard let arguments = call.arguments as? [String: Any] else {
                result(FlutterError(code: "INVALID_ARGUMENTS", message: "Invalid arguments", details: nil))
                return
            }
            resizeImageForCropper(arguments: arguments)

        case "cropImageNative":
            guard let arguments = call.arguments as? [String: Any] else {
                result(FlutterError(code: "INVALID_ARGUMENTS", message: "Invalid arguments", details: nil))
                return
            }
            cropImageNative(arguments: arguments)

        default:
            result(FlutterMethodNotImplemented)
        }
    }

    private func pickFiles(arguments: [String: Any]) {
        fileType = arguments["type"] as? String ?? "all"
        allowMultiple = arguments["allowMultiple"] as? Bool ?? false
        allowedExtensions = arguments["allowedExtensions"] as? [String]
        withData = arguments["withData"] as? Bool ?? false
        allowCompression = arguments["allowCompression"] as? Bool ?? false

        if let quality = arguments["compressionQuality"] as? Int {
            compressionQuality = Double(quality) / 100.0
        }

        DispatchQueue.main.async {
            self.showFilePicker()
        }
    }

    private func showFilePicker() {
        let openPanel = NSOpenPanel()
        openPanel.canChooseDirectories = false
        openPanel.canChooseFiles = true
        openPanel.allowsMultipleSelection = allowMultiple

        // Configure file types
        if #available(macOS 11.0, *) {
            openPanel.allowedContentTypes = getContentTypes()
        } else {
            openPanel.allowedFileTypes = getFileTypes()
        }

        openPanel.begin { [weak self] response in
            guard let self = self else { return }

            if response == .OK {
                self.processSelectedFiles(urls: openPanel.urls)
            } else {
                self.result?(nil)
            }
        }
    }

    @available(macOS 11.0, *)
    private func getContentTypes() -> [UTType] {
        switch fileType {
        case "image":
            return getImageUTTypes()
        case "video":
            return getVideoUTTypes()
        case "audio":
            return getAudioUTTypes()
        case "document":
            return getDocumentUTTypes()
        case "custom":
            if let extensions = allowedExtensions {
                return extensions.compactMap { UTType(filenameExtension: $0) }
            }
            return [.data]
        default:
            return [.data]
        }
    }

    @available(macOS 11.0, *)
    private func getImageUTTypes() -> [UTType] {
        var types: [UTType] = [.image, .jpeg, .png, .gif, .bmp, .tiff, .heic]

        // Add WebP if available
        if let webpType = UTType("org.webmproject.webp") {
            types.append(webpType)
        }

        return types
    }

    @available(macOS 11.0, *)
    private func getVideoUTTypes() -> [UTType] {
        var types: [UTType] = [.movie, .video, .mpeg4Movie, .quickTimeMovie, .avi]

        // Add MP4 if available
        if let mp4Type = UTType("public.mpeg-4") {
            types.append(mp4Type)
        }

        return types
    }

    @available(macOS 11.0, *)
    private func getAudioUTTypes() -> [UTType] {
        var types: [UTType] = [.audio, .mp3, .wav, .aiff]

        // Add M4A/AAC if available
        if let m4aType = UTType("com.apple.m4a-audio") {
            types.append(m4aType)
        }

        return types
    }

    @available(macOS 11.0, *)
    private func getDocumentUTTypes() -> [UTType] {
        var types: [UTType] = [
            .pdf, .text, .rtf, .plainText,
            .html, .xml, .json,
            .zip, .archive
        ]

        // Add Microsoft Office types if available
        if let doc = UTType("com.microsoft.word.doc") { types.append(doc) }
        if let docx = UTType("org.openxmlformats.wordprocessingml.document") { types.append(docx) }
        if let xls = UTType("com.microsoft.excel.xls") { types.append(xls) }
        if let xlsx = UTType("org.openxmlformats.spreadsheetml.sheet") { types.append(xlsx) }
        if let ppt = UTType("com.microsoft.powerpoint.ppt") { types.append(ppt) }
        if let pptx = UTType("org.openxmlformats.presentationml.presentation") { types.append(pptx) }

        return types
    }

    private func getFileTypes() -> [String] {
        switch fileType {
        case "image":
            return ["jpg", "jpeg", "png", "gif", "bmp", "tiff", "heic", "webp"]
        case "video":
            return ["mp4", "mov", "avi", "mkv", "webm", "m4v", "3gp"]
        case "audio":
            return ["mp3", "wav", "aac", "m4a", "flac", "ogg", "wma"]
        case "document":
            return [
                "pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx",
                "txt", "rtf", "csv", "json", "xml", "zip", "rar", "7z"
            ]
        case "custom":
            return allowedExtensions ?? []
        default:
            return []
        }
    }

    private func processSelectedFiles(urls: [URL]) {
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            guard let self = self else { return }

            var fileMaps: [[String: Any]] = []

            for url in urls {
                if let fileMap = self.processFile(url: url) {
                    fileMaps.append(fileMap)
                }
            }

            DispatchQueue.main.async {
                self.result?(fileMaps.isEmpty ? nil : fileMaps)
            }
        }
    }

    private func processFile(url: URL) -> [String: Any]? {
        let fileManager = FileManager.default

        guard fileManager.fileExists(atPath: url.path) else {
            return nil
        }

        do {
            let attributes = try fileManager.attributesOfItem(atPath: url.path)
            let fileSize = attributes[.size] as? Int64 ?? 0
            let fileName = url.lastPathComponent
            let mimeType = getMimeType(url: url)

            // Create a temporary copy to ensure access
            let tempDir = fileManager.temporaryDirectory
            let tempUrl = tempDir.appendingPathComponent(UUID().uuidString + "_" + fileName)

            try fileManager.copyItem(at: url, to: tempUrl)
            temporaryFiles.append(tempUrl)

            var fileMap: [String: Any] = [
                "path": tempUrl.path,
                "name": fileName,
                "size": fileSize,
                "mimeType": mimeType,
                "bytes": NSNull()
            ]

            if withData {
                var fileData = try Data(contentsOf: tempUrl)

                if allowCompression && isImageFile(url: tempUrl) {
                    if let compressedData = compressImage(data: fileData) {
                        fileData = compressedData
                    }
                }

                fileMap["bytes"] = FlutterStandardTypedData(bytes: fileData)
            }

            return fileMap
        } catch {
            return nil
        }
    }

    private func isImageFile(url: URL) -> Bool {
        let extensionName = url.pathExtension.lowercased()
        let imageExtensions = ["jpg", "jpeg", "png", "gif", "bmp", "tiff", "heic", "webp"]
        return imageExtensions.contains(extensionName)
    }

    private func compressImage(data: Data) -> Data? {
        guard let image = NSImage(data: data) else { return nil }

        guard let tiffRepresentation = image.tiffRepresentation,
              let bitmapImage = NSBitmapImageRep(data: tiffRepresentation) else {
            return nil
        }

        return bitmapImage.representation(using: .jpeg, properties: [.compressionFactor: compressionQuality])
    }

    private func getMimeType(url: URL) -> String {
        let pathExtension = url.pathExtension.lowercased()

        if #available(macOS 11.0, *) {
            if let type = UTType(filenameExtension: pathExtension),
               let mimeType = type.preferredMIMEType {
                return mimeType
            }
        }

        // Fallback for older macOS versions or unknown types
        switch pathExtension {
        case "jpg", "jpeg":
            return "image/jpeg"
        case "png":
            return "image/png"
        case "gif":
            return "image/gif"
        case "pdf":
            return "application/pdf"
        case "mp4":
            return "video/mp4"
        case "mp3":
            return "audio/mpeg"
        case "txt":
            return "text/plain"
        default:
            return "application/octet-stream"
        }
    }

    private func clearTemporaryFiles() {
        let fileManager = FileManager.default
        for url in temporaryFiles {
            try? fileManager.removeItem(at: url)
        }
        temporaryFiles.removeAll()
    }

    // ─── resizeImageForCropper ────────────────────────────────────────────

    private func resizeImageForCropper(arguments: [String: Any]) {
        guard let path = arguments["path"] as? String else {
            result?(path)
            return
        }
        let maxSize = arguments["maxSize"] as? Int ?? 1024

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let fileURL = URL(fileURLWithPath: path)

            guard let imageSource = CGImageSourceCreateWithURL(fileURL as CFURL, nil) else {
                DispatchQueue.main.async { self?.result?(path) }
                return
            }

            let options: [CFString: Any] = [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceThumbnailMaxPixelSize: maxSize,
                kCGImageSourceCreateThumbnailWithTransform: true
            ]

            guard let thumbnail = CGImageSourceCreateThumbnailAtIndex(imageSource, 0, options as CFDictionary) else {
                DispatchQueue.main.async { self?.result?(path) }
                return
            }

            let bitmapRep = NSBitmapImageRep(cgImage: thumbnail)
            guard let jpegData = bitmapRep.representation(using: .jpeg, properties: [.compressionFactor: 0.85]) else {
                DispatchQueue.main.async { self?.result?(path) }
                return
            }

            let tempDir = FileManager.default.temporaryDirectory.appendingPathComponent("cropper_preview")
            try? FileManager.default.createDirectory(at: tempDir, withIntermediateDirectories: true)
            let outFile = tempDir.appendingPathComponent("preview_\(UUID().uuidString).jpg")

            do {
                try jpegData.write(to: outFile)
                self?.temporaryFiles.append(outFile)
                DispatchQueue.main.async { self?.result?(outFile.path) }
            } catch {
                DispatchQueue.main.async { self?.result?(path) }
            }
        }
    }

    // ─── cropImageNative ──────────────────────────────────────────────────

    private func cropImageNative(arguments: [String: Any]) {
        guard let path = arguments["path"] as? String else {
            result?(FlutterError(code: "INVALID_ARGUMENTS", message: "path is required", details: nil))
            return
        }
        let cropX      = CGFloat((arguments["cropX"]      as? NSNumber)?.doubleValue ?? 0.0)
        let cropY      = CGFloat((arguments["cropY"]      as? NSNumber)?.doubleValue ?? 0.0)
        let cropW      = CGFloat((arguments["cropW"]      as? NSNumber)?.doubleValue ?? 1.0)
        let cropH      = CGFloat((arguments["cropH"]      as? NSNumber)?.doubleValue ?? 1.0)
        let containerW = CGFloat((arguments["containerW"] as? NSNumber)?.doubleValue ?? 1.0)
        let containerH = CGFloat((arguments["containerH"] as? NSNumber)?.doubleValue ?? 1.0)
        let rotation   = (arguments["rotation"] as? Int) ?? 0
        let quality    = (arguments["quality"] as? Int) ?? 85
        let format     = (arguments["format"] as? String ?? "jpeg").lowercased()
        let maxSize    = (arguments["maxSize"] as? Int) ?? 1200

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let fileURL = URL(fileURLWithPath: path)
            guard let imageSource = CGImageSourceCreateWithURL(fileURL as CFURL, nil) else {
                DispatchQueue.main.async {
                    self?.result?(FlutterError(code: "DECODE_FAILED", message: "Cannot open image source", details: nil))
                }
                return
            }

            let options: [CFString: Any] = [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceThumbnailMaxPixelSize: maxSize,
                kCGImageSourceCreateThumbnailWithTransform: true
            ]

            guard var cgImage = CGImageSourceCreateThumbnailAtIndex(imageSource, 0, options as CFDictionary) else {
                DispatchQueue.main.async {
                    self?.result?(FlutterError(code: "DECODE_FAILED", message: "Cannot decode thumbnail", details: nil))
                }
                return
            }

            if rotation != 0 {
                let radians = CGFloat(rotation) * .pi / 180.0
                let origW = CGFloat(cgImage.width)
                let origH = CGFloat(cgImage.height)
                var newSize = CGRect(origin: .zero, size: CGSize(width: origW, height: origH))
                    .applying(CGAffineTransform(rotationAngle: radians)).size
                newSize.width  = floor(newSize.width)
                newSize.height = floor(newSize.height)

                if let colorSpace = cgImage.colorSpace,
                   let context = CGContext(data: nil,
                                           width: Int(newSize.width),
                                           height: Int(newSize.height),
                                           bitsPerComponent: cgImage.bitsPerComponent,
                                           bytesPerRow: 0,
                                           space: colorSpace,
                                           bitmapInfo: cgImage.bitmapInfo.rawValue) {
                    context.translateBy(x: newSize.width / 2.0, y: newSize.height / 2.0)
                    context.rotate(by: radians)
                    context.draw(cgImage, in: CGRect(x: -origW / 2.0, y: -origH / 2.0, width: origW, height: origH))
                    if let rotatedCg = context.makeImage() {
                        cgImage = rotatedCg
                    }
                }
            }

            let imgW = CGFloat(cgImage.width)
            let imgH = CGFloat(cgImage.height)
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

            guard let croppedCg = cgImage.cropping(to: cropRect) else {
                DispatchQueue.main.async {
                    self?.result?(FlutterError(code: "CROP_FAILED", message: "CGImage cropping failed", details: nil))
                }
                return
            }

            let bitmapRep = NSBitmapImageRep(cgImage: croppedCg)
            let imageType: NSBitmapImageRep.FileType
            let ext: String
            if format == "png" {
                imageType = .png
                ext = "png"
            } else {
                imageType = .jpeg
                ext = "jpg"
            }

            let props: [NSBitmapImageRep.PropertyKey: Any] = [
                .compressionFactor: Double(quality) / 100.0
            ]

            guard let encodedData = bitmapRep.representation(using: imageType, properties: props) else {
                DispatchQueue.main.async {
                    self?.result?(FlutterError(code: "ENCODE_FAILED", message: "Failed to encode image", details: nil))
                }
                return
            }

            let tempDir = FileManager.default.temporaryDirectory.appendingPathComponent("cropper_output")
            try? FileManager.default.createDirectory(at: tempDir, withIntermediateDirectories: true)
            let outFile = tempDir.appendingPathComponent("crop_\(UUID().uuidString).\(ext)")

            do {
                try encodedData.write(to: outFile)
                self?.temporaryFiles.append(outFile)
                DispatchQueue.main.async { self?.result?(outFile.path) }
            } catch {
                DispatchQueue.main.async {
                    self?.result?(FlutterError(code: "WRITE_FAILED", message: error.localizedDescription, details: nil))
                }
            }
        }
    }

    private func capturePhoto(arguments: [String: Any]) {
        // macOS camera capture using AVFoundation
        AVCaptureDevice.requestAccess(for: .video) { [weak self] granted in
            guard let self = self else { return }

            if !granted {
                DispatchQueue.main.async {
                    self.result?(FlutterError(code: "PERMISSION_DENIED", message: "Camera permission denied", details: nil))
                }
                return
            }

            DispatchQueue.main.async {
                self.startCameraCapture(arguments: arguments)
            }
        }
    }

    private func startCameraCapture(arguments: [String: Any]) {
        let captureSession = AVCaptureSession()
        captureSession.sessionPreset = .photo

        guard let videoCaptureDevice = AVCaptureDevice.default(for: .video),
              let videoInput = try? AVCaptureDeviceInput(device: videoCaptureDevice),
              captureSession.canAddInput(videoInput) else {
            result?(FlutterError(code: "CAMERA_UNAVAILABLE", message: "Cannot access camera device", details: nil))
            return
        }

        captureSession.addInput(videoInput)

        let photoOutput = AVCapturePhotoOutput()
        guard captureSession.canAddOutput(photoOutput) else {
            result?(FlutterError(code: "CAMERA_ERROR", message: "Cannot configure photo output", details: nil))
            return
        }

        captureSession.addOutput(photoOutput)
        captureSession.startRunning()

        let photoSettings = AVCapturePhotoSettings()
        photoOutput.capturePhoto(with: photoSettings, delegate: self)
    }

    public func photoOutput(_ output: AVCapturePhotoOutput, didFinishProcessingPhoto photo: AVCapturePhoto, error: Error?) {
        if let error = error {
            result?(FlutterError(code: "CAPTURE_ERROR", message: error.localizedDescription, details: nil))
            return
        }

        guard let photoData = photo.fileDataRepresentation() else {
            result?(FlutterError(code: "DATA_ERROR", message: "Failed to get photo data", details: nil))
            return
        }

        let tempDir = FileManager.default.temporaryDirectory
        let fileName = "captured_\(UUID().uuidString).jpg"
        let fileUrl = tempDir.appendingPathComponent(fileName)

        do {
            try photoData.write(to: fileUrl)
            temporaryFiles.append(fileUrl)

            let fileMap: [String: Any] = [
                "path": fileUrl.path,
                "name": fileName,
                "size": photoData.count,
                "mimeType": "image/jpeg",
                "bytes": withData ? FlutterStandardTypedData(bytes: photoData) : NSNull()
            ]

            result?(fileMap)
        } catch {
            result?(FlutterError(code: "SAVE_ERROR", message: "Failed to save captured photo", details: nil))
        }
    }
}
