#pragma once

#include <cstddef>
#include <cstdint>

// zh-TW high-quality reader font, downloaded once per board (docs/zh-tw-hq-font.md).
//
// Each board has one fixed package: a font family folder of exactly these files, fetched from one
// fixed release URL and accepted only when every file's length and SHA-256 equal the values below.
// No manifest is downloaded (the X3 has no heap for a generic one); a new font release needs a new
// firmware with new values here. Pure data and decisions only, host-tested in
// test/zh_tw_custom_profile.
namespace ZhTwHqFont {

inline constexpr char BASE_URL[] = "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-v1/";
// Hidden staging folder: never scanned as a font root, never shown in the file browser.
inline constexpr char STAGING_DIR[] = "/.crosspoint/hqfont";

struct File {
  const char* name;    // release asset basename == file name in the family folder
  uint32_t size;       // bytes
  const char* sha256;  // 64 lowercase hex digits
};

struct Package {
  const char* family;  // font family folder name (also the reader font setting)
  const File* files;
  size_t count;
};

// X3: OrbitInk Kai HD, 2-bit v4 .cpfont files with the public charset. 14 pt serves the UI.
inline constexpr File X3_FILES[] = {
    {"OrbitInkKaiHD_14.cpfont", 3266846, "aa7dfcb6ee7587803b014da0865c72849f10588f5e28d72c8dafcae5f2c85eb8"},
    {"OrbitInkKaiHD_18.cpfont", 5045484, "ba7d2465ee4e81b3ee6188252c306cc63fa86cda1d9db0deb92f28fe6301c995"},
    {"OrbitInkKaiHD_20.cpfont", 6173968, "9f8098c39d14629213e024e132cd61226046cf60a5e95108257378dadb27303a"},
    {"OrbitInkKaiHD_22.cpfont", 7333066, "c359c8a6a5e0e69750f300a48aac8d17b91f2b67eacc104a7e5f36abd2017f56"},
    {"OrbitInkKaiHD_24.cpfont", 8620726, "89f420c51d48c3a591110d73d51b06c9c58e11cfa9e71ed18ac8193ec861ea93"},
    {"OrbitInkKaiHD_26.cpfont", 10098976, "002d92bf856e68ca3bd979e50f29df40bb90d8b2ccab6a9faa1cd4719136368c"},
    {"OrbitInkKaiHD_28.cpfont", 11660168, "4e3670ac44b894777c280bf7fdc08a5a7011725e8bcb930469fdd2c9edd980bc"},
    {"OrbitInkKaiHD-OFL.txt", 4463, "edf0b1d8e9af35e9af2f164a7293fcad177c9a12383c734694b71b3058ec9ca2"},
};
inline constexpr Package X3_PACKAGE{"OrbitInkKaiHD", X3_FILES, sizeof(X3_FILES) / sizeof(X3_FILES[0])};

// X4C: the original GuanKiapTsingKhai V1.20 TrueType font, rendered by the vector font path.
inline constexpr File X4C_FILES[] = {
    {"GuanKiapTsingKhai.ttf", 14675776, "758632243c499e431fd0c847f5e8c431acf59a9b41a26237a819466139994d38"},
    {"KaiVector-OFL.txt", 4187, "b25cd70b4f61cd420daecd45aa79115914c1cef771f4b4b9811e2005d2761fb4"},
};
inline constexpr Package X4C_PACKAGE{"KaiVector", X4C_FILES, sizeof(X4C_FILES) / sizeof(X4C_FILES[0])};

inline constexpr size_t MAX_FILES = 8;

constexpr uint64_t totalBytes(const Package& p) {
  uint64_t sum = 0;
  for (size_t i = 0; i < p.count; ++i) sum += p.files[i].size;
  return sum;
}

constexpr int hexNibble(const char c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// 64 lowercase hex digits -> 32 bytes. False on any other input.
inline bool parseSha256(const char* hex, uint8_t out[32]) {
  if (hex == nullptr) return false;
  for (size_t i = 0; i < 32; ++i) {
    const int hi = hexNibble(hex[2 * i]);
    const int lo = hi < 0 ? -1 : hexNibble(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
  return hex[64] == '\0';
}

// ---- Which font the reader uses ------------------------------------------------------------------

struct Selection {
  bool profileApplied;       // zhTwCustomProfileApplied
  bool embeddedAuto;         // zhTwEmbeddedFontAuto: the profile itself chose the embedded font
  bool selectionIsEmbedded;  // reader font setting names the embedded OrbitInk Kai
};

// The only selection this feature ever changes: the embedded font the zh-TW profile chose and the
// user never replaced. A font the user picked (including picking OrbitInk Kai again), a legacy SD
// package, any other SD or vector family and any built-in font are user choices and stay.
constexpr bool isManagedDefault(const Selection s) {
  return s.profileApplied && s.embeddedAuto && s.selectionIsEmbedded;
}

// The automatic first-Home run: once per device (autoDone is recorded before any network use), only
// on a boot armed for it (a normal cold boot that landed on Home), only while the battery allows
// unattended work, and only when it could change something.
constexpr bool shouldAutoStart(const bool boardHasPackage, const bool armedThisBoot, const bool autoDone,
                               const bool batteryOk, const Selection s) {
  return boardHasPackage && armedThisBoot && !autoDone && batteryOk && isManagedDefault(s);
}

// What a verified install changes. Size, line spacing and every other setting stay; text AA is
// turned on (the HQ fonts carry gray levels) and can be turned off again by the user.
struct Activation {
  bool apply;           // set the reader font to the package family
  bool enableTextAa;    // textAntiAliasing = 1
};
constexpr Activation activation(const Selection s) {
  const bool apply = isManagedDefault(s);
  return {apply, apply};
}

// Boot: the HQ family this feature applied is gone from the card or does not load. On images with
// the embedded font, the reader goes back to it as the managed default (and a later run can apply
// the HQ font again); elsewhere the existing handling (clear to the built-in font) is unchanged.
constexpr bool shouldRevertToEmbedded(const bool hqAuto, const bool selectionIsHq, const bool hqLoads,
                                      const bool imageHasEmbedded) {
  return hqAuto && selectionIsHq && !hqLoads && imageHasEmbedded;
}

// ---- Per-file plan -------------------------------------------------------------------------------

enum class FileState : uint8_t {
  Installed,  // the family folder already holds exactly this file (length + SHA-256)
  Staged,     // a verified copy waits in STAGING_DIR
  Partial,    // STAGING_DIR/<name>.part holds a prefix: the download resumes there
  Missing,    // download from the start
  Conflict,   // the family folder holds a different file of this name: never overwritten
};

struct FileFacts {
  bool finalExists;
  bool finalMatches;   // length and SHA-256 checked on the card
  bool stagedMatches;  // STAGING_DIR/<name> exists and matches
  uint32_t partSize;   // bytes in STAGING_DIR/<name>.part (0: none)
};

constexpr FileState classify(const FileFacts& f, const uint32_t expectedSize) {
  if (f.finalExists) return f.finalMatches ? FileState::Installed : FileState::Conflict;
  if (f.stagedMatches) return FileState::Staged;
  if (f.partSize > 0 && f.partSize < expectedSize) return FileState::Partial;
  return FileState::Missing;
}

constexpr bool needsNetwork(const FileState s) { return s == FileState::Partial || s == FileState::Missing; }

// Bytes still to be written for one file: a Partial file's prefix on the card is credited.
constexpr uint64_t bytesStillNeeded(const uint32_t size, const FileState s, const uint32_t partSize) {
  if (!needsNetwork(s)) return 0;
  return s == FileState::Partial && partSize < size ? size - partSize : size;
}

// ---- Download guards -----------------------------------------------------------------------------

// Free space left over after a download: settings, reading progress and caches share the card.
inline constexpr uint64_t SPACE_RESERVE = 4ull << 20;

enum class Space : uint8_t { Enough, Low, Unknown };

// Checked before any connection or write. `ok`, `totalBytes` and `freeBytes` are what
// HalStorage::getSpace() reports; `needed` is the bytes still to download. A card that reports no
// capacity, or more free space than capacity, is Unknown. Never overflows.
constexpr Space checkSpace(const bool ok, const uint64_t totalBytes, const uint64_t freeBytes, const uint64_t needed) {
  if (!ok || totalBytes == 0 || freeBytes > totalBytes) return Space::Unknown;
  return freeBytes >= needed && freeBytes - needed >= SPACE_RESERVE ? Space::Enough : Space::Low;
}

// How an ota_fetch::getResumable() call ended, as far as a resumed file cares.
enum class FetchEnd : uint8_t { BadResponse, HttpStatus, Other };

// A resumed file (offset > 0) is started over only when the server refused the Range request on the
// first try: a 200 (whole file) or a 206 of another range, which ota_fetch reports as BAD_RESPONSE
// with that status, or a 416. Everything else keeps the partial file for the next run: header TLS
// drops and peer closes (BAD_RESPONSE, status 0), bad redirects, 403/429/5xx, timeouts, truncation.
constexpr bool restartAfterRangeRefusal(const uint32_t offset, const bool firstAttempt, const FetchEnd end,
                                        const int status) {
  return offset > 0 && firstAttempt &&
         ((end == FetchEnd::BadResponse && (status == 200 || status == 206)) ||
          (end == FetchEnd::HttpStatus && status == 416));
}

}  // namespace ZhTwHqFont
