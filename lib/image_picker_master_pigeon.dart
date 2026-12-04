import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import 'image_picker_master_platform_interface.dart';
import 'src/messages.g.dart';
import 'src/tools/file_picker_options.dart';
import 'src/tools/picked_file.dart';

/// An implementation of [ImagePickerMasterPlatform] that uses Pigeon, for
/// non-web platforms.
class PigeonImagePickerMaster extends ImagePickerMasterPlatform {
  /// Creates a new plugin implementation instance.
  PigeonImagePickerMaster({
    @visibleForTesting ImagePickerMasterPluginApi? api,
    @visibleForTesting MethodChannel? methodChannel,
  }) : _hostApi = api ?? ImagePickerMasterPluginApi(),
       _methodChannel =
           methodChannel ?? const MethodChannel('image_picker_master');

  final ImagePickerMasterPluginApi _hostApi;
  final MethodChannel _methodChannel;

  @override
  Future<String?> getPlatformVersion() async {
    return _hostApi.getPlatformVersion();
  }

  @override
  Future<List<PickedFile>?> pickFiles(FilePickerOptions options) async {
    try {
      final result = await _methodChannel.invokeMethod<List<dynamic>>(
        'pickFiles',
        options.toMap(),
      );

      if (result == null) return null;

      return result
          .map(
            (file) =>
                PickedFile.fromMap(Map<String, dynamic>.from(file as Map)),
          )
          .toList();
    } on PlatformException {
      return null;
    }
  }

  @override
  Future<PickedFile?> capturePhoto({
    required bool allowCompression,
    required int compressionQuality,
    required bool withData,
  }) async {
    try {
      final result = await _methodChannel.invokeMethod<Map<dynamic, dynamic>>(
        'capturePhoto',
        {
          'allowCompression': allowCompression,
          'compressionQuality': compressionQuality,
          'withData': withData,
        },
      );

      if (result == null) return null;

      return PickedFile.fromMap(Map<String, dynamic>.from(result));
    } on PlatformException {
      return null;
    }
  }

  @override
  Future<void> clearTemporaryFiles() async {
    try {
      await _methodChannel.invokeMethod('clearTemporaryFiles');
    } on PlatformException {
      // Handle error silently
    }
  }

  @override
  Future<String?> resizeImageForCropper({
    required String path,
    int maxSize = 1024,
  }) async {
    try {
      final result = await _methodChannel.invokeMethod<String>(
        'resizeImageForCropper',
        {'path': path, 'maxSize': maxSize},
      );
      return result;
    } on PlatformException {
      return path;
    }
  }

  @override
  Future<String?> cropImageNative({
    required String path,
    required double cropX,
    required double cropY,
    required double cropW,
    required double cropH,
    required double containerW,
    required double containerH,
    int rotation = 0,
    int quality = 85,
    String format = 'jpeg',
    int maxSize = 1200,
  }) async {
    try {
      return await _methodChannel.invokeMethod<String>('cropImageNative', {
        'path': path,
        'cropX': cropX,
        'cropY': cropY,
        'cropW': cropW,
        'cropH': cropH,
        'containerW': containerW,
        'containerH': containerH,
        'rotation': rotation,
        'quality': quality,
        'format': format,
        'maxSize': maxSize,
      });
    } on PlatformException {
      return null;
    }
  }
}
