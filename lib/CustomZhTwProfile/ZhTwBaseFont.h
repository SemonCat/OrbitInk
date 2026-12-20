#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "ZhTwHqFont.h"

// zh-TW basic Chinese font on the SD card (docs/zh-tw-hq-font.md, "Basic Chinese font").
//
// Images that link only the UI subset of OrbitInk Kai (Nightly) read book text with the full
// OrbitInk Kai asset from the card: one pinned file, the exact asset of the earlier full images.
// It gets there once, by the first of: an offline copy, a recovery from the previous app slot
// after an OTA from a full image, or a download (the same installer as the HQ fonts). The HQ
// packages stay optional and separate. Pure data and decisions only, host-tested in
// test/zh_tw_custom_profile.
namespace ZhTwBaseFont {

inline constexpr char BASE_URL[] = "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-base-v1/";
inline constexpr char FAMILY[] = "OrbitInkKai";
inline constexpr char ROOT[] = "/fonts";
inline constexpr char FILE_NAME[] = "OrbitInkKai-a6dffac61a87.oief";
inline constexpr char PATH[] = "/fonts/OrbitInkKai/OrbitInkKai-a6dffac61a87.oief";
inline constexpr uint32_t SIZE = 1092536;
inline constexpr char SHA256[] = "a6dffac61a870c51dfb406906c16edd065da2e543a826bba7aff87213e140ea9";
// The asset's own identity (header field: FNV-1a of its body). Font ids hash it, so books laid out
// with the full embedded font keep their section caches with this file.
inline constexpr uint32_t CONTENT_HASH = 0x2A7E22A0u;

inline constexpr ZhTwHqFont::File FILES[] = {{FILE_NAME, SIZE, SHA256}};
inline constexpr ZhTwHqFont::Package PACKAGE{FAMILY, FILES, 1, BASE_URL, ROOT, /*replaceMismatch=*/true};
static_assert(sizeof(BASE_URL) + sizeof(FILE_NAME) <= ZhTwHqFont::URL_MAX, "URL_MAX");

// Records that the file at PATH passed the SHA-256 check, so later boots only check its header and
// tables. Lives on the same card as the font (as do the settings): another card checks again.
inline constexpr char MARKER_PATH[] = "/.crosspoint/basefont.ok";

// Where the asset sits in the earlier full Nightly images (build 4501: X3, X4C). Tried first in the
// previous app slot; otherwise the slot is scanned for the header.
inline constexpr uint32_t KNOWN_IMAGE_OFFSETS[] = {262688, 288576};
// The linker aligns the asset to 4 bytes (EmbeddedFontAsset.cpp), so a scan tests every 4th byte.
inline constexpr uint32_t IMAGE_ALIGN = 4;
inline constexpr uint32_t HEADER_BYTES = 96;

constexpr uint32_t rd32(const uint8_t* p) {
  return p[0] | (p[1] << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// The first HEADER_BYTES of the pinned asset: OIEF v1, 96-byte header, SIZE bytes, CONTENT_HASH,
// family FAMILY. The SHA-256 decides; this only finds the candidate cheaply.
inline bool isBaseHeader(const uint8_t* h) {
  if (h == nullptr || std::memcmp(h, "OIEF", 4) != 0) return false;
  if ((h[4] | (h[5] << 8)) != 1 || (h[6] | (h[7] << 8)) != HEADER_BYTES) return false;
  if (rd32(h + 64) != SIZE || rd32(h + 68) != CONTENT_HASH) return false;
  return std::memcmp(h + 72, FAMILY, sizeof(FAMILY)) == 0;
}

// First aligned position >= `from` in buf[0, len) where the magic starts (the header may run past
// the buffer; the caller reads it whole), or len when there is none.
inline size_t nextMagic(const uint8_t* buf, const size_t len, size_t from) {
  from = (from + IMAGE_ALIGN - 1) / IMAGE_ALIGN * IMAGE_ALIGN;
  for (size_t i = from; i + 4 <= len; i += IMAGE_ALIGN) {
    if (buf[i] == 'O' && buf[i + 1] == 'I' && buf[i + 2] == 'E' && buf[i + 3] == 'F') return i;
  }
  return len;
}

// ---- Decisions -----------------------------------------------------------------------------------

// A recovery attempt from the previous app slot: only on a subset image, only while the card has no
// usable copy (missing, or failing its check), and only while `done` is clear. `done` is saved
// before each attempt, so a crash or power loss during one never repeats it.
constexpr bool shouldAttemptRecovery(const bool needsSdFont, const bool fileUsable, const bool done) {
  return needsSdFont && !fileUsable && !done;
}

enum class RecoveryOutcome : uint8_t {
  NoSource,   // no slot holds the pinned asset (or its bytes fail the SHA-256): nothing to retry
  Recovered,  // installed and checked on the card
  Retry,      // the valid asset was found, but the card could not take it (full, write or check
              // failure): try again next boot while that slot still holds it
};

// `done` after an attempt: set unless a valid source was found and the card failed. An empty slot
// is scanned once; a full or failing card is retried on later boots.
constexpr bool recoveryDoneAfter(const RecoveryOutcome o) { return o != RecoveryOutcome::Retry; }

// The automatic first-Home offer: once (recorded before any network use), on a boot armed for it
// (a cold boot or a power-button wake that lands on Home), while the battery allows unattended
// work, and only while book text has no font. It always asks first: Confirm connects, Back skips;
// it never connects or counts down by itself (ZhTwHqFontActivity, Kind::Base), so a wake to Home
// never brings up Wi-Fi uninvited.
constexpr bool shouldAutoStart(const bool needsSdFont, const bool fontAvailable, const bool armedThisBoot,
                               const bool autoDone, const bool batteryOk) {
  return needsSdFont && !fontAvailable && armedThisBoot && !autoDone && batteryOk;
}

// A reader selection rendered by OrbitInk Kai (its own name, or the legacy zh-TW package name read
// through it) that cannot load because the font is not on the card: kept for when it is (no
// selection is lost), the built-in font reads meanwhile.
constexpr bool keepsSelectionWithoutFont(const bool needsSdFont, const bool fontAvailable,
                                         const bool selectionUsesEmbedded) {
  return needsSdFont && !fontAvailable && selectionUsesEmbedded;
}

// Opening a book whose reader font waits for this font: say so (download, copy, or read on with the
// built-in font) until the prompt is declined once (persisted, so a wake into the book after a Back
// at the prompt does not ask again), and at most once per boot. Images (BMP) and pre-rendered XTC
// books need no font.
constexpr bool promptOnOpen(const bool needsSdFont, const bool fontAvailable, const bool readerWaitsForFont,
                            const bool promptedThisBoot, const bool bookUsesFonts, const bool declined) {
  return needsSdFont && !fontAvailable && readerWaitsForFont && !promptedThisBoot && bookUsesFonts && !declined;
}

// ---- Verified marker -----------------------------------------------------------------------------

inline constexpr size_t MARKER_MAX = 112;

// "OIEF1 <sha256> <size> <fat date> <fat time>\n" for the file as it is on the card now.
inline int formatMarker(char* out, const size_t cap, const uint32_t size, const uint16_t fatDate,
                        const uint16_t fatTime) {
  return std::snprintf(out, cap, "OIEF1 %s %lu %u %u\n", SHA256, static_cast<unsigned long>(size),
                       static_cast<unsigned>(fatDate), static_cast<unsigned>(fatTime));
}

// The marker on the card describes this exact file (pinned hash, its size and modification stamp).
// Anything else, including a truncated or foreign marker, means "check again".
inline bool markerMatches(const char* text, const size_t len, const uint32_t size, const uint16_t fatDate,
                          const uint16_t fatTime) {
  if (text == nullptr || size != SIZE) return false;
  char want[MARKER_MAX];
  const int n = formatMarker(want, sizeof(want), size, fatDate, fatTime);
  return n > 0 && static_cast<size_t>(n) == len && std::memcmp(text, want, len) == 0;
}

}  // namespace ZhTwBaseFont
