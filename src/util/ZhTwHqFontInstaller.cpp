#include "ZhTwHqFontInstaller.h"

// clang-format off
// OtaFetch.h pulls Arduino/WiFi through SecureClient, whose macros must be seen first (see OtaFetch.cpp).
#if !defined(SIMULATOR)
#include "network/OtaFetch.h"
#endif
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <SdCardFont.h>
#include <EmbeddedFontAsset.h>
#include <SdCardFontRegistry.h>
#include <VectorFontSupport.h>
#include <mbedtls/sha256.h>
// clang-format on

#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "CustomZhTwProfile.h"
#include "ZhTwBaseFont.h"
#include "network/OtaChannel.h"
#include "util/LowBatteryGuard.h"
#include "util/TaskWatchdog.h"

namespace zh_tw_hq_font {

namespace {
constexpr size_t PATH_MAX_LEN = 160;
// The X4C's only package is KaiPixel (boardPackage()); every other board keeps its v1 rules.
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
constexpr bool PIXEL_BOARD = true;
#else
constexpr bool PIXEL_BOARD = false;
#endif
constexpr size_t HASH_CHUNK = 4096;
bool armed = false;

enum class Check : uint8_t { Match, Mismatch, Cancelled, Oom };

bool cancelled(const Installer::Hooks& hooks) { return hooks.cancel != nullptr && *hooks.cancel; }

const char* familyRoot(const ZhTwHqFont::Package& p) {
  if (p.root != nullptr) return p.root;
  const char* root = SdCardFontRegistry::findFamilyRoot(p.family);
  return root != nullptr ? root : SdCardFontRegistry::defaultWriteRoot();
}

void finalPath(const ZhTwHqFont::Package& p, const char* name, char* out) {
  snprintf(out, PATH_MAX_LEN, "%s/%s/%s", familyRoot(p), p.family, name);
}
void badPath(const char* name, char* out) { snprintf(out, PATH_MAX_LEN, "%s/%s.bad", ZhTwHqFont::STAGING_DIR, name); }
void stagedPath(const char* name, char* out) { snprintf(out, PATH_MAX_LEN, "%s/%s", ZhTwHqFont::STAGING_DIR, name); }
void partPath(const char* name, char* out) { snprintf(out, PATH_MAX_LEN, "%s/%s.part", ZhTwHqFont::STAGING_DIR, name); }

uint32_t fileSize(const char* path) {
  HalFile f;
  if (!Storage.openFileForRead("HQF", path, f)) return 0;
  const auto size = static_cast<uint32_t>(f.fileSize());
  f.close();
  return size;
}

// Reads `path` back from the card: Match only for exactly spec.size bytes with spec.sha256.
// `done`/`total` report the bytes hashed so far for the progress screen.
Check fileMatches(const char* path, const ZhTwHqFont::File& spec, const Installer::Hooks& hooks,
                  volatile uint64_t& done, volatile uint64_t& total) {
  uint8_t want[32];
  if (!ZhTwHqFont::parseSha256(spec.sha256, want)) return Check::Mismatch;
  HalFile file;
  if (!Storage.openFileForRead("HQF", path, file)) return Check::Mismatch;
  if (file.fileSize() != spec.size) {
    file.close();
    return Check::Mismatch;
  }
  auto buf = makeUniqueNoThrow<uint8_t[]>(HASH_CHUNK);
  if (!buf) {
    file.close();
    return Check::Oom;
  }
  done = 0;
  total = spec.size;
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, /*is224=*/0);
  uint32_t remaining = spec.size;
  Check result = Check::Match;
  while (remaining > 0) {
    resetTaskWatchdogIfSubscribed();
    if (hooks.progress) hooks.progress(hooks.ctx);
    if (cancelled(hooks)) {
      result = Check::Cancelled;
      break;
    }
    const size_t want_n = remaining < HASH_CHUNK ? remaining : HASH_CHUNK;
    const int n = file.read(buf.get(), want_n);
    if (n != static_cast<int>(want_n)) {
      result = Check::Mismatch;
      break;
    }
    mbedtls_sha256_update(&ctx, buf.get(), want_n);
    remaining -= static_cast<uint32_t>(want_n);
    done = done + want_n;
  }
  uint8_t digest[32];
  mbedtls_sha256_finish(&ctx, digest);
  mbedtls_sha256_free(&ctx);
  file.close();
  if (result == Check::Match && std::memcmp(digest, want, sizeof(digest)) != 0) result = Check::Mismatch;
  if (result == Check::Mismatch) LOG_ERR("HQF", "%s does not match %s", path, spec.name);
  return result;
}

// A file the font registry reads (a .cpfont or a vector font), as opposed to the base font's .oief.
bool registryFont(const char* name) {
  const size_t n = std::strlen(name);
  return SdCardFontRegistry::isVectorFontFilename(name) || (n > 7 && std::strcmp(name + n - 7, ".cpfont") == 0);
}

Result fromCheck(const Check c) { return c == Check::Cancelled ? Result::CANCELLED : Result::OOM; }

#if !defined(SIMULATOR)
ZhTwHqFont::FetchEnd fetchEnd(const ota_fetch::Result r) {
  return r == ota_fetch::Result::BAD_RESPONSE  ? ZhTwHqFont::FetchEnd::BadResponse
         : r == ota_fetch::Result::HTTP_STATUS ? ZhTwHqFont::FetchEnd::HttpStatus
                                               : ZhTwHqFont::FetchEnd::Other;
}

struct Sink {
  HalFile* file;
  const Installer::Hooks* hooks;
  volatile uint64_t* done;
  bool writeFailed;
};

bool writeChunk(const uint8_t* data, const size_t len, void* ctx) {
  auto* s = static_cast<Sink*>(ctx);
  if (s->file->write(data, len) != len) {
    s->writeFailed = true;
    return false;
  }
  *s->done = *s->done + len;
  if (s->hooks->progress) s->hooks->progress(s->hooks->ctx);
  return !cancelled(*s->hooks);
}
#endif
}  // namespace

