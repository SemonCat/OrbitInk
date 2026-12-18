// Runs REAL linked images through the production validator (EspImageValidator + BoardTag), compiled
// into FirmwareUpdateX4cTest with the X4C build's defaults (required board = this image's own tag,
// expected chip = ESP32-S3). Paths come from the environment; scripts/check_x4c_images.py sets them
// (built X4C image, upstream CrossPoint 2.0.0 x4c image, X3 image, re-sealed wrong/missing-board
// variants). Each case is skipped when its image is not supplied, so the default suite stays
// hermetic.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "lib/FirmwareUpdate/BoardTag.h"
#include "lib/FirmwareUpdate/EspImageValidator.h"

using esp_image::Status;
using esp_image::StreamingValidator;

namespace {
constexpr size_t STOCK_SLOT = 0x7E0000;
constexpr size_t GENERIC_SLOT = 0x640000;

bool load(const char* var, std::vector<uint8_t>& out) {
  const char* path = std::getenv(var);
  if (!path || !*path) return false;
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !out.empty();
}

// Exactly how FirmwareFlasher / FirmwareStaging / the upload session drive it: feed until the first
// refusal, then finish(). Uses the build-default board requirement and the strict S3 chip.
Status run(const std::vector<uint8_t>& img, size_t chunk, size_t slot = STOCK_SLOT) {
  StreamingValidator v(slot, esp_image::expectedChip(StreamingValidator::ANY_CHIP, esp_image::CHIP_ID_ESP32S3, true));
  for (size_t off = 0; off < img.size(); off += chunk) {
    if (!v.feed(img.data() + off, std::min(chunk, img.size() - off))) break;
  }
  return v.finish();
}

const size_t CHUNKS[] = {1, 7, 13, 512, 1460, 4096, 65536, 1u << 30};

size_t tagOffset(const std::vector<uint8_t>& img) {
  static const std::string tag = "CROSSPOINT-BOARD-V1:x4c;";
  const auto it = std::search(img.begin(), img.end(), tag.begin(), tag.end());
  return it == img.end() ? 0 : static_cast<size_t>(it - img.begin());
}

void expectAtEveryChunking(const char* var, Status expected) {
  std::vector<uint8_t> img;
  if (!load(var, img)) GTEST_SKIP() << var << " not set";
  for (const size_t chunk : CHUNKS) EXPECT_EQ(run(img, chunk), expected) << var << " chunk=" << chunk;
}
}  // namespace

TEST(RealImage, BuiltX4cImageAcceptsItselfAtEveryChunking) {
  expectAtEveryChunking("ORBITINK_REAL_X4C_BIN", Status::OK);
  std::vector<uint8_t> img;
  if (!load("ORBITINK_REAL_X4C_BIN", img)) return;
  // Split exactly inside the tag literal at every offset.
  const size_t at = tagOffset(img);
  ASSERT_GT(at, 0u);
  for (size_t cut = at; cut <= at + 24; ++cut) {
    StreamingValidator v(STOCK_SLOT, esp_image::CHIP_ID_ESP32S3);
    ASSERT_TRUE(v.feed(img.data(), cut));
    v.feed(img.data() + cut, img.size() - cut);
    EXPECT_EQ(v.finish(), Status::OK) << "cut=" << cut;
  }
  // Also fits the generic CrossPoint layout's slot.
  EXPECT_EQ(run(img, 4096, GENERIC_SLOT), Status::OK);
}

TEST(RealImage, UpstreamCrossPointX4cImageIsAccepted) {
  // The way back to stock CrossPoint on the same board stays open.
  expectAtEveryChunking("ORBITINK_REAL_UPSTREAM_X4C_BIN", Status::OK);
}

TEST(RealImage, X3ImageIsRefusedAsWrongChip) { expectAtEveryChunking("ORBITINK_REAL_X3_BIN", Status::BAD_CHIP); }

TEST(RealImage, SameChipWrongBoardIsRefused) {
  expectAtEveryChunking("ORBITINK_REAL_WRONG_BOARD_BIN", Status::BAD_BOARD);
}

TEST(RealImage, SameChipUntaggedImageIsRefused) {
  expectAtEveryChunking("ORBITINK_REAL_UNTAGGED_BIN", Status::BAD_BOARD);
}

TEST(RealImage, ResealedVariantsAreOtherwiseValidImages) {
  // Proves the two refusals above come from the board tag alone: with no board requirement the same
  // re-sealed bytes pass every integrity check (magic, chip, segments, checksum, SHA trailer).
  for (const char* var : {"ORBITINK_REAL_WRONG_BOARD_BIN", "ORBITINK_REAL_UNTAGGED_BIN"}) {
    std::vector<uint8_t> img;
    if (!load(var, img)) GTEST_SKIP() << var << " not set";
    StreamingValidator v(STOCK_SLOT, esp_image::CHIP_ID_ESP32S3, nullptr);
    v.feed(img.data(), img.size());
    EXPECT_EQ(v.finish(), Status::OK) << var;
  }
}

TEST(RealImage, TruncatedOrCorruptedBuiltImageIsRefused) {
  std::vector<uint8_t> img;
  if (!load("ORBITINK_REAL_X4C_BIN", img)) GTEST_SKIP() << "ORBITINK_REAL_X4C_BIN not set";
  auto truncated = img;
  truncated.resize(img.size() - 1000);
  EXPECT_NE(run(truncated, 4096), Status::OK);
  auto flipped = img;
  flipped[img.size() / 2] ^= 0x01;
  EXPECT_NE(run(flipped, 4096), Status::OK);
  EXPECT_EQ(run(img, 4096, img.size() - 1), Status::TOO_LARGE);
}
