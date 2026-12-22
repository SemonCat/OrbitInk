#pragma once

#include <HalStorage.h>

#include <cstddef>
#include <cstdint>
#include <string>

#include "CoverThumbPolicy.h"

// X3 EPUB sleep cover frame cache. The first sleep on a book (per cover kind and crop mode) draws
// the cover from its BMP as before and saves the framebuffer planes it drew; every later sleep reads
// those planes straight into the framebuffer, one bulk read per plane, instead of loading the
// book's metadata and decoding the BMP row by row up to three times. No RAM beyond the
// framebuffer: planes are written from it and read into it.
//
// File (in the book's cache directory): the planes back to back (BW, then for the gray cover the
// LSB and MSB planes), then a TRAILER_BYTES trailer. The trailer names everything the pixels depend
// on (kind, crop, panel size, plane size and count) and the book file's size, so another panel,
// setting, format version or a different book at the same path never reuses a frame; each plane and
// the trailer carry a CRC-32. Written to a .tmp file and renamed only once complete.
//
// The pure rules are host-tested in test/sleep_cover_panel; SleepActivity owns the wiring.
namespace sleep_frame {

enum class Kind : uint8_t {
  Panel = 1,     // unfiltered: the panel-level 2-bit cover, BW base plus the LSB and MSB gray planes
  Contrast = 2,  // the Contrast filters: the 1-bit Contrast cover, one BW plane (inverted at draw)
};

constexpr uint8_t VERSION = 2;  // 2: the book digest (BookId) joined the trailer
constexpr uint8_t MAX_PLANES = 3;
constexpr size_t TRAILER_BYTES = 48;

// The EPUB file a cover was made from. Epub's cache directory is named after the path alone, so a
// book replaced at the same path shares it: the frame and the X3 cover BMPs are tied to this instead.
// `digest` is a CRC-32 over the file size, the ZIP end-of-central-directory record and the central
// directory (every entry's name, sizes and CRC-32), read in bounded pieces: the whole directory up
// to CD_HASH_LIMIT bytes, else its first and last CD_HASH_LIMIT / 2 bytes. No entry is parsed or
// inflated. A file without an end record hashes its last TAIL_PROBE bytes. Limit: a replacement
// that keeps the size and changes only entries in the unread middle of a directory larger than
// CD_HASH_LIMIT (roughly 400 entries) is not told apart.
struct BookId {
  uint32_t size = 0;
  uint32_t digest = 0;
  bool operator==(const BookId& o) const { return size == o.size && digest == o.digest; }
  bool operator!=(const BookId& o) const { return !(*this == o); }
};
constexpr size_t TAIL_PROBE = 1024;            // first look for the end record
constexpr size_t EOCD_MAX_SEARCH = 22 + 65535;  // the end record plus the longest ZIP comment
constexpr size_t CD_HASH_LIMIT = 32 * 1024;

struct Spec {
  Kind kind = Kind::Panel;
  bool crop = false;
  uint8_t planes = 0;
  uint32_t planeBytes = 0;   // GfxRenderer::getBufferSize()
  uint16_t panelWidth = 0;   // HalDisplay::getDisplayWidth()/getDisplayHeight(), physical
  uint16_t panelHeight = 0;
  uint32_t bookSize = 0;     // BookId of the EPUB file: a different book at the same path invalidates
  uint32_t bookDigest = 0;
  uint8_t orientation = 0;   // GfxRenderer::getOrientation() the cover was drawn in
  // sourceTag() of the cover BMP's versioned file name (cover_p1_..., cover_c1_...), so a new cover
  // format, size or panel level set never reuses a frame drawn from the old one.
  uint32_t sourceTag = 0;
};

inline uint8_t planesFor(const Kind kind) { return kind == Kind::Panel ? 3 : 1; }

struct Trailer {
  Spec spec;
  uint8_t version = 0;
  uint32_t planeCrc[MAX_PLANES] = {};
};

// What a frame file is, from its size and trailer.
enum class State : uint8_t {
  Absent,     // no file: draw from the BMP and save a frame
  Valid,      // size and trailer match the expected spec (plane CRCs are checked while reading)
  Invalid,    // torn, truncated, corrupt trailer, another version, panel, kind, crop or plane size
  OtherBook,  // a sound frame of another book file at this path: its source cover is stale as well
};

// CRC-32 (IEEE 802.3, reflected, as zlib): crc32Update(0, data, n) == zlib's crc32(0, data, n).
inline uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t size) {
  static constexpr uint32_t NIBBLE[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
                                          0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
                                          0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
  crc = ~crc;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    crc = (crc >> 4) ^ NIBBLE[crc & 0x0F];
    crc = (crc >> 4) ^ NIBBLE[crc & 0x0F];
  }
  return ~crc;
}

