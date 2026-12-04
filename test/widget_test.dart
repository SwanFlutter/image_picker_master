import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:image_picker_master/image_picker_master.dart';
import 'package:image_picker_master/image_picker_master_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';

/// Captures the [FilePickerOptions] that Dart hands to the platform layer, so
/// the multi-select and document filters can be asserted without a device.
class _RecordingPlatform
    with MockPlatformInterfaceMixin
    implements ImagePickerMasterPlatform {
  FilePickerOptions? lastOptions;

  @override
  Future<List<PickedFile>?> pickFiles(FilePickerOptions options) async {
    lastOptions = options;
    return null;
  }

  @override
  Future<String?> getPlatformVersion() async => 'test';

  @override
  Future<PickedFile?> capturePhoto({
    required bool allowCompression,
    required int compressionQuality,
    required bool withData,
  }) async => null;

  @override
  Future<void> clearTemporaryFiles() async {}

  @override
  Future<String?> resizeImageForCropper({
    required String path,
    int maxSize = 1024,
  }) async => path;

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
  }) async => null;
}

void main() {
  group('FilePickerOptions.toMap', () {
    test('sends every field the native side reads', () {
      final options = const FilePickerOptions(
        type: FileType.custom,
        allowMultiple: true,
        allowedExtensions: ['zip', 'rar'],
        withData: true,
        allowCompression: true,
        compressionQuality: 70,
      );

      expect(options.toMap(), {
        'type': 'custom',
        'allowMultiple': true,
        'allowedExtensions': ['zip', 'rar'],
        'withData': true,
        'allowCompression': true,
        'compressionQuality': 70,
      });
    });

    test('defaults to single-select all-files', () {
      final options = const FilePickerOptions();

      expect(options.type, FileType.all);
      expect(options.allowMultiple, false);
      expect(options.withData, false);
      expect(options.allowedExtensions, isNull);
      expect(options.compressionQuality, isNull);
    });
  });

  group('PickedFile.fromMap', () {
    test('reads path, name, size, mimeType and bytes', () {
      final file = PickedFile.fromMap({
        'path': '/tmp/a.pdf',
        'name': 'a.pdf',
        'size': 12,
        'mimeType': 'application/pdf',
        'bytes': Uint8List.fromList([1, 2, 3]),
      });

      expect(file.path, '/tmp/a.pdf');
      expect(file.name, 'a.pdf');
      expect(file.size, 12);
      expect(file.mimeType, 'application/pdf');
      expect(file.bytes, isNotNull);
    });

    test('tolerates missing optional fields', () {
      final file = PickedFile.fromMap({
        'path': '/tmp/b.bin',
        'name': 'b.bin',
        'size': 0,
      });

      expect(file.mimeType, isNull);
      expect(file.bytes, isNull);
    });
  });

  group('ImagePickerMaster multi-select and document plumbing', () {
    late _RecordingPlatform platform;
    late ImagePickerMasterPlatform original;

    setUp(() {
      original = ImagePickerMasterPlatform.instance;
      ImagePickerMasterPlatform.instance = platform = _RecordingPlatform();
    });
    tearDown(() => ImagePickerMasterPlatform.instance = original);

    test('pickImages enables multi-select by default', () async {
      await ImagePickerMaster.instance.pickImages();

      expect(platform.lastOptions!.type, FileType.image);
      expect(platform.lastOptions!.allowMultiple, true);
      expect(platform.lastOptions!.allowCompression, true);
    });

    test('pickImages can be switched back to single select', () async {
      await ImagePickerMaster.instance.pickImages(allowMultiple: false);

      expect(platform.lastOptions!.allowMultiple, false);
    });

    test('pickDocuments forwards allowedExtensions and multi-select', () async {
      await ImagePickerMaster.instance.pickDocuments(
        allowMultiple: true,
        allowedExtensions: ['pdf', 'doc', 'docx', 'txt'],
      );

      expect(platform.lastOptions!.type, FileType.document);
      expect(platform.lastOptions!.allowMultiple, true);
      expect(platform.lastOptions!.allowedExtensions, [
        'pdf',
        'doc',
        'docx',
        'txt',
      ]);
    });

    test('pickDocuments keeps withData off unless requested', () async {
      await ImagePickerMaster.instance.pickDocument();

      expect(platform.lastOptions!.allowMultiple, false);
      expect(platform.lastOptions!.withData, false);

      await ImagePickerMaster.instance.pickDocument(withData: true);

      expect(platform.lastOptions!.withData, true);
    });

    test('pickVideos and pickAudios forward multi-select', () async {
      await ImagePickerMaster.instance.pickVideos();
      expect(platform.lastOptions!.type, FileType.video);
      expect(platform.lastOptions!.allowMultiple, true);

      await ImagePickerMaster.instance.pickAudios();
      expect(platform.lastOptions!.type, FileType.audio);
      expect(platform.lastOptions!.allowMultiple, true);
    });
  });
}
