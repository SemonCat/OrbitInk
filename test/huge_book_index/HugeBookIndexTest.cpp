// CrossPoint #3733 (chunked size lookup for very long spines) and #3955 (single-read central
// directory headers, length skip, last-lookup cache), against the real sources.
#include <gtest/gtest.h>

#include "HugeBookFixture.h"

using namespace hugebook;

TEST(HugeBookIndex, FiveThousandChaptersIndexExactlyWithinA64KbHeap) {
  const auto run = runIndex(5000, 64 * 1024);
  EXPECT_FALSE(run.aborted);
  EXPECT_EQ(run.refused, 0u);
  ASSERT_TRUE(run.built);
  EXPECT_TRUE(run.verified);
  EXPECT_LT(run.peakBytes, 64u * 1024u);
  // Five 1,024-target scans of the whole directory: bounded, not one read per spine item.
  EXPECT_LT(run.zipBytesRead, 6u * 400u * 1024u);
}

TEST(HugeBookIndex, SmallAndThresholdSpinesKeepExactSizes) {
  for (const int n : {1, 399, 400, 1025, 2049}) {
    const auto run = runIndex(n);
    ASSERT_TRUE(run.built) << n;
    EXPECT_TRUE(run.verified) << n;
  }
}

TEST(HugeBookIndex, TinyHeapDegradesToPerEntryLookupInsteadOfAborting) {
  // Room for the build's buffers but not for a 1,024- or even 64-target chunk.
  const auto run = runIndex(1200, 30 * 1024);
  EXPECT_FALSE(run.aborted);
  if (run.built) EXPECT_TRUE(run.verified);
}

namespace {
ZipFile::SizeTarget target(const std::string& name, uint16_t index) {
  return {ZipFile::fnvHash64(name.c_str(), name.size()), static_cast<uint16_t>(name.size()), index};
}
}  // namespace

TEST(ZipCentralDirectory, LookupWrapsSkipsOversizedNamesAndCachesTheLastHit) {
  HalStorage::resetTestFiles();
  const std::string path = "/z.epub";
  HalStorage::registerTestFile(path, buildZip(50));
  ZipFile zip(path);
  ASSERT_TRUE(zip.open());
  size_t size = 0;
  ASSERT_TRUE(zip.getInflatedFileSize(chapterName(10).c_str(), &size));
  EXPECT_EQ(size, chapterSize(10));
  ASSERT_TRUE(zip.getInflatedFileSize(chapterName(40).c_str(), &size));  // earlier in the directory: wraps
  EXPECT_EQ(size, chapterSize(40));
  const size_t before = HalStorage::bytesRead(path);
  ASSERT_TRUE(zip.getInflatedFileSize(chapterName(40).c_str(), &size));  // cached: no directory read
  EXPECT_EQ(HalStorage::bytesRead(path), before);
  EXPECT_FALSE(zip.getInflatedFileSize("OEBPS/Text/missing.xhtml", &size));
  EXPECT_FALSE(zip.getInflatedFileSize(("OEBPS/Images/" + std::string(300, 'x') + ".png").c_str(), &size));
  zip.close();  // close drops the cache
  ASSERT_TRUE(zip.getInflatedFileSize(chapterName(40).c_str(), &size));
  EXPECT_GT(HalStorage::bytesRead(path), before);
}

TEST(ZipCentralDirectory, BatchSizesFillCallerArraysAndIgnoreForeignIndices) {
  HalStorage::resetTestFiles();
  const std::string path = "/z.epub";
  HalStorage::registerTestFile(path, buildZip(300));
  ZipFile zip(path);
  std::vector<ZipFile::SizeTarget> targets{target(chapterName(5), 0), target(chapterName(299), 1),
                                           target("OEBPS/none.xhtml", 2), target(chapterName(7), 9)};
  std::sort(targets.begin(), targets.end(), [](const auto& a, const auto& b) {
    return a.hash < b.hash || (a.hash == b.hash && a.len < b.len);
  });
  uint32_t sizes[3] = {};
  EXPECT_EQ(zip.fillUncompressedSizes(targets.data(), targets.size(), sizes, 3), 2);
  EXPECT_EQ(sizes[0], chapterSize(5));
  EXPECT_EQ(sizes[1], chapterSize(299));
  EXPECT_EQ(sizes[2], 0u);
  EXPECT_EQ(zip.fillUncompressedSizes(nullptr, 0, sizes, 3), 0);
}

TEST(ZipCentralDirectory, TruncatedDirectoryAndMissingEndRecordFailCleanly) {
  HalStorage::resetTestFiles();
  auto bytes = buildZip(20);
  HalStorage::registerTestFile("/noeocd.epub", std::vector<uint8_t>(bytes.begin(), bytes.end() - 22));
  ZipFile noEnd("/noeocd.epub");
  size_t size = 0;
  EXPECT_FALSE(noEnd.getInflatedFileSize(chapterName(1).c_str(), &size));
  // Directory cut mid-header: the lookup stops at the short read instead of parsing garbage.
  size_t cdBytes = 0;
  auto cut = buildZip(20, &cdBytes);
  const size_t cdStart = cut.size() - 22 - cdBytes;
  cut.erase(cut.begin() + cdStart + 30, cut.end() - 22);
  HalStorage::registerTestFile("/cut.epub", cut);
  ZipFile truncated("/cut.epub");
  EXPECT_FALSE(truncated.getInflatedFileSize(chapterName(0).c_str(), &size));
}