#if CROSSFADE_CUSTOM_ZH_TW && !(defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C)
constexpr const char* X3_PACKAGE_FAMILY = ZhTwHqFont::X3_PACKAGE.family;
#endif

const ZhTwHqFont::Package* boardPackage() {
#if CROSSFADE_CUSTOM_ZH_TW
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  // KaiPixel loads only with the PSRAM interval allowance (installed at boot when PSRAM works):
  // without it there is nothing worth downloading this boot.
  return CROSSPOINT_VECTOR_FONTS && SdCardFont::psramAvailable() ? &ZhTwHqFont::X4C_PIXEL_PACKAGE : nullptr;
#else
  return &ZhTwHqFont::X3_PACKAGE;
#endif
#else
  return nullptr;
#endif
}

void armFirstHome() { armed = true; }

bool verifyFile(const char* path, const ZhTwHqFont::File& spec) {
  volatile uint64_t done = 0;
  volatile uint64_t total = 0;
  return fileMatches(path, spec, Installer::Hooks{}, done, total) == Check::Match;
}

bool beginBaseAutoRun(const bool fontAvailable) {
  if (!armed) return false;
  const bool batteryOk = LowBatteryGuard::unattendedAllowed() && !LowBatteryGuard::warning();
  if (!ZhTwBaseFont::shouldAutoStart(embedded_font::needsSdFont(), fontAvailable, true,
                                     SETTINGS.zhTwBaseFontAutoDone != 0, batteryOk)) {
    return false;
  }
  armed = false;  // this boot's first-Home run; the HQ run waits for a later cold boot
  SETTINGS.zhTwBaseFontAutoDone = 1;
  SETTINGS.saveToFile();
  LOG_INF("HQF", "First Home without the basic Chinese font: offering it");
  return true;
}

bool takeFirstHome() {
  const bool was = armed;
  armed = false;
  return was;
}

const char* legacyFamily() {
#if CROSSFADE_CUSTOM_ZH_TW && defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  return ZhTwHqFont::KAI_VECTOR_FAMILY;
#else
  return nullptr;
#endif
}

AppliedHq appliedPackage(const char* family) {
  if (family == nullptr || family[0] == '\0') return AppliedHq::None;
#if CROSSFADE_CUSTOM_ZH_TW
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  if (std::strcmp(family, ZhTwHqFont::KAI_PIXEL_FAMILY) == 0) return AppliedHq::KaiPixel;
  if (std::strcmp(family, ZhTwHqFont::KAI_VECTOR_FAMILY) == 0) return AppliedHq::KaiVector;
#else
  if (std::strcmp(family, X3_PACKAGE_FAMILY) == 0) return AppliedHq::X3Hd;
#endif
#endif
  return AppliedHq::None;
}

