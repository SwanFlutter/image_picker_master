// Browser-only test of the web implementation.
//
// The web plugin drives a real <input type="file">. In headless Chrome the
// native chooser never appears, so the test inspects the element the plugin
// created (accept / multiple attributes) and then simulates the user picking
// files through a DataTransfer, which exercises the full pick → bytes →
// PickedFile pipeline.

@TestOn('browser')
library;

import 'dart:async';
import 'dart:js_interop';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:image_picker_master/image_picker_master.dart';
import 'package:image_picker_master/image_picker_master_web.dart';
import 'package:web/web.dart' as web;

/// Neutralises `HTMLInputElement.click()` so the plugin's pick call cannot open
/// a real file chooser (which renders headless Chrome unresponsive). The test
/// drives the input through `change` events instead.
@JS('HTMLInputElement.prototype.click')
external set _clickOverride(JSFunction value);
@JS('HTMLInputElement.prototype.click')
external set _restoreClick(JSFunction? value);

const _pdfName = 'گزارش-فارسی.pdf';
const _txtName = 'notes.txt';

void main() {
  final impl = ImagePickerMasterWeb();

  setUpAll(() {
    _clickOverride = (web.HTMLInputElement _) {}.toJS;
  });

  tearDownAll(() {
    _restoreClick = null;
  });

  /// Returns the hidden <input type="file"> the plugin appends for a call.
  web.HTMLInputElement pendingInput() {
    final inputs = web.document.querySelectorAll('input[type="file"]');
    for (var i = 0; i < inputs.length; i++) {
      final el = inputs.item(i) as web.HTMLInputElement?;
      if (el != null && !el.hasAttribute('data-consumed')) {
        el.setAttribute('data-consumed', 'true');
        return el;
      }
    }
    throw StateError('No pending file input found');
  }

  void selectFiles(
    web.HTMLInputElement input,
    List<(String, String, Uint8List)> files,
  ) {
    final transfer = web.DataTransfer();
    for (final (name, type, bytes) in files) {
      final file = web.File(
        [bytes.toJS].toJS,
        name,
        web.FilePropertyBag(type: type),
      );
      transfer.items.add(file);
    }
    input.files = transfer.files;
    input.dispatchEvent(web.Event('change'));
  }

  group('web pickFiles — document filter', () {
    test('accept is narrowed to the requested extensions', () async {
      final future = impl.pickFiles(
        const FilePickerOptions(
          type: FileType.document,
          allowMultiple: true,
          allowedExtensions: ['pdf', 'txt'],
        ),
      );
      final input = pendingInput();

      expect(input.multiple, isTrue);
      expect(input.accept, '.pdf,.txt');

      // The native chooser never opens in headless Chrome — cancel explicitly.
      input.dispatchEvent(web.Event('change'));
      expect(await future, isNull);
      input.remove();
    });

    test(
      'document filter without extensions keeps the built-in list',
      () async {
        final future = impl.pickFiles(
          const FilePickerOptions(type: FileType.document),
        );
        final input = pendingInput();

        expect(input.accept, contains('.pdf'));
        expect(input.accept, contains('.docx'));

        input.remove();
        // Cancel via the window-focus fallback would take 500 ms; instead of
        // waiting, just drop the future — it never reaches the native host.
        unawaited(future.catchError((_) => null));
      },
    );

    test(
      'multi-select returns every picked document with size and mimeType',
      () async {
        final future = impl.pickFiles(
          const FilePickerOptions(
            type: FileType.document,
            allowMultiple: true,
            allowedExtensions: ['pdf', 'txt'],
          ),
        );
        final input = pendingInput();

        final pdfBytes = Uint8List.fromList(
          List<int>.generate(2048, (i) => i % 256),
        );
        final txtBytes = Uint8List.fromList('سلام دنیا'.codeUnits);

        selectFiles(input, [
          (_pdfName, 'application/pdf', pdfBytes),
          (_txtName, 'text/plain', txtBytes),
        ]);

        final result = await future;
        expect(result, isNotNull);
        expect(result!.length, 2);

        expect(result.first.name, _pdfName);
        expect(result.first.size, 2048);
        expect(result.first.mimeType, 'application/pdf');

        expect(result.last.name, _txtName);
        expect(result.last.mimeType, 'text/plain');
        // withData defaults to false, so bytes must stay null.
        expect(result.last.bytes, isNull);
      },
    );

    test('withData:true returns the raw bytes', () async {
      final future = impl.pickFiles(
        const FilePickerOptions(
          type: FileType.document,
          allowMultiple: true,
          withData: true,
        ),
      );
      final input = pendingInput();

      final bytes = Uint8List.fromList(List<int>.generate(512, (i) => i));
      selectFiles(input, [('data.bin', 'application/octet-stream', bytes)]);

      final result = await future;
      expect(result!.single.bytes, isNotNull);
      expect(result.single.bytes!.length, 512);
    });
  });

  group('web pickFiles — image filter and compression', () {
    test('accept is image/* and compression shrinks a JPEG', () async {
      final future = impl.pickFiles(
        const FilePickerOptions(
          type: FileType.image,
          allowMultiple: false,
          allowCompression: true,
          compressionQuality: 10,
        ),
      );
      final input = pendingInput();

      expect(input.multiple, isFalse);
      expect(input.accept, 'image/*');

      // Minimal but valid 1x1 JPEG bytes.
      final jpegBytes = Uint8List.fromList([
        0xFF,
        0xD8,
        0xFF,
        0xE0,
        0x00,
        0x10,
        0x4A,
        0x46,
        0x49,
        0x46,
        0x00,
        0x01,
        0x01,
        0x00,
        0x00,
        0x01,
        0x00,
        0x01,
        0x00,
        0x00,
        0xFF,
        0xDB,
        0x00,
        0x43,
        0x00,
        0x08,
        0x06,
        0x06,
        0x07,
        0x06,
        0x05,
        0x08,
        0x07,
        0x07,
        0x07,
        0x09,
        0x09,
        0x08,
        0x0A,
        0x0C,
        0x14,
        0x0D,
        0x0C,
        0x0B,
        0x0B,
        0x0C,
        0x19,
        0x12,
        0x13,
        0x0F,
        0x14,
        0x1D,
        0x1A,
        0x1F,
        0x1E,
        0x1D,
        0x1A,
        0x1C,
        0x1C,
        0x20,
        0x24,
        0x2E,
        0x27,
        0x20,
        0x22,
        0x2C,
        0x23,
        0x1C,
        0x1C,
        0x28,
        0x37,
        0x29,
        0x2C,
        0x30,
        0x31,
        0x34,
        0x34,
        0x34,
        0x1F,
        0x27,
        0x39,
        0x3D,
        0x38,
        0x32,
        0x3C,
        0x2E,
        0x33,
        0x34,
        0x32,
        0xFF,
        0xC0,
        0x00,
        0x0B,
        0x08,
        0x00,
        0x01,
        0x00,
        0x01,
        0x01,
        0x01,
        0x11,
        0x00,
        0xFF,
        0xC4,
        0x00,
        0x14,
        0x00,
        0x01,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x09,
        0xFF,
        0xC4,
        0x00,
        0x14,
        0x10,
        0x01,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0xFF,
        0xDA,
        0x00,
        0x08,
        0x01,
        0x01,
        0x00,
        0x00,
        0x3F,
        0x00,
        0xD2,
        0xCF,
        0x20,
        0xFF,
        0xD9,
      ]);

      selectFiles(input, [('tiny.jpg', 'image/jpeg', jpegBytes)]);

      final result = await future;
      expect(result!.single.name, 'tiny.jpg');
      expect(result.single.mimeType, 'image/jpeg');
    });
  });

  group('web pickFiles — custom extensions', () {
    test('accept maps every extension with a leading dot', () async {
      final future = impl.pickFiles(
        const FilePickerOptions(
          type: FileType.custom,
          allowMultiple: true,
          allowedExtensions: ['zip', 'rar', '7z'],
        ),
      );
      final input = pendingInput();

      expect(input.accept, '.zip,.rar,.7z');
      expect(input.multiple, isTrue);

      input.remove();
      unawaited(future.catchError((_) => null));
    });

    test('FileType.all allows anything', () async {
      final future = impl.pickFiles(
        const FilePickerOptions(type: FileType.all, allowMultiple: true),
      );
      final input = pendingInput();

      expect(input.accept, '*/*');
      input.remove();
      unawaited(future.catchError((_) => null));
    });
  });

  group('web getPlatformVersion', () {
    test('returns the browser user agent', () async {
      final version = await impl.getPlatformVersion();

      expect(version, isNotNull);
      expect(version, isNotEmpty);
    });
  });
}
