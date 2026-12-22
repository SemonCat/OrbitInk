#include "SleepCoverFrame.h"

#include <Logging.h>

namespace sleep_frame {
namespace {
constexpr uint8_t MAGIC[4] = {'O', 'I', 'S', 'F'};
constexpr size_t SIGNED_BYTES = TRAILER_BYTES - 4;  // the trailer CRC covers everything before it

void put16(uint8_t* at, const uint16_t v) {
  at[0] = static_cast<uint8_t>(v);
  at[1] = static_cast<uint8_t>(v >> 8);
}
void put32(uint8_t* at, const uint32_t v) {
  put16(at, static_cast<uint16_t>(v));
  put16(at + 2, static_cast<uint16_t>(v >> 16));
}
uint16_t get16(const uint8_t* at) { return static_cast<uint16_t>(at[0] | at[1] << 8); }
uint32_t get32(const uint8_t* at) { return get16(at) | static_cast<uint32_t>(get16(at + 2)) << 16; }

bool sameLayout(const Spec& a, const Spec& b) {
  return a.kind == b.kind && a.crop == b.crop && a.planes == b.planes && a.planeBytes == b.planeBytes &&
         a.panelWidth == b.panelWidth && a.panelHeight == b.panelHeight && a.orientation == b.orientation &&
         a.sourceTag == b.sourceTag;
}
}  // namespace

void encodeTrailer(const Spec& spec, const uint32_t planeCrc[MAX_PLANES], uint8_t out[TRAILER_BYTES]) {
  for (size_t i = 0; i < TRAILER_BYTES; ++i) out[i] = 0;
  for (int i = 0; i < 4; ++i) out[i] = MAGIC[i];
  out[4] = VERSION;
  out[5] = static_cast<uint8_t>(spec.kind);
  out[6] = spec.crop ? 1 : 0;
  out[7] = spec.planes;
  put32(out + 8, spec.planeBytes);
  put16(out + 12, spec.panelWidth);
  put16(out + 14, spec.panelHeight);
  put32(out + 16, spec.bookSize);
  for (uint8_t i = 0; i < MAX_PLANES; ++i) put32(out + 20 + 4 * i, i < spec.planes ? planeCrc[i] : 0);
  out[32] = spec.orientation;  // out[33..35] reserved (0)
  put32(out + 36, spec.sourceTag);
  put32(out + SIGNED_BYTES, crc32Update(0, out, SIGNED_BYTES));
}

bool decodeTrailer(const uint8_t in[TRAILER_BYTES], Trailer& out) {
  for (int i = 0; i < 4; ++i) {
    if (in[i] != MAGIC[i]) return false;
  }
  if (get32(in + SIGNED_BYTES) != crc32Update(0, in, SIGNED_BYTES)) return false;
  out = {};
  out.version = in[4];
  if (in[5] != static_cast<uint8_t>(Kind::Panel) && in[5] != static_cast<uint8_t>(Kind::Contrast)) return false;
  if (in[6] > 1 || in[7] == 0 || in[7] > MAX_PLANES) return false;
  out.spec.kind = static_cast<Kind>(in[5]);
  out.spec.crop = in[6] == 1;
  out.spec.planes = in[7];
  out.spec.planeBytes = get32(in + 8);
  out.spec.panelWidth = get16(in + 12);
  out.spec.panelHeight = get16(in + 14);
  out.spec.bookSize = get32(in + 16);
  for (uint8_t i = 0; i < MAX_PLANES; ++i) out.planeCrc[i] = get32(in + 20 + 4 * i);
  out.spec.orientation = in[32];
  out.spec.sourceTag = get32(in + 36);
  return in[33] == 0 && in[34] == 0 && in[35] == 0;
}

State classify(const bool exists, const uint64_t fileSize, const bool trailerDecoded, const Trailer& trailer,
               const Spec& expected) {
  if (!exists) return State::Absent;
  if (expected.planes == 0 || expected.planes > MAX_PLANES || expected.planeBytes == 0) return State::Invalid;
  if (fileSize != fileBytes(expected) || !trailerDecoded) return State::Invalid;
  if (trailer.version != VERSION || !sameLayout(trailer.spec, expected)) return State::Invalid;
  return trailer.spec.bookSize == expected.bookSize ? State::Valid : State::OtherBook;
}

std::string path(const std::string& cacheDir, const Kind kind, const bool crop) {
  return cacheDir + "/sleep_frame_" + (kind == Kind::Panel ? "panel" : "contrast") + (crop ? "_crop" : "_fit") +
         ".bin";
}

// --- Reader ----------------------------------------------------------------------------------------

State Reader::open(const std::string& framePath, const Spec& expected) {
  close();
  trailer = {};
  if (!Storage.exists(framePath.c_str())) return State::Absent;
  if (!Storage.openFileForRead("SLP", framePath, file) || !file) return classify(true, 0, false, trailer, expected);
  const uint64_t size = file.fileSize();
  uint8_t raw[TRAILER_BYTES];
  bool decoded = false;
  if (size == fileBytes(expected) && file.seek(static_cast<size_t>(size - TRAILER_BYTES)) &&
      file.read(raw, TRAILER_BYTES) == static_cast<int>(TRAILER_BYTES)) {
    decoded = decodeTrailer(raw, trailer);
  }
  const State state = classify(true, size, decoded, trailer, expected);
  if (state != State::Valid) close();
  return state;
}

bool Reader::readAt(const uint8_t plane, uint8_t* buffer) {
  const uint32_t bytes = trailer.spec.planeBytes;
  if (!file || !buffer || plane >= trailer.spec.planes) return false;
  if (!file.seek(static_cast<size_t>(plane) * bytes)) return false;
  if (file.read(buffer, bytes) != static_cast<int>(bytes)) return false;
  return crc32Update(0, buffer, bytes) == trailer.planeCrc[plane];
}

bool Reader::verifyAll(uint8_t* buffer) {
  for (int plane = trailer.spec.planes - 1; plane >= 0; --plane) {
    if (!readAt(static_cast<uint8_t>(plane), buffer)) {
      LOG_ERR("SLP", "Sleep frame plane %d unreadable or corrupt", plane);
      return false;
    }
  }
  return true;
}

bool Reader::readPlane(const uint8_t plane, uint8_t* buffer) { return readAt(plane, buffer); }

void Reader::close() {
  if (file) file.close();
}

// --- Writer ----------------------------------------------------------------------------------------

Writer::~Writer() {
  if (open) abort();
}

bool Writer::begin(const std::string& framePath, const Spec& frameSpec) {
  if (open) abort();
  finalPath = framePath;
  spec = frameSpec;
  added = 0;
  failed = false;
  for (auto& crc : planeCrc) crc = 0;
  if (spec.planes == 0 || spec.planes > MAX_PLANES || spec.planeBytes == 0) return false;
  const std::string temp = finalPath + ".tmp";
  Storage.remove(temp.c_str());  // a stale one from an interrupted sleep
  if (!Storage.openFileForWrite("SLP", temp, file)) return false;
  open = true;
  return true;
}

void Writer::addPlane(const uint8_t* data, const bool drawComplete) {
  if (!open || failed) return;
  if (!data || !drawComplete || added >= spec.planes) {
    failed = true;
    return;
  }
  if (file.write(data, spec.planeBytes) != spec.planeBytes) {
    failed = true;
    return;
  }
  planeCrc[added++] = crc32Update(0, data, spec.planeBytes);
}

bool Writer::commit() {
  if (!open) return false;
  const std::string temp = finalPath + ".tmp";
  bool ok = !failed && added == spec.planes;
  if (ok) {
    uint8_t raw[TRAILER_BYTES];
    encodeTrailer(spec, planeCrc, raw);
    ok = file.write(raw, TRAILER_BYTES) == TRAILER_BYTES;
  }
  const bool closed = file.close();
  open = false;
  ok = ok && closed;
  if (ok) {
    Storage.remove(finalPath.c_str());
    ok = Storage.rename(temp.c_str(), finalPath.c_str());
  }
  if (!ok) {
    Storage.remove(temp.c_str());
    LOG_ERR("SLP", "Sleep frame not saved (planes %u/%u)", static_cast<unsigned>(added),
            static_cast<unsigned>(spec.planes));
  }
  return ok;
}

void Writer::abort() {
  if (!open) return;
  file.close();
  open = false;
  Storage.remove((finalPath + ".tmp").c_str());
}

}  // namespace sleep_frame
