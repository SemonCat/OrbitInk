#pragma once

// The full OrbitInk Kai asset as a file on the SD card (EmbeddedFontFormat.h, external mode), for
// images that link only the UI subset. Bounded memory: the header is checked, the cmap, rank, smp
// and advance tables (about 8.6 KB for the full font) stay resident, the probability table is the
// subset's (checked equal), and every glyph's record and code is read from the file when needed.
// The X3 never holds the 1 MB asset in RAM.
//
// The file stays open while attached. Reads are serialized (layout and drawing can run on
// different tasks); a failed read (card removed, damaged file) makes that glyph missing, nothing
// else. Integrity (the pinned size and SHA-256) is checked by the caller before open().

#include <HalStorage.h>

#include <cstdint>
#include <memory>
#include <mutex>

#include "EmbeddedFontFormat.h"

namespace embedded_font {

class SdAsset final : public Reader {
 public:
  enum class Status : uint8_t {
    Ok,
    Missing,       // the file cannot be opened
    Size,          // not the expected size
    Header,        // not an OIEF header of the expected identity (content hash, name)
    Tables,        // the resident tables do not validate
    Incompatible,  // the accelerator does not match (metrics, name or probability table)
    Oom,           // the resident tables could not be allocated
    Io,            // a read failed while opening
  };

  SdAsset() = default;
  ~SdAsset() { close(); }
  SdAsset(const SdAsset&) = delete;
  SdAsset& operator=(const SdAsset&) = delete;

  // Opens `path`, which must be exactly `expectedSize` bytes whose header carries `expectedHash`
  // (Asset::contentHash()) and the accelerator's family name. `accel`: the linked UI subset, or
  // nullptr (tests): then the probability table is resident too.
  Status open(const char* path, uint32_t expectedSize, uint32_t expectedHash, const Asset* accel);
  void close();
  bool isOpen() const { return asset_.valid(); }
  const Asset& asset() const { return asset_; }

  bool read(uint32_t offset, uint8_t* dst, uint32_t len) override;

  // Diagnostics and tests: reads served, reads failed.
  uint32_t reads() const { return reads_; }
  uint32_t failedReads() const { return failedReads_; }

 private:
  HalFile file_;
  bool fileOpen_ = false;
  uint32_t size_ = 0;
  std::unique_ptr<uint8_t[]> resident_;
  Asset asset_;
  std::mutex mutex_;
  uint32_t reads_ = 0;
  uint32_t failedReads_ = 0;
};

const char* statusName(SdAsset::Status s);

}  // namespace embedded_font