bool selectionIsLegacyHq() {
  const char* legacy = legacyFamily();
  return legacy != nullptr && std::strcmp(SETTINGS.sdFontFamilyName, legacy) == 0;
}

ZhTwHqFont::Selection currentSelection() {
  return {SETTINGS.zhTwCustomProfileApplied != 0, SETTINGS.zhTwEmbeddedFontAuto != 0,
          std::strcmp(SETTINGS.sdFontFamilyName, CustomZhTwProfile::EMBEDDED_FONT_FAMILY) == 0};
}

bool beginAutoRun() {
  if (!takeFirstHome()) return false;
  const bool batteryOk = LowBatteryGuard::unattendedAllowed() && !LowBatteryGuard::warning();
  const auto* package = boardPackage();
  const bool pixel = PIXEL_BOARD && package != nullptr;
  const bool start =
      pixel ? ZhTwHqFont::shouldAutoStartPixel(true, true, SETTINGS.zhTwHqFontPixelAutoDone != 0,
                                               SETTINGS.zhTwHqFontAutoDone != 0, batteryOk, currentSelection(),
                                               SETTINGS.zhTwHqFontAuto != 0, selectionIsLegacyHq())
            : ZhTwHqFont::shouldAutoStart(package != nullptr, true, SETTINGS.zhTwHqFontAutoDone != 0, batteryOk,
                                          currentSelection());
  if (!start) return false;
  if (pixel) SETTINGS.zhTwHqFontPixelAutoDone = 1;
  SETTINGS.zhTwHqFontAutoDone = 1;
  SETTINGS.saveToFile();
  LOG_INF("HQF", "First Home after install: starting the HQ font run");
  return true;
}

bool activateIfManaged(const ZhTwHqFont::Package& package) {
  ZhTwHqFont::PixelActivation step{};
  if (PIXEL_BOARD) {
    step = ZhTwHqFont::pixelActivation(currentSelection(), SETTINGS.zhTwHqFontAuto != 0, selectionIsLegacyHq());
  } else {
    const auto v1 = ZhTwHqFont::activation(currentSelection());
    step = {v1.apply, v1.enableTextAa, false};
  }
  if (!step.apply) {
    LOG_INF("HQF", "Reader font is the user's choice (%s); %s installed only", SETTINGS.sdFontFamilyName,
            package.family);
    return false;
  }
  snprintf(SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName), "%s", package.family);
  SETTINGS.zhTwEmbeddedFontAuto = 0;
  SETTINGS.zhTwHqFontAuto = 1;
  SETTINGS.zhTwHqFontReplacedLegacy = step.replacesLegacyHq ? 1 : 0;
  if (step.enableTextAa) SETTINGS.textAntiAliasing = 1;
  SETTINGS.saveToFile();
  LOG_INF("HQF", "Reader font is now %s (size %u, text AA %u)%s", package.family, SETTINGS.fontPointSize,
          SETTINGS.textAntiAliasing, step.replacesLegacyHq ? "; KaiVector kept as its fallback" : "");
  return true;
}

const char* resultName(const Result r) {
  switch (r) {
    case Result::OK:
      return "OK";
    case Result::CANCELLED:
      return "CANCELLED";
    case Result::CONFLICT:
      return "CONFLICT";
    case Result::SD_ERROR:
      return "SD_ERROR";
    case Result::NETWORK:
      return "NETWORK";
    case Result::VERIFY:
      return "VERIFY";
    case Result::OOM:
      return "OOM";
    case Result::NO_SPACE:
      return "NO_SPACE";
  }
  return "?";
}

