// Built ONLY into FirmwareUpdateX4cTest, with the exact OTA/target defines of
// [env:x4c_zh_tw_custom] (see CMakeLists.txt; scripts/test_release_x4c_target.py keeps both in sync
// and checks the X3 env's URLs).
// Exercises the X4C configuration through the same production code the firmware links.
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "EspImageBuilder.h"
#include "lib/FirmwareUpdate/BoardTag.h"
#include "lib/FirmwareUpdate/EspImageValidator.h"
#include "lib/FirmwareUpdate/FirmwareUploadSession.h"
#include "lib/FirmwareUpdate/OtaManifest.h"
#include "src/network/OtaChannel.h"

#if !(defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C)
#error "X4cTargetTest must be compiled with the X4C target defines"
#endif

using ota_manifest::Manifest;
using ota_manifest::Result;

namespace {
constexpr uint16_t S3 = 0x0009;
constexpr size_t STOCK_SLOT = 0x7E0000;
constexpr char PREFIX[] = "https://github.com/SemonCat/OrbitInk/releases/download/";

Manifest manifest(const char* channel, const char* target, uint32_t build) {
  Manifest m;
  std::strcpy(m.channel, channel);
  std::strcpy(m.target, target);
  std::strcpy(m.version, "1.3.3");
  m.build = build;
  m.size = 5 * 1024 * 1024;
  std::strcpy(m.url, "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-x4c-b1100/firmware.bin");
  return m;
}

ota_manifest::Policy policy(uint8_t selection, uint32_t runningBuild) {
  return {ota_channel::selectedChannel(selection),
          ota_channel::TARGET,
          runningBuild,
          esp_image::StreamingValidator::MIN_IMAGE_SIZE,
          STOCK_SLOT,
          ota_channel::RELEASE_PREFIX,
          ota_channel::CHANNEL,
          ota_channel::STABLE,
          ota_channel::NIGHTLY};
}

class FakeSink final : public firmware_upload::Sink {
 public:
  bool openPart() override { return ++opens, true; }
  bool write(const uint8_t*, size_t) override { return true; }
  bool closePart() override { return true; }
  void removePart() override {}
  bool promote() override { return true; }
  void removeStaged() override {}
  int opens = 0;
};
}  // namespace

TEST(X4cTarget, OtaIdentityIsIsolatedFromX3) {
  EXPECT_STREQ(ota_channel::TARGET, "x4c-zh-TW");
  EXPECT_STREQ(ota_channel::STABLE, "orbitink-x4c");
  EXPECT_STREQ(ota_channel::NIGHTLY, "orbitink-x4c-nightly");
  EXPECT_STREQ(ota_channel::CHANNEL, "orbitink-x4c");
  EXPECT_STREQ(ota_channel::IDENTITY, "CrossFade-OTA/orbitink-x4c/x4c-zh-TW/build=1");
  EXPECT_TRUE(ota_channel::CONFIGURED);
  // Shared Latest / nightly releases with the X3, board-specific file (CrossPoint 2.1 scheme).
  EXPECT_STREQ(ota_channel::manifestUrl(0),
               "https://github.com/SemonCat/OrbitInk/releases/latest/download/manifest-x4c.json");
  EXPECT_STREQ(ota_channel::manifestUrl(1),
               "https://github.com/SemonCat/OrbitInk/releases/download/nightly/manifest-x4c.json");
  EXPECT_STREQ(ota_channel::RELEASE_PREFIX, PREFIX);
  // Neither selection requests the X3 file or an X3 endpoint; there is no fallback between them.
  for (uint8_t sel : {0, 1}) {
    const std::string url = ota_channel::manifestUrl(sel);
    EXPECT_EQ(url.find("BookOrbit-X3"), std::string::npos);
    EXPECT_EQ(url.find("/manifest.json"), std::string::npos);
  }
  EXPECT_STREQ(ota_channel::displayVersion("orbitink-x4c-nightly", "1.3.3"), "nightly");
  EXPECT_STREQ(ota_channel::displayVersion("orbitink-x3-nightly", "1.3.3"), "1.3.3");
}

TEST(X4cTarget, X3ManifestsAreRejectedOnEveryChannel) {
  for (uint8_t sel : {0, 1}) {
    // A validly signed X3 manifest, even relabelled onto an X4C channel name, fails the target.
    EXPECT_EQ(ota_manifest::checkPolicy(manifest(ota_channel::selectedChannel(sel), "x3-zh-TW", 9000), policy(sel, 1)),
              Result::WRONG_TARGET);
    EXPECT_EQ(ota_manifest::checkPolicy(manifest("bookorbit-x3", "x3-zh-TW", 9000), policy(sel, 1)),
              Result::WRONG_CHANNEL);
    EXPECT_EQ(ota_manifest::checkPolicy(manifest("orbitink-x3-nightly", "x4c-zh-TW", 9000), policy(sel, 1)),
              Result::WRONG_CHANNEL);
  }
}

