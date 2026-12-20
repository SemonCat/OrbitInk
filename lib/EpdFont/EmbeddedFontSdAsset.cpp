#include "EmbeddedFontSdAsset.h"

#include <Logging.h>

#include <cstring>
#include <new>

namespace embedded_font {

SdAsset::Status SdAsset::open(const char* path, const uint32_t expectedSize, const uint32_t expectedHash,
                              const Asset* accel) {
  close();
  if (path == nullptr || !Storage.openFileForRead("EMBF", path, file_)) return Status::Missing;
  fileOpen_ = true;
  size_ = static_cast<uint32_t>(file_.fileSize());
  const auto fail = [this](const Status s) {
    close();
    return s;
  };
  if (size_ != expectedSize) {
    LOG_ERR("EMBF", "%s is %u B, expected %u", path, static_cast<unsigned>(size_), static_cast<unsigned>(expectedSize));
    return fail(Status::Size);
  }
  uint8_t header[HEADER_BYTES];
  if (!read(0, header, sizeof(header))) return fail(Status::Io);
  Layout layout;
  if (Asset::layout(header, size_, layout) != Asset::Error::None || rd32(header + 68) != expectedHash ||
      (accel != nullptr && std::strncmp(reinterpret_cast<const char*>(header + 72), accel->name(), NAME_BYTES) != 0)) {
    LOG_ERR("EMBF", "%s is not the expected font asset", path);
    return fail(Status::Header);
  }
  if (layout.smpCount > Asset::MAX_EXTERNAL_SMP || layout.advanceCount > Asset::MAX_EXTERNAL_ADVANCES) {
    return fail(Status::Tables);
  }
  const bool ownProbs = accel == nullptr;
  const size_t bytes = layout.residentBytes(ownProbs);
  resident_.reset(new (std::nothrow) uint8_t[bytes]);
  if (!resident_) {
    LOG_ERR("EMBF", "No memory for the %u B font tables", static_cast<unsigned>(bytes));
    return fail(Status::Oom);
  }
  uint8_t* p = resident_.get();
  const struct {
    uint32_t off;
    size_t len;
  } sections[] = {
      {layout.cmapOff, CMAP_BYTES},
      {layout.rankOff, RANK_BLOCKS * 2},
      {layout.smpOff, layout.smpCount * 4u},
      {layout.advOff, layout.advanceCount * 2u},
      {layout.probOff, ownProbs ? CONTEXTS * 2 : 0},
  };
  for (const auto& section : sections) {
    if (section.len != 0 && !read(section.off, p, static_cast<uint32_t>(section.len))) return fail(Status::Io);
    p += section.len;
  }
  const Asset::Error error = asset_.attachExternal(*this, header, size_, resident_.get(), accel);
  if (error != Asset::Error::None) {
    LOG_ERR("EMBF", "%s rejected (error %u)", path, static_cast<unsigned>(error));
    return fail(error == Asset::Error::Accel ? Status::Incompatible
                : error == Asset::Error::Io  ? Status::Io
                                             : Status::Tables);
  }
  LOG_INF("EMBF", "SD font %s: %u glyphs, %u B resident, hash %08lx", path, static_cast<unsigned>(asset_.glyphCount()),
          static_cast<unsigned>(bytes), static_cast<unsigned long>(asset_.contentHash()));
  return Status::Ok;
}

void SdAsset::close() {
  asset_ = Asset{};
  resident_.reset();
  if (fileOpen_) file_.close();
  fileOpen_ = false;
  size_ = 0;
}

bool SdAsset::read(const uint32_t offset, uint8_t* dst, const uint32_t len) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (size_ == 0 || offset > size_ || len > size_ - offset) {
    ++failedReads_;
    return false;
  }
  const bool ok = file_.seekSet(offset) && (len == 0 || file_.read(dst, len) == static_cast<int>(len));
  ++reads_;
  if (!ok) ++failedReads_;
  return ok;
}

const char* statusName(const SdAsset::Status s) {
  switch (s) {
    case SdAsset::Status::Ok:
      return "OK";
    case SdAsset::Status::Missing:
      return "MISSING";
    case SdAsset::Status::Size:
      return "SIZE";
    case SdAsset::Status::Header:
      return "HEADER";
    case SdAsset::Status::Tables:
      return "TABLES";
    case SdAsset::Status::Incompatible:
      return "INCOMPATIBLE";
    case SdAsset::Status::Oom:
      return "OOM";
    case SdAsset::Status::Io:
      return "IO";
  }
  return "?";
}

}  // namespace embedded_font
