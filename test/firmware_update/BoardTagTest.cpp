#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "EspImageBuilder.h"
#include "lib/FirmwareUpdate/BoardTag.h"
#include "lib/FirmwareUpdate/EspImageValidator.h"

using esp_image::Status;
using esp_image::StreamingValidator;

namespace {
constexpr size_t PARTITION = 0x7E0000;  // X4C stock app slot
constexpr uint16_t S3 = 0x0009;
constexpr uint16_t C3 = 0x0005;
const std::string X4C_TAG = "CROSSPOINT-BOARD-V1:x4c;";

board_tag::Scanner scan(const std::string& bytes, size_t chunk, const char* expected = "x4c") {
  board_tag::Scanner s(expected);
  for (size_t off = 0; off < bytes.size(); off += chunk) {
    const size_t n = std::min(chunk, bytes.size() - off);
    s.feed(reinterpret_cast<const uint8_t*>(bytes.data()) + off, n);
  }
  return s;
}

Status validate(const std::vector<uint8_t>& img, size_t chunk, const char* board, uint16_t chip = S3) {
  StreamingValidator v(PARTITION, chip, board);
  for (size_t off = 0; off < img.size(); off += chunk) {
    const size_t n = std::min(chunk, img.size() - off);
    if (!v.feed(img.data() + off, n)) break;
  }
  return v.finish();
}
}  // namespace

TEST(BoardTag, MatchesOwnTagAtEveryChunkBoundary) {
  const std::string bytes = std::string("\x01\x02garbage") + X4C_TAG + "tail";
  for (size_t chunk = 1; chunk <= bytes.size(); ++chunk) {
    const auto s = scan(bytes, chunk);
    EXPECT_TRUE(s.compatible()) << chunk;
    EXPECT_FALSE(s.mismatch()) << chunk;
  }
}

TEST(BoardTag, OtherBoardIsMismatchMissingIsNotCompatible) {
  EXPECT_TRUE(scan("xx CROSSPOINT-BOARD-V1:x4pro; yy", 3).mismatch());
  EXPECT_FALSE(scan("xx CROSSPOINT-BOARD-V1:x4pro; yy", 3).compatible());
  // The combined C3 X3/X4 class is "x4"; a prefix of "x4c" must not count as a match.
  EXPECT_TRUE(scan("CROSSPOINT-BOARD-V1:x4;", 5).mismatch());
  EXPECT_TRUE(scan("CROSSPOINT-BOARD-V1:x4cc;", 5).mismatch());
  const auto none = scan("no tag here at all", 4);
  EXPECT_FALSE(none.matched());
  EXPECT_FALSE(none.mismatch());
  EXPECT_FALSE(none.compatible());
}

TEST(BoardTag, ConflictingTagsAreNeverCompatible) {
  const auto s = scan(X4C_TAG + "...CROSSPOINT-BOARD-V1:sticky;", 7);
  EXPECT_TRUE(s.matched());
  EXPECT_TRUE(s.mismatch());
  EXPECT_FALSE(s.compatible());
}

TEST(BoardTag, BareMagicOverlongAndNonPrintableAreNotTags) {
  // The validator's own MAGIC literal is followed by NUL in .rodata: not a tag either way.
  EXPECT_FALSE(scan(std::string("CROSSPOINT-BOARD-V1:\0x4c;", 25), 1).matched());
  EXPECT_FALSE(scan(std::string("CROSSPOINT-BOARD-V1:\0x4c;", 25), 1).mismatch());
  EXPECT_FALSE(scan("CROSSPOINT-BOARD-V1:" + std::string(40, 'a') + ";", 6).mismatch());
  EXPECT_FALSE(scan("CROSSPOINT-BOARD-V1:x4 c;", 6).mismatch());
  EXPECT_FALSE(scan("CROSSPOINT-BOARD-V1:;", 2).matched());
  // A near-miss restart: "CCROSSPOINT..." still finds the tag.
  EXPECT_TRUE(scan("CC" + X4C_TAG, 1).compatible());
}