TEST(X4cTarget, SharedReleaseFilesAreNotInterchangeable) {
  // manifest.json (X3) and manifest-x4c.json sit in the same release. A misrouted file of the other
  // board fails the policy even when its signature is valid.
  constexpr char X3_PREFIX[] = "https://github.com/SemonCat/BookOrbit-X3/releases/download/";
  const ota_manifest::Policy x3 = {"bookorbit-x3", "x3-zh-TW", 1, esp_image::StreamingValidator::MIN_IMAGE_SIZE,
                                   0x640000, X3_PREFIX, "bookorbit-x3", "bookorbit-x3", "orbitink-x3-nightly"};
  auto x3Manifest = manifest("bookorbit-x3", "x3-zh-TW", 9000);
  std::strcpy(x3Manifest.url, "https://github.com/SemonCat/BookOrbit-X3/releases/download/orbitink-b9000/firmware.bin");
  EXPECT_EQ(ota_manifest::checkPolicy(x3Manifest, x3), Result::OK);  // the X3 policy itself is satisfiable
  // Each board's genuine file read by the other board (channel, target and URL prefix all differ).
  EXPECT_NE(ota_manifest::checkPolicy(x3Manifest, policy(0, 1)), Result::OK);
  EXPECT_NE(ota_manifest::checkPolicy(manifest("orbitink-x4c", "x4c-zh-TW", 9000), x3), Result::OK);
  // Only the signed target differs: an X4C manifest relabelled onto the X3 channel and URL prefix.
  auto relabelled = manifest("bookorbit-x3", "x4c-zh-TW", 9000);
  std::strcpy(relabelled.url, x3Manifest.url);
  EXPECT_EQ(ota_manifest::checkPolicy(relabelled, x3), Result::WRONG_TARGET);
}

TEST(X4cTarget, ChannelOrderingAndSwitchingUseX4cChannelsOnly) {
  // Same channel: strictly newer only.
  EXPECT_EQ(ota_manifest::checkPolicy(manifest("orbitink-x4c", "x4c-zh-TW", 2), policy(0, 1)), Result::OK);
  EXPECT_EQ(ota_manifest::checkPolicy(manifest("orbitink-x4c", "x4c-zh-TW", 1), policy(0, 1)), Result::NOT_NEWER);
  // Explicit switch stable -> nightly (running channel is the compiled stable one) may go older.
  EXPECT_EQ(ota_manifest::checkPolicy(manifest("orbitink-x4c-nightly", "x4c-zh-TW", 1), policy(1, 5)), Result::OK);
  // An X3 channel is never a "known" switch partner on the X4C.
  auto p = policy(0, 5);
  p.runningChannel = "orbitink-x3-nightly";
  EXPECT_EQ(ota_manifest::checkPolicy(manifest("orbitink-x4c", "x4c-zh-TW", 1), p), Result::NOT_NEWER);
  // Size bound is the runtime slot; URL must stay under the X4C release prefix.
  auto big = manifest("orbitink-x4c", "x4c-zh-TW", 2);
  big.size = STOCK_SLOT + 1;
  EXPECT_EQ(ota_manifest::checkPolicy(big, policy(0, 1)), Result::BAD_SIZE);
  auto x3url = manifest("orbitink-x4c", "x4c-zh-TW", 2);
  std::strcpy(x3url.url, "https://github.com/SemonCat/BookOrbit-X3/releases/download/x3-b2/firmware.bin");
  EXPECT_EQ(ota_manifest::checkPolicy(x3url, policy(0, 1)), Result::BAD_URL);
}

TEST(X4cTarget, OwnImageCarriesTheBoardTag) {
  EXPECT_STREQ(board_tag::TAG, "CROSSPOINT-BOARD-V1:x4c;");
  EXPECT_EQ(std::string(board_tag::runningBoard(), board_tag::nameLength(board_tag::runningBoard())), "x4c");
  EXPECT_EQ(board_tag::runningBoard(), board_tag::TAG + board_tag::MAGIC_LEN);  // live reference into TAG
}

TEST(X4cTarget, DefaultValidatorRequiresX4cBoard) {
  // The SD flasher, staged recheck and web/OTA upload session all construct the validator with
  // the build default; on X4C that default requires the x4c tag.
  esp_image::StreamingValidator untagged(STOCK_SLOT, S3);
  const auto img = buildEspImage({90000}, true, S3);
  untagged.feed(img.data(), img.size());
  EXPECT_EQ(untagged.finish(), esp_image::Status::BAD_BOARD);

  esp_image::StreamingValidator tagged(STOCK_SLOT, S3);
  const auto own = buildEspImage({90000}, true, S3, board_tag::TAG);
  tagged.feed(own.data(), own.size());
  EXPECT_EQ(tagged.finish(), esp_image::Status::OK);
}

TEST(X4cTarget, WebAndOtaUploadRefuseOtherBoardsBeforeStaging) {
  FakeSink sink;
  firmware_upload::Session s(sink, STOCK_SLOT, S3);
  const auto x4pro = buildEspImage({90000}, true, S3, "CROSSPOINT-BOARD-V1:x4pro;");
  ASSERT_TRUE(s.begin(0));
  bool ok = true;
  for (size_t off = 0; off < x4pro.size() && ok; off += 1460) {
    ok = s.write(x4pro.data() + off, std::min<size_t>(1460, x4pro.size() - off));
  }
  if (ok) ok = s.end();
  EXPECT_FALSE(ok);
  EXPECT_EQ(s.imageStatus(), esp_image::Status::BAD_BOARD);
  EXPECT_NE(s.state(), firmware_upload::State::STAGED);
}
