import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:image_picker_master/image_picker_master_pigeon.dart';
import 'package:image_picker_master/src/messages.g.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('getPlatformVersion via Pigeon API', () async {
    final api = FakeImagePickerMasterPluginApi(platformVersion: '42');
    final plugin = PigeonImagePickerMaster(api: api);

    expect(await plugin.getPlatformVersion(), '42');
  });

  test('method channel calls', () async {
    const MethodChannel channel = MethodChannel('image_picker_master');
    final plugin = PigeonImagePickerMaster(
      api: FakeImagePickerMasterPluginApi(platformVersion: '42'),
    );

    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger
        .setMockMethodCallHandler(channel, (MethodCall methodCall) async {
          if (methodCall.method == 'clearTemporaryFiles') {
            return null;
          }
          return null;
        });

    await plugin.clearTemporaryFiles();

    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger
        .setMockMethodCallHandler(channel, null);
  });
}

/// Fake implementation of the Pigeon API that provides a pre-set response.
class FakeImagePickerMasterPluginApi implements ImagePickerMasterPluginApi {
  FakeImagePickerMasterPluginApi({required this.platformVersion});

  final String platformVersion;

  @override
  Future<String> getPlatformVersion() async {
    return platformVersion;
  }

  @override
  // ignore: non_constant_identifier_names
  BinaryMessenger? get pigeonVar_binaryMessenger => null;

  @override
  // ignore: non_constant_identifier_names
  String get pigeonVar_messageChannelSuffix => '';
}
