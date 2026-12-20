#pragma once

#include <ZhTwHqFont.h>

#include <cstddef>
#include <cstdint>

// Installs this board's zh-TW high-quality font package (lib/CustomZhTwProfile/ZhTwHqFont.h) and
// applies it to the managed default. See docs/zh-tw-hq-font.md.
//
// Files are only ever written in ZhTwHqFont::STAGING_DIR. A file reaches the family folder by a
// rename, and only after its length and SHA-256 were read back from the card; a file of the same
// name that differs is never replaced (CONFLICT). Nothing in the family folder is deleted. Verified
// files and partial downloads stay staged, so a retry downloads only what is still missing.
namespace zh_tw_hq_font {

// This board's package, or nullptr (no zh-TW profile, or the X4C without vector font support or
// without PSRAM this boot). X4C: KaiPixel (ZhTwHqFont::X4C_PIXEL_PACKAGE).
const ZhTwHqFont::Package* boardPackage();
// Which of this board's HQ families `family` names, by name only (current or legacy, whatever
// PSRAM does this boot). Used by the boot fallback and the selection rules; never a download.
enum class AppliedHq : uint8_t { None, X3Hd, KaiPixel, KaiVector };
AppliedHq appliedPackage(const char* family);
// The X4C's legacy HQ family name (KaiVector, never deleted); nullptr on other boards.
const char* legacyFamily();
// The reader font setting names the legacy family.
bool selectionIsLegacyHq();

// The boot routing marks the one boot whose first Home entry may start the automatic run (main.cpp:
// a normal cold boot that lands on Home). takeFirstHome() consumes the mark on the first Home entry.
void armFirstHome();
bool takeFirstHome();

// Home calls this on entry: consumes the mark and decides (ZhTwHqFont::shouldAutoStart). When true,
// zhTwHqFontAutoDone is already saved, so neither a crash nor a skip brings the run back.
bool beginAutoRun();
// Home calls this first: the basic Chinese font (ZhTwBaseFont::PACKAGE) on a subset image whose
// book text has no font (`fontAvailable` false). Consumes the mark only when it starts (then the HQ
// run waits for a later cold boot); zhTwBaseFontAutoDone is saved first.
bool beginBaseAutoRun(bool fontAvailable);

// Reads `path` back and checks the exact length and SHA-256 of `spec` (no progress, no cancel).
bool verifyFile(const char* path, const ZhTwHqFont::File& spec);

ZhTwHqFont::Selection currentSelection();
// Applies ZhTwHqFont::activation() to SETTINGS and saves. True when the reader font changed.
bool activateIfManaged(const ZhTwHqFont::Package& package);

enum class Result : uint8_t {
  OK,
  CANCELLED,
  CONFLICT,   // a different file of a package name is in the family folder (conflictFile())
  SD_ERROR,   // open/write/rename on the card failed
  NETWORK,    // transport, HTTP or resume failure (partial bytes stay staged)
  VERIFY,     // downloaded bytes do not match the fixed length/SHA-256 (discarded)
  OOM,
  NO_SPACE,   // the card has less free space than the download plus ZhTwHqFont::SPACE_RESERVE
};
const char* resultName(Result r);

enum class Phase : uint8_t { Idle, Checking, Downloading, Verifying, Installing };

class Installer {
 public:
  explicit Installer(const ZhTwHqFont::Package& package) : package_(package) {}

  struct Hooks {
    // Called often during long work (hashing, transfer): poll input, set *cancel, request a paint.
    void (*progress)(void* ctx) = nullptr;
    // Called right before each TLS connection: free rebuildable font caches.
    void (*beforeNetwork)(void* ctx) = nullptr;
    void* ctx = nullptr;
    const volatile bool* cancel = nullptr;
  };

  // Offline: checks the family folder and the staging folder (hashing what is there).
  Result inspect(const Hooks& hooks);
  bool needsNetwork() const;
  uint64_t bytesToDownload() const;
  // Offline, after inspect() when needsNetwork(): OK when the card has room for bytesToDownload()
  // plus ZhTwHqFont::SPACE_RESERVE, NO_SPACE when it has not, SD_ERROR when it reports no usable size.
  Result checkSpace() const;
  // Network (WiFi already up): fetches every Partial/Missing file into staging and verifies it.
  Result download(const Hooks& hooks);
  // Offline: moves every staged file into the family folder. Call after inspect()/download() OK.
  Result commit();

  // Progress for the screen (read from the render task; plain values, written by this task).
  Phase phase() const { return phase_; }
  size_t fileIndex() const { return fileIndex_; }
  size_t fileCount() const { return package_.count; }
  uint64_t done() const { return done_; }
  uint64_t total() const { return total_; }
  const char* conflictFile() const { return conflict_; }
  const ZhTwHqFont::Package& package() const { return package_; }

 private:
  const ZhTwHqFont::Package& package_;
  ZhTwHqFont::FileState states_[ZhTwHqFont::MAX_FILES] = {};
  uint32_t partSizes_[ZhTwHqFont::MAX_FILES] = {};
  bool inspected_ = false;
  volatile Phase phase_ = Phase::Idle;
  volatile size_t fileIndex_ = 0;
  volatile uint64_t done_ = 0;
  volatile uint64_t total_ = 0;
  const char* conflict_ = "";

  Result downloadOne(size_t index, const Hooks& hooks);
};

}  // namespace zh_tw_hq_font