Result Installer::inspect(const Hooks& hooks) {
  inspected_ = false;
  phase_ = Phase::Checking;
  conflict_ = "";
  char finalP[PATH_MAX_LEN];
  char stagedP[PATH_MAX_LEN];
  char partP[PATH_MAX_LEN];

  // A different vector file already in the family folder would compete with ours for the family
  // (SdCardFontRegistry::preferVectorFile): that folder is the user's, leave it alone.
  // On the X4C a vector file would also take over a .cpfont-only family (the registry renders the
  // vector file first), so there any foreign vector file in the folder stops the run.
  // A package of files the registry never reads (the base font) competes with nothing there.
  bool packageHasVector = false;
  bool packageHasRegistryFont = false;
  for (size_t i = 0; i < package_.count; ++i) {
    packageHasVector = packageHasVector || SdCardFontRegistry::isVectorFontFilename(package_.files[i].name);
    packageHasRegistryFont = packageHasRegistryFont || registryFont(package_.files[i].name);
  }
  if (packageHasRegistryFont && (packageHasVector || CROSSPOINT_VECTOR_FONTS)) {
    char dirP[PATH_MAX_LEN];
    snprintf(dirP, sizeof(dirP), "%s/%s", familyRoot(package_), package_.family);
    HalFile dir = Storage.open(dirP);
    if (dir && dir.isDirectory()) {
      char name[128];
      for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        entry.getName(name, sizeof(name));
        entry.close();
        if (!SdCardFontRegistry::isVectorFontFilename(name)) continue;
        bool ours = false;
        for (size_t i = 0; i < package_.count; ++i) ours = ours || std::strcmp(name, package_.files[i].name) == 0;
        if (!ours) {
          LOG_ERR("HQF", "%s holds another vector font (%s); not touched", dirP, name);
          conflict_ = package_.family;
          return Result::CONFLICT;
        }
      }
    }
    if (dir) dir.close();
  }

  for (size_t i = 0; i < package_.count; ++i) {
    const auto& spec = package_.files[i];
    fileIndex_ = i;
    finalPath(package_, spec.name, finalP);
    stagedPath(spec.name, stagedP);
    partPath(spec.name, partP);

    ZhTwHqFont::FileFacts facts{};
    facts.finalExists = Storage.exists(finalP);
    if (facts.finalExists) {
      const Check c = fileMatches(finalP, spec, hooks, done_, total_);
      if (c == Check::Cancelled || c == Check::Oom) return fromCheck(c);
      facts.finalMatches = c == Check::Match;
      // A damaged copy under a content-addressed name (an interrupted offline copy): set aside, kept
      // once, and fetched again. Every other package never touches a file it did not verify.
      if (!facts.finalMatches && package_.replaceMismatch) {
        char badP[PATH_MAX_LEN];
        badPath(spec.name, badP);
        if (!Storage.exists(ZhTwHqFont::STAGING_DIR) && !Storage.mkdir(ZhTwHqFont::STAGING_DIR)) return Result::SD_ERROR;
        if (Storage.exists(badP)) Storage.remove(badP);
        if (!Storage.rename(finalP, badP)) {
          LOG_ERR("HQF", "Cannot move the damaged %s aside", finalP);
          return Result::SD_ERROR;
        }
        LOG_ERR("HQF", "%s failed the check; moved to %s and fetched again", finalP, badP);
        facts.finalExists = false;
      }
    }
    if (!facts.finalExists) {
      if (Storage.exists(stagedP)) {
        const Check c = fileMatches(stagedP, spec, hooks, done_, total_);
        if (c == Check::Cancelled || c == Check::Oom) return fromCheck(c);
        facts.stagedMatches = c == Check::Match;
        if (!facts.stagedMatches) Storage.remove(stagedP);
      }
      if (!facts.stagedMatches && Storage.exists(partP)) {
        facts.partSize = fileSize(partP);
        if (facts.partSize == spec.size) {
          // Complete but never verified (power lost between the last byte and the rename).
          const Check c = fileMatches(partP, spec, hooks, done_, total_);
          if (c == Check::Cancelled || c == Check::Oom) return fromCheck(c);
          facts.stagedMatches = c == Check::Match && Storage.rename(partP, stagedP);
          facts.partSize = 0;
        }
        if (facts.partSize >= spec.size || facts.partSize == 0) Storage.remove(partP);
      }
    }
    states_[i] = ZhTwHqFont::classify(facts, spec.size);
    partSizes_[i] = states_[i] == ZhTwHqFont::FileState::Partial ? facts.partSize : 0;
    if (states_[i] == ZhTwHqFont::FileState::Conflict) {
      LOG_ERR("HQF", "%s differs from the package; never overwritten", finalP);
      conflict_ = spec.name;
      return Result::CONFLICT;
    }
    LOG_DBG("HQF", "%s: state %u (part %u)", spec.name, static_cast<unsigned>(states_[i]),
            static_cast<unsigned>(partSizes_[i]));
  }
  inspected_ = true;
  phase_ = Phase::Idle;
  return Result::OK;
}

