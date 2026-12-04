#include <gtest/gtest.h>
#include <windows.h>

#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "messages.g.h"
#include "image_picker_master_plugin.h"

// This demonstrates a simple unit test of the C++ portion of this plugin's
// implementation.
//
// Once you have built the plugin's example app, you can run these tests
// from the command line. For instance, for an x64 debug build, run:
// $ build\windows\x64\plugins\image_picker_master\Debug\image_picker_master_test.exe

namespace image_picker_master {
namespace test {

namespace {

std::string Narrow(const std::wstring& value) {
  return std::string(value.begin(), value.end());
}

}  // namespace

TEST(ImagePickerMasterPlugin, GetPlatformVersion) {
  ImagePickerMasterPlugin plugin;

  const std::string result_string = plugin.GetPlatformVersion();

  EXPECT_TRUE(result_string.rfind("Windows ", 0) == 0);
}

TEST(ImagePickerMasterPlugin, DefaultFilterAllowsEverything) {
  ImagePickerMasterPlugin plugin;
  auto filters = plugin.CreateFileFilters("all", {});

  ASSERT_EQ(filters.size(), 1u);
  EXPECT_EQ(Narrow(filters[0].pszSpec), std::string("*.*"));

  ImagePickerMasterPlugin::FreeFileFilters(filters);
}

TEST(ImagePickerMasterPlugin, UnknownTypeFallsBackToAllFiles) {
  ImagePickerMasterPlugin plugin;
  auto filters = plugin.CreateFileFilters("something-else", {});

  ASSERT_EQ(filters.size(), 1u);
  EXPECT_EQ(Narrow(filters[0].pszSpec), std::string("*.*"));

  ImagePickerMasterPlugin::FreeFileFilters(filters);
}

TEST(ImagePickerMasterPlugin, ImageFilterUsesCommonImageExtensions) {
  ImagePickerMasterPlugin plugin;
  auto filters = plugin.CreateFileFilters("image", {});

  ASSERT_EQ(filters.size(), 1u);
  const std::string spec = Narrow(filters[0].pszSpec);
  EXPECT_NE(spec.find(".jpg"), std::string::npos);
  EXPECT_NE(spec.find(".png"), std::string::npos);
  EXPECT_NE(spec.find(".webp"), std::string::npos);

  ImagePickerMasterPlugin::FreeFileFilters(filters);
}

TEST(ImagePickerMasterPlugin, VideoAndAudioFiltersCoverExpectedExtensions) {
  ImagePickerMasterPlugin plugin;

  auto video = plugin.CreateFileFilters("video", {});
  ASSERT_EQ(video.size(), 1u);
  EXPECT_NE(Narrow(video[0].pszSpec).find(".mp4"), std::string::npos);
  ImagePickerMasterPlugin::FreeFileFilters(video);

  auto audio = plugin.CreateFileFilters("audio", {});
  ASSERT_EQ(audio.size(), 1u);
  EXPECT_NE(Narrow(audio[0].pszSpec).find(".mp3"), std::string::npos);
  EXPECT_NE(Narrow(audio[0].pszSpec).find(".wav"), std::string::npos);
  ImagePickerMasterPlugin::FreeFileFilters(audio);
}

TEST(ImagePickerMasterPlugin, DocumentFilterDefaultsToBuiltInList) {
  ImagePickerMasterPlugin plugin;
  auto filters = plugin.CreateFileFilters("document", {});

  ASSERT_EQ(filters.size(), 1u);
  const std::string spec = Narrow(filters[0].pszSpec);
  EXPECT_NE(spec.find(".pdf"), std::string::npos);
  EXPECT_NE(spec.find(".docx"), std::string::npos);
  EXPECT_NE(spec.find(".txt"), std::string::npos);
  // Archives and spreadsheets must stay selectable as documents.
  EXPECT_NE(spec.find(".zip"), std::string::npos);

  ImagePickerMasterPlugin::FreeFileFilters(filters);
}

TEST(ImagePickerMasterPlugin, DocumentFilterNarrowsToAllowedExtensions) {
  ImagePickerMasterPlugin plugin;
  auto filters = plugin.CreateFileFilters("document", {"pdf", "docx"});

  ASSERT_EQ(filters.size(), 1u);
  const std::string spec = Narrow(filters[0].pszSpec);
  EXPECT_EQ(spec, std::string("*.pdf;*.docx"));

  ImagePickerMasterPlugin::FreeFileFilters(filters);
}

TEST(ImagePickerMasterPlugin, CustomFilterUsesExtensionsWithLeadingStar) {
  ImagePickerMasterPlugin plugin;
  auto filters = plugin.CreateFileFilters("custom", {"zip", "rar", "7z"});

  ASSERT_EQ(filters.size(), 1u);
  EXPECT_EQ(Narrow(filters[0].pszSpec), std::string("*.zip;*.rar;*.7z"));

  ImagePickerMasterPlugin::FreeFileFilters(filters);
}

TEST(ImagePickerMasterPlugin, CustomFilterWithoutExtensionsFallsBackToAll) {
  ImagePickerMasterPlugin plugin;
  auto filters = plugin.CreateFileFilters("custom", {});

  ASSERT_EQ(filters.size(), 1u);
  EXPECT_EQ(Narrow(filters[0].pszSpec), std::string("*.*"));

  ImagePickerMasterPlugin::FreeFileFilters(filters);
}

}  // namespace test
}  // namespace image_picker_master