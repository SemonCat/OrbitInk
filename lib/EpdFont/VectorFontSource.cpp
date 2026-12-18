#include "VectorFontSource.h"

#if CROSSPOINT_VECTOR_FONTS

#include <FtFont.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <cstring>

namespace {
constexpr size_t PREFIX_BYTES = 1024 * 1024;
// The prefix is taken only while it leaves this much PSRAM for FreeType and the glyph caches.
constexpr size_t PREFIX_PSRAM_RESERVE = 1536 * 1024;
}  // namespace

bool VectorFontSource::open(const std::string& path) {
  close();
  if (!Storage.openFileForRead("VFNT", path.c_str(), file_)) {
    LOG_ERR("VFNT", "Failed to open %s", path.c_str());
    return false;
  }
  size_ = static_cast<unsigned long>(file_.fileSize());
  if (size_ == 0) {
    LOG_ERR("VFNT", "Empty font file %s", path.c_str());
    close();
    return false;
  }
  const size_t prefix = size_ < PREFIX_BYTES ? size_ : PREFIX_BYTES;
  if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) >= prefix + PREFIX_PSRAM_RESERVE) {
    prefix_.resize(prefix);
    if (!file_.seekSet(0) || file_.read(prefix_.data(), prefix) != static_cast<int>(prefix)) {
      freeink::font::PsramVector<uint8_t>().swap(prefix_);  // stream everything instead
    }
  }
  chooseCollectionFace();
  LOG_INF("VFNT", "Opened %s (%lu KB, PSRAM prefix %u KB, face %u)", path.c_str(), size_ / 1024,
          static_cast<unsigned>(prefix_.size() / 1024), static_cast<unsigned>(faceIndex_));
  return true;
}

void VectorFontSource::close() {
  if (file_) file_.close();
  size_ = 0;
  freeink::font::PsramVector<uint8_t>().swap(prefix_);
  view_ = ttc_face_view::View{};
  faceIndex_ = 0;
}

unsigned long VectorFontSource::rawRead(const unsigned long offset, unsigned char* buffer, const unsigned long count) {
  if (count == 0 || offset >= size_) return 0;
  const unsigned long cached = prefix_.size();
  unsigned long done = 0;
  if (offset < cached) {
    done = offset + count <= cached ? count : cached - offset;
    memcpy(buffer, prefix_.data() + offset, done);
    if (done == count) return done;
  }
  if (!file_ || !file_.seekSet(offset + done)) return done;
  const int n = file_.read(buffer + done, count - done);
  return done + (n > 0 ? static_cast<unsigned long>(n) : 0);
}

unsigned long VectorFontSource::read(void* ctx, const unsigned long offset, unsigned char* buffer,
                                     const unsigned long count) {
  auto* self = static_cast<VectorFontSource*>(ctx);
  const unsigned long n = self->rawRead(offset, buffer, count);
  self->view_.patch(offset, buffer, n);
  return n;
}

void VectorFontSource::chooseCollectionFace() {
  uint8_t head[12 + 4 * ttc_face_view::MAX_FACES];
  const unsigned long got = rawRead(0, head, sizeof(head));
  const uint32_t faces = ttc_face_view::faceCount(head, got);
  if (faces <= 1) return;
  int best = -1;
  for (uint32_t i = 0; i < faces; ++i) {
    view_ = ttc_face_view::select(head, got, i);
    char family[64] = "";
    freeink::font::FtFont::FaceInfo info;
    if (freeink::font::FtFont::inspectStream(&VectorFontSource::read, this, size_, info, family, sizeof(family)) !=
        freeink::font::FtFont::InspectResult::Ok) {
      continue;
    }
    const int score = ttc_face_view::zhTwPreference(family);
    // Upright regular weight first within a script: a collection often holds several weights.
    const int weighted = score * 4 + (info.italic ? 0 : 2) + (info.weight == 400 ? 1 : 0);
    if (weighted > best) {
      best = weighted;
      faceIndex_ = i;
    }
  }
  view_ = ttc_face_view::select(head, got, faceIndex_);
}

#endif  // CROSSPOINT_VECTOR_FONTS
