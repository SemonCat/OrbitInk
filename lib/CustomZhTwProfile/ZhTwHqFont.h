#pragma once

#include <cstddef>
#include <cstdint>

// zh-TW high-quality reader font, downloaded once per board (docs/zh-tw-hq-font.md).
//
// Each board has one fixed package: a font family folder of exactly these files, fetched from one
// fixed, immutable release URL and accepted only when every file's length and SHA-256 equal the
// values below.
// No manifest is downloaded (the X3 has no heap for a generic one); a new font release needs a new
// firmware with new values here. Pure data and decisions only, host-tested in
// test/zh_tw_custom_profile.
namespace ZhTwHqFont {

inline constexpr char BASE_URL[] = "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-v1/";
// The X4C KaiPixel package's own release; never used by the X3 or by the v1 packages.
inline constexpr char PIXEL_BASE_URL[] = "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-v2/";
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
  const char* baseUrl = BASE_URL;  // release folder the files are fetched from
  // Fixed font root for the family folder ("/fonts"); nullptr: the root the registry uses for the
  // family, else its default write root.
  const char* root = nullptr;
  // A file in the family folder with a package name that fails the check is moved aside (to
  // STAGING_DIR/<name>.bad) and fetched again, instead of stopping the run as a CONFLICT. Only for
  // a content-addressed name no other file can legitimately carry (the base font).
  bool replaceMismatch = false;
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

// Family names alone identify an applied HQ family at boot and in the selection rules, so the X4C
// image recognises KaiVector without the v1 URL or file descriptors, and the X3 image never
// carries KaiPixel's v2 ones (the installer refers only to its own board's package).
inline constexpr char KAI_VECTOR_FAMILY[] = "KaiVector";
inline constexpr char KAI_PIXEL_FAMILY[] = "KaiPixel";
constexpr bool sameName(const char* a, const char* b) {
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}
static_assert(sameName(X4C_PACKAGE.family, KAI_VECTOR_FAMILY), "KaiVector family name");

// KaiPixel's largest size, for good: its reader sizes are exactly 10, 12, ... 28 pt. A larger
// stored size reads at 28 pt (snapped only once KaiPixel loads). Vector families keep every size.
inline constexpr uint8_t KAI_PIXEL_MAX_POINT_SIZE = 28;

// X4C (current): KaiPixel, the same GuanKiapTsingKhai V1.20 design pre-rendered by the X4C's own
// TtfEpdFont rasterizer into 2-bit v4 .cpfont files (regular, bold, italic, bold italic), one per
// reader size; 14 pt also serves the UI. 22,551 codepoints in 6,125 intervals per style, beyond the
// BMP, so they load only with the PSRAM interval allowance (SdCardFont::MAX_PSRAM_INTERVALS).
// KaiVector above stays defined and is never deleted: devices that use it keep it.
inline constexpr File X4C_PIXEL_FILES[] = {
    {"KaiPixel_10.cpfont", 10640788, "3f315cece2ba453b14f1ea8d56e7514e7b138a0361e217203ee96139ece14e77"},
    {"KaiPixel_12.cpfont", 14208889, "e01aaca06ff330dc0a3805759997cc3d2adc5ff6b734eacc54c40a9681e60685"},
    {"KaiPixel_14.cpfont", 18205819, "5d2a3d1d994f8734670fdd77935dea61d3f88e6b82c1f7eb21ddd4cdae2048c1"},
    {"KaiPixel_16.cpfont", 22981996, "557e03ed7f077932364d03938a6496031e9a41aebc4147f5d8e3181511d4e37c"},
    {"KaiPixel_18.cpfont", 29574189, "eea1b079f9aceba2256e0ad66f56e84e73b5028f8cbfd84bc73673961132745c"},
    {"KaiPixel_20.cpfont", 35582877, "b202e2d28acf683a7d4e534f96556c7e1bb09f9a641fef9ce8bb20ec00210ea9"},
    {"KaiPixel_22.cpfont", 42172545, "1a8b838cab6995e28788c8290047da721d06655185d93e333478de1d282dc22d"},
    {"KaiPixel_24.cpfont", 49253349, "b66dcd7e54c29beb500335b37aa2e2db58c608264c863b0fa0c3470ac9d35e8c"},
    {"KaiPixel_26.cpfont", 57062603, "7970cf2c9720517a1725041b1d9cdd6086eb8992270fb790a9de3a274fea67e3"},
    {"KaiPixel_28.cpfont", 65405744, "c8e85ec4b326d4bcb9a86df8f256ece6f4c0517b5cf213b25c6ce0b8f644f3ae"},
    {"KaiPixel-OFL.txt", 4187, "b25cd70b4f61cd420daecd45aa79115914c1cef771f4b4b9811e2005d2761fb4"},
};
inline constexpr Package X4C_PIXEL_PACKAGE{KAI_PIXEL_FAMILY, X4C_PIXEL_FILES,
                                           sizeof(X4C_PIXEL_FILES) / sizeof(X4C_PIXEL_FILES[0]), PIXEL_BASE_URL};

inline constexpr size_t MAX_FILES = 16;
// Installer URL buffer: base URL + a file name shorter than 64 bytes.
inline constexpr size_t URL_MAX = 192;
static_assert(sizeof(BASE_URL) + 64 <= URL_MAX && sizeof(PIXEL_BASE_URL) + 64 <= URL_MAX, "URL_MAX");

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

// ---- X4C KaiPixel: the package that replaces the managed KaiVector -------------------------------

// The reader font is KaiVector because the v1 installer applied it (zhTwHqFontAuto) and the user
// never picked a family since (every pick clears the marker). A KaiVector the user picked is theirs.
constexpr bool isManagedLegacyHq(const bool hqAuto, const bool selectionIsLegacyHq) {
  return hqAuto && selectionIsLegacyHq;
}

// The automatic first-Home run of the KaiPixel package: once (its own marker, recorded before any
// network use), on a boot armed for it, while the battery allows, and only for a selection this
// feature manages: the untouched embedded default of a device whose v1 run never started (a new or
// never-offered device), or the KaiVector that run applied (autoDone may already be 1 there).
// A device that skipped or failed the v1 offer keeps the embedded font; Settings can install.
constexpr bool shouldAutoStartPixel(const bool boardHasPackage, const bool armedThisBoot, const bool pixelAutoDone,
                                    const bool v1AutoDone, const bool batteryOk, const Selection s,
                                    const bool hqAuto, const bool selectionIsLegacyHq) {
  if (!boardHasPackage || !armedThisBoot || pixelAutoDone || !batteryOk) return false;
  return (isManagedDefault(s) && !v1AutoDone) || isManagedLegacyHq(hqAuto, selectionIsLegacyHq);
}

// What a verified KaiPixel install changes. The embedded default moves as in activation() (text AA
// on). A managed KaiVector moves to KaiPixel with text AA as the user left it. The stored point
// size is kept; a size KaiPixel has no file for reads at the nearest one it has (the setting is
// snapped when the font loads, as for any SD family). Anything else stays; KaiPixel is only
// installed.
struct PixelActivation {
  bool apply;
  bool enableTextAa;
  bool replacesLegacyHq;  // remember to fall back to KaiVector if KaiPixel later fails to load
};
constexpr PixelActivation pixelActivation(const Selection s, const bool hqAuto, const bool selectionIsLegacyHq) {
  if (isManagedDefault(s)) return {true, true, false};
  if (isManagedLegacyHq(hqAuto, selectionIsLegacyHq)) return {true, false, true};
  return {false, false, false};
}

// Boot: the applied KaiPixel is gone or does not load (no PSRAM this boot, a damaged file). The
// font it replaced comes back: KaiVector while that family is still on the card (it is never
// deleted), else the embedded font as the managed default (where the image has it).
enum class PixelRevert : uint8_t { None, ToLegacyHq, ToEmbedded };
constexpr PixelRevert pixelRevert(const bool hqAuto, const bool selectionIsPixel, const bool pixelLoads,
                                  const bool replacedLegacyHq, const bool legacyHqOnCard,
                                  const bool imageHasEmbedded) {
  if (!hqAuto || !selectionIsPixel || pixelLoads) return PixelRevert::None;
  if (replacedLegacyHq && legacyHqOnCard) return PixelRevert::ToLegacyHq;
  return imageHasEmbedded ? PixelRevert::ToEmbedded : PixelRevert::None;
}

// Packages this large are offered first even by the automatic run with a saved network: the
// download takes minutes and most of an hour on a slow network. The v1 packages (14.7 MB on the
// X4C, 52 MB on the X3) keep downloading on their own as before.
inline constexpr uint64_t AUTO_ASK_ABOVE_BYTES = 64ull << 20;
constexpr bool autoRunAsksFirst(const uint64_t bytesToDownload) { return bytesToDownload > AUTO_ASK_ABOVE_BYTES; }

// The automatic run's offer of such a package, with a saved network and the battery allowing
// unattended work, starts the download by itself after AUTO_START_DELAY_MS: the screen says so
// once and Back skips. Without a saved network it waits for Confirm (it never scans uninvited);
// the Settings entry never shows the offer.
inline constexpr uint32_t AUTO_START_DELAY_MS = 10000;
constexpr bool offerStartsByItself(const bool automaticRun, const bool savedNetwork, const bool batteryOk) {
  return automaticRun && savedNetwork && batteryOk;
}

enum class OfferStep : uint8_t { Wait, Connect, Skip };
// One loop pass of the offer screen. Back (pressed or held) always wins, then Confirm, then the
// countdown. `elapsedMs` is millis() - shownAt (unsigned, so a millis() wrap is harmless).
constexpr OfferStep offerStep(const bool startsByItself, const uint32_t elapsedMs, const bool back,
                              const bool confirm) {
  if (back) return OfferStep::Skip;
  if (confirm) return OfferStep::Connect;
  return startsByItself && elapsedMs >= AUTO_START_DELAY_MS ? OfferStep::Connect : OfferStep::Wait;
}

// The font screens close on a key press (skip, cancel, done) but leave only once no key is held,
// on the frame of the release, so neither the release nor a held key's long-press timer reaches the
// screen underneath, the book the reader opens next, or Home. A key pressed after that belongs to
// the next screen.
constexpr bool leaveNow(const bool closeRequested, const bool anyKeyHeld) { return closeRequested && !anyKeyHeld; }

// Boot or a font change: KaiPixel did not load (no PSRAM this boot, a refused allocation, a bad
// file). A KaiPixel the user picked keeps its selection and size for a later boot; this boot reads
// with the embedded font (or the built-in one). A KaiPixel this feature applied falls back as
// pixelRevert() says.
constexpr bool pixelFailureKeepsSelection(const bool selectionIsPixel, const bool hqAuto) {
  return selectionIsPixel && !hqAuto;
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