inline uint32_t sourceTag(const std::string& coverPath) {
  const size_t slash = coverPath.find_last_of('/');
  const size_t from = slash == std::string::npos ? 0 : slash + 1;
  return crc32Update(0, reinterpret_cast<const uint8_t*>(coverPath.data()) + from, coverPath.size() - from);
}

inline uint64_t fileBytes(const Spec& spec) {
  return static_cast<uint64_t>(spec.planes) * spec.planeBytes + TRAILER_BYTES;
}

// "OISF", version, kind, crop, planes, planeBytes, panel width and height, book size, the plane
// CRCs (unused slots 0), the orientation (byte 32, 33..35 zero), the source tag, the book digest,
// then the CRC of the 44 bytes before it. Little endian. VERSION is keyed to rendering only: bump it
// when this layout or the way a cover BMP is put on screen (placement, planes, refresh order) changes.
// A new cover BMP format is covered by its versioned file name (sourceTag); a build alone never is.
void encodeTrailer(const Spec& spec, const uint32_t planeCrc[MAX_PLANES], uint8_t out[TRAILER_BYTES]);
bool decodeTrailer(const uint8_t in[TRAILER_BYTES], Trailer& out);

// `fileSize`/`trailer` are only read when `exists` (and the trailer only when it decoded).
State classify(bool exists, uint64_t fileSize, bool trailerDecoded, const Trailer& trailer, const Spec& expected);

// <cacheDir>/sleep_frame_<panel|contrast>_<crop|fit>.bin
std::string path(const std::string& cacheDir, Kind kind, bool crop);

// <cacheDir>/sleep_cover_book.bin: the BookId the X3 cover BMPs in that directory were made for.
std::string coverBookPath(const std::string& cacheDir);

// --- book identity (SleepCoverFrame.cpp) ----------------------------------------------------------
// The digest over an already open file (bounded reads, see BookId). False: unreadable.
bool bookIdentity(HalFile& file, BookId& out);
bool bookIdentity(const std::string& epubPath, BookId& out);
// The recorded BookId of a cache directory's X3 covers (false: none, or damaged), and recording one
// (a .tmp file renamed into place).
bool loadCoverBook(const std::string& cacheDir, BookId& out);
bool saveCoverBook(const std::string& cacheDir, const BookId& id);