TEST(EspImageBoard, RequiredBoardAcceptsOnlyTaggedImages) {
  const auto tagged = buildEspImage({90000, 4000}, true, S3, X4C_TAG);
  for (size_t chunk : {1u, 13u, 4096u, 1u << 20}) {
    EXPECT_EQ(validate(tagged, chunk, "x4c"), Status::OK) << chunk;
  }
  // Untagged S3 image (e.g. vendor or pre-tag firmware): refused on the X4C, decided at finish().
  EXPECT_EQ(validate(buildEspImage({90000}, true, S3), 4096, "x4c"), Status::BAD_BOARD);
  // X4 Pro / Sticky images share chip_id 0x0009 -- only the tag tells them apart.
  EXPECT_EQ(validate(buildEspImage({90000}, true, S3, "CROSSPOINT-BOARD-V1:x4pro;"), 4096, "x4c"), Status::BAD_BOARD);
  EXPECT_EQ(validate(buildEspImage({90000}, true, S3, "CROSSPOINT-BOARD-V1:sticky;"), 4096, "x4c"),
            Status::BAD_BOARD);
}

TEST(EspImageBoard, ConflictingTagFailsEarlyFromFeed) {
  const auto img = buildEspImage({90000}, true, S3, "CROSSPOINT-BOARD-V1:x4pro;");
  StreamingValidator v(PARTITION, S3, "x4c");
  EXPECT_FALSE(v.feed(img.data(), 4096));
  EXPECT_EQ(v.failure(), Status::BAD_BOARD);
}

TEST(EspImageBoard, ChipCheckStillPrecedesBoardCheck) {
  // An X3 (ESP32-C3) image never reaches the board check on the S3.
  EXPECT_EQ(validate(buildEspImage({90000}, true, C3, X4C_TAG), 4096, "x4c"), Status::BAD_CHIP);
  // Integrity failures keep their own status even when the tag is present.
  auto corrupt = buildEspImage({90000}, true, S3, X4C_TAG);
  corrupt[24 + 8 + 50000] ^= 0xFF;
  EXPECT_EQ(validate(corrupt, 4096, "x4c"), Status::BAD_CHECKSUM);
}

TEST(EspImageBoard, NoRequirementKeepsHistoricChipOnlyCheck) {
  // nullptr = the X3 build's behaviour: tags are ignored entirely.
  EXPECT_EQ(validate(buildEspImage({90000}, true, C3), 4096, nullptr, C3), Status::OK);
  EXPECT_EQ(validate(buildEspImage({90000}, true, C3, "CROSSPOINT-BOARD-V1:x4pro;"), 4096, nullptr, C3), Status::OK);
}

TEST(EspImageChip, StrictBuildsNeverFallBackToAnyChip) {
  using esp_image::expectedChip;
  // Custom X3 (C3) and X4C (S3) builds: a failed header read (0xFFFF) keeps the compile-time chip.
  EXPECT_EQ(expectedChip(StreamingValidator::ANY_CHIP, esp_image::CHIP_ID_ESP32C3, true), C3);
  EXPECT_EQ(expectedChip(StreamingValidator::ANY_CHIP, esp_image::CHIP_ID_ESP32S3, true), S3);
  EXPECT_EQ(expectedChip(0x1234, esp_image::CHIP_ID_ESP32S3, true), S3);
  // ...and that chip then refuses the other architecture's image.
  EXPECT_EQ(validate(buildEspImage({90000}, true, C3, X4C_TAG), 4096, "x4c",
                     expectedChip(StreamingValidator::ANY_CHIP, esp_image::CHIP_ID_ESP32S3, true)),
            Status::BAD_CHIP);
  // X3: an S3 image is refused (its label keeps X3's historic precedence, so only "not OK" is pinned).
  StreamingValidator x3(PARTITION, expectedChip(StreamingValidator::ANY_CHIP, esp_image::CHIP_ID_ESP32C3, true),
                        nullptr);
  const auto s3img = buildEspImage({90000}, true, S3);
  EXPECT_FALSE(x3.feed(s3img.data(), s3img.size()));
  EXPECT_EQ(x3.failure(), Status::BAD_CHIP);
  EXPECT_NE(x3.finish(), Status::OK);
  // Non-strict (stock) builds keep the historic read-or-skip behaviour.
  EXPECT_EQ(expectedChip(StreamingValidator::ANY_CHIP, esp_image::CHIP_ID_ESP32C3, false), StreamingValidator::ANY_CHIP);
}

TEST(BoardTag, SemicolonTerminatedExpectedNameMatchesTheBareName) {
  // runningBoard() points into the tag literal ("x4c;"); it must behave exactly like "x4c".
  EXPECT_EQ(board_tag::nameLength("x4c;"), 3u);
  EXPECT_EQ(board_tag::nameLength("x4c"), 3u);
  EXPECT_TRUE(scan(X4C_TAG, 5, "x4c;").compatible());
  EXPECT_TRUE(scan("CROSSPOINT-BOARD-V1:x4pro;", 5, "x4c;").mismatch());
}