bool Installer::needsNetwork() const {
  for (size_t i = 0; i < package_.count; ++i) {
    if (ZhTwHqFont::needsNetwork(states_[i])) return true;
  }
  return false;
}

uint64_t Installer::bytesToDownload() const {
  uint64_t sum = 0;
  for (size_t i = 0; i < package_.count; ++i) {
    sum += ZhTwHqFont::bytesStillNeeded(package_.files[i].size, states_[i], partSizes_[i]);
  }
  return sum;
}

Result Installer::checkSpace() const {
  uint64_t totalBytes = 0;
  uint64_t freeBytes = 0;
  const bool ok = Storage.getSpace(totalBytes, freeBytes);
  const uint64_t needed = bytesToDownload();
  switch (ZhTwHqFont::checkSpace(ok, totalBytes, freeBytes, needed)) {
    case ZhTwHqFont::Space::Enough:
      return Result::OK;
    case ZhTwHqFont::Space::Low:
      LOG_ERR("HQF", "Card has %llu bytes free; %llu to download plus %llu reserve",
              static_cast<unsigned long long>(freeBytes), static_cast<unsigned long long>(needed),
              static_cast<unsigned long long>(ZhTwHqFont::SPACE_RESERVE));
      return Result::NO_SPACE;
    case ZhTwHqFont::Space::Unknown:
      break;
  }
  LOG_ERR("HQF", "Card free space unknown; not downloading");
  return Result::SD_ERROR;
}

Result Installer::download(const Hooks& hooks) {
  if (!inspected_) return Result::VERIFY;
  if (!Storage.exists(ZhTwHqFont::STAGING_DIR) && !Storage.mkdir(ZhTwHqFont::STAGING_DIR)) return Result::SD_ERROR;
  uint64_t dlDone = 0;
  uint64_t dlTotal = bytesToDownload();
  for (size_t i = 0; i < package_.count; ++i) {
    if (!ZhTwHqFont::needsNetwork(states_[i])) continue;
    fileIndex_ = i;
    phase_ = Phase::Downloading;
    done_ = dlDone;
    total_ = dlTotal;
    const Result r = downloadOne(i, hooks);
    if (r != Result::OK) return r;
    dlDone = done_;
    dlTotal = total_;  // grows when a refused resume downloads that file's prefix again
  }
  phase_ = Phase::Idle;
  return Result::OK;
}