// --- cover misses ---------------------------------------------------------------------------------
// A cover that could not be built for this book file, recorded next to the cover BMP it stands for
// (<cover>.miss, so it is scoped to the same cover format version, crop, size and panel levels), so
// repeat sleeps go straight to the configured no-cover screen without parsing the OPF or decoding.
//   NoSource: the book names no JPG/PNG cover. Definitive for this BookId.
//   Decode: the image did not read or convert while the card took every write. Trusted only after
//     DECODE_FAILURES_TRUSTED consecutive failures (so a one-off allocation failure never hides a
//     healthy cover), and even then retried every DECODE_RETRY_EVERY sleeps.
//   Oversize: the converter succeeded and wrote a complete BMP, but its size is outside what the cover
//     box admits (cover_thumb::fitsBox(), Bitmap's 2048 x 3072 limit), e.g. a very tall image under
//     Crop. Deterministic for this book and variant: later sleeps skip the rebuild and go straight to
//     the legacy cover path (its cached cover, X3Cover::Fallback), never to the no-cover screen.
// Card trouble (open, write, close, rename), a torn or unreadable BMP and a missing file are never
// recorded. Another BookId, a damaged record or a cover that builds removes it.
enum class MissReason : uint8_t { NoSource = 1, Decode = 2, Oversize = 3 };
struct CoverMiss {
  BookId book;
  MissReason reason = MissReason::NoSource;
  uint8_t failures = 0;  // consecutive Decode failures (NoSource: 1)
  uint8_t skipped = 0;   // sleeps skipped since the last Decode retry
};
constexpr uint8_t DECODE_FAILURES_TRUSTED = 2;
constexpr uint8_t DECODE_RETRY_EVERY = 8;

std::string missPath(const std::string& coverPath);
bool loadMiss(const std::string& coverPath, CoverMiss& out);
bool saveMiss(const std::string& coverPath, const CoverMiss& miss);

enum class MissStep : uint8_t {
  Build,     // try to build the cover (no record, another book, or a bounded Decode retry)
  Skip,      // go straight to the no-cover screen; `next` is the record to save (Decode: skip count)
};
// What to do with the record `miss` (when `present`) for the book `book`. `next` is what to save on
// Skip (unchanged for NoSource).
MissStep missStep(bool present, const CoverMiss& miss, const BookId& book, CoverMiss& next);
// A cover BMP just written by a successful conversion that is complete (BM signature, 1 or 2 bpp, a
// file exactly as long as its header's rows) yet outside `box` or Bitmap's size limit. False for
// anything else: missing, unreadable, torn, another format, or a BMP that fits.
bool completeOversize(const std::string& coverPath, const cover_thumb::Box& box);
constexpr int BMP_MAX_WIDTH = 2048;   // Bitmap::parseHeaders() MAX_IMAGE_WIDTH
constexpr int BMP_MAX_HEIGHT = 3072;  // Bitmap::parseHeaders() MAX_IMAGE_HEIGHT

// The record after a failed build of kind `reason` (Decode counts on from a Decode record of the same
// book; anything else starts at 1).
CoverMiss afterFailure(bool present, const CoverMiss& previous, const BookId& book, MissReason reason);

// --- SD side (SleepCoverFrame.cpp) ----------------------------------------------------------------

// One frame file held open for a sleep's reads.
class Reader {
 public:
  State open(const std::string& path, const Spec& expected);
  // Reads every plane into `buffer` (planeBytes), last plane first, and checks each CRC: true
  // leaves plane 0 (BW) in `buffer`. False: a plane is unreadable or corrupt (the buffer holds
  // whatever was read; the caller draws afresh).
  bool verifyAll(uint8_t* buffer);
  // A later plane again (the gray cover's LSB/MSB, after the BW refresh), CRC-checked.
  bool readPlane(uint8_t plane, uint8_t* buffer);
  void close();

 private:
  HalFile file;
  Trailer trailer;
  bool readAt(uint8_t plane, uint8_t* buffer);
};

// Saves the planes drawn on a frame-cache miss. Planes are added in order straight from the
// framebuffer; commit() writes the trailer and renames the .tmp file over `path` only when every
// plane was added, written and closed. Anything else (a short write, an incomplete draw, a missing
// plane) removes the .tmp file and leaves no frame, so the next sleep draws from the BMP again.
class Writer {
 public:
  ~Writer();
  bool begin(const std::string& path, const Spec& spec);
  void addPlane(const uint8_t* data, bool drawComplete);
  bool commit();
  void abort();
  bool active() const { return open; }

 private:
  HalFile file;
  std::string finalPath;
  Spec spec;
  uint32_t planeCrc[MAX_PLANES] = {};
  uint8_t added = 0;
  bool open = false;
  bool failed = false;
};

}  // namespace sleep_frame