Result Installer::downloadOne(const size_t index, const Hooks& hooks) {
#if defined(SIMULATOR)
  (void)index;
  (void)hooks;
  LOG_ERR("HQF", "No network in the simulator");
  return Result::NETWORK;
#else
  const auto& spec = package_.files[index];
  char url[ZhTwHqFont::URL_MAX];
  const int urlLen = snprintf(url, sizeof(url), "%s%s", package_.baseUrl, spec.name);
  if (urlLen <= 0 || static_cast<size_t>(urlLen) >= sizeof(url)) return Result::VERIFY;
  char partP[PATH_MAX_LEN];
  char stagedP[PATH_MAX_LEN];
  partPath(spec.name, partP);
  stagedPath(spec.name, stagedP);

  for (int attempt = 0; attempt < 2; ++attempt) {
    const uint32_t offset = partSizes_[index];
    const uint64_t attemptDone = done_;
    HalFile file = Storage.open(partP, offset > 0 ? (O_WRITE | O_CREAT) : (O_WRITE | O_CREAT | O_TRUNC));
    if (!file) return Result::SD_ERROR;
    if (offset > 0 && (file.fileSize() != offset || !file.seek(offset))) {
      file.close();
      return Result::SD_ERROR;
    }
    if (hooks.beforeNetwork) hooks.beforeNetwork(hooks.ctx);
    Sink sink{&file, &hooks, &done_, false};
    int status = 0;
    LOG_INF("HQF", "Fetching %s from %u", spec.name, static_cast<unsigned>(offset));
    const auto r = ota_fetch::getResumable(url, ota_channel::IDENTITY, spec.size, &writeChunk, &sink, &status, nullptr,
                                           offset);
    const bool closed = file.close();
    if (r == ota_fetch::Result::OK) {
      if (!closed) return Result::SD_ERROR;
      break;
    }
    LOG_ERR("HQF", "%s: %s (HTTP %d)", spec.name, ota_fetch::resultName(r), status);
    if (sink.writeFailed) return Result::SD_ERROR;
    if (cancelled(hooks)) {
      partSizes_[index] = fileSize(partP);  // kept for the next run
      return Result::CANCELLED;
    }
    if (ZhTwHqFont::restartAfterRangeRefusal(offset, attempt == 0, fetchEnd(r), status)) {
      LOG_ERR("HQF", "Resume of %s refused; starting it over", spec.name);
      if (!Storage.remove(partP)) {
        partSizes_[index] = fileSize(partP);  // still there: the next run resumes it
        return Result::SD_ERROR;
      }
      partSizes_[index] = 0;
      done_ = attemptDone;       // nothing of this attempt counts
      total_ = total_ + offset;  // the dropped prefix is downloaded again
      continue;
    }
    if (r == ota_fetch::Result::TOO_LARGE) {
      Storage.remove(partP);  // the published file is not the one this firmware expects
      partSizes_[index] = 0;
      return Result::VERIFY;
    }
    partSizes_[index] = fileSize(partP);  // kept: the next run resumes here
    if (partSizes_[index] >= spec.size) {
      Storage.remove(partP);
      partSizes_[index] = 0;
    }
    return r == ota_fetch::Result::OOM ? Result::OOM : Result::NETWORK;
  }

  // Every byte is on the card: read it back before it can be used.
  const uint64_t savedDone = done_;
  const uint64_t savedTotal = total_;
  phase_ = Phase::Verifying;
  const Check c = fileMatches(partP, spec, hooks, done_, total_);
  done_ = savedDone;
  total_ = savedTotal;
  partSizes_[index] = 0;
  if (c == Check::Cancelled || c == Check::Oom) return fromCheck(c);  // complete .part kept, verified next run
  if (c != Check::Match) {
    Storage.remove(partP);
    return Result::VERIFY;
  }
  if (Storage.exists(stagedP)) Storage.remove(stagedP);
  if (!Storage.rename(partP, stagedP)) return Result::SD_ERROR;
  states_[index] = ZhTwHqFont::FileState::Staged;
  return Result::OK;
#endif
}

Result Installer::commit() {
  if (!inspected_) return Result::VERIFY;
  phase_ = Phase::Installing;
  const char* root = familyRoot(package_);
  char dirP[PATH_MAX_LEN];
  snprintf(dirP, sizeof(dirP), "%s/%s", root, package_.family);
  if (!Storage.exists(dirP) && !Storage.mkdir(dirP)) {
    LOG_ERR("HQF", "Cannot create %s", dirP);
    return Result::SD_ERROR;
  }
  char finalP[PATH_MAX_LEN];
  char stagedP[PATH_MAX_LEN];
  for (size_t i = 0; i < package_.count; ++i) {
    fileIndex_ = i;
    if (states_[i] == ZhTwHqFont::FileState::Installed) continue;
    if (states_[i] != ZhTwHqFont::FileState::Staged) return Result::VERIFY;
    const auto& spec = package_.files[i];
    snprintf(finalP, sizeof(finalP), "%s/%s", dirP, spec.name);
    stagedPath(spec.name, stagedP);
    if (Storage.exists(finalP)) {
      conflict_ = spec.name;  // appeared since inspect(): never replaced
      return Result::CONFLICT;
    }
    if (!Storage.rename(stagedP, finalP)) {
      LOG_ERR("HQF", "Cannot move %s to %s", stagedP, finalP);
      return Result::SD_ERROR;
    }
    states_[i] = ZhTwHqFont::FileState::Installed;
  }
  Storage.rmdir(ZhTwHqFont::STAGING_DIR);  // empty now unless something else was left there
  phase_ = Phase::Idle;
  LOG_INF("HQF", "%s installed in %s", package_.family, dirP);
  return Result::OK;
}

}  // namespace zh_tw_hq_font
