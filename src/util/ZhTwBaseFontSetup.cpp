#include "ZhTwBaseFontSetup.h"

#include <EmbeddedFontAsset.h>
#include <EmbeddedFontSdAsset.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <mbedtls/sha256.h>

#include <cstdio>
#include <cstring>

#if !defined(SIMULATOR)
#include <esp_ota_ops.h>
#include <esp_partition.h>
#endif

#include "CrossPointSettings.h"
#include "util/TaskWatchdog.h"
#include "util/ZhTwHqFontInstaller.h"

namespace zh_tw_base_font {

namespace {
constexpr size_t CHUNK = 4096;

embedded_font::SdAsset& sdAsset() {
  static embedded_font::SdAsset asset;
  return asset;
}

// Size and FAT modification stamp of the copy on the card; false when it cannot be opened.
bool stampOf(uint32_t& size, uint16_t& fatDate, uint16_t& fatTime) {
  HalFile f;
  if (!Storage.openFileForRead("BASEF", ZhTwBaseFont::PATH, f)) return false;
  size = static_cast<uint32_t>(f.fileSize());
  fatDate = 0;
  fatTime = 0;
  f.getModifyTime(fatDate, fatTime);
  f.close();
  return true;
}

bool markerSaysVerified() {
  uint32_t size = 0;
  uint16_t date = 0, time = 0;
  if (!stampOf(size, date, time)) return false;
  char text[ZhTwBaseFont::MARKER_MAX] = {};
  const size_t n = Storage.readFileToBuffer(ZhTwBaseFont::MARKER_PATH, text, sizeof(text), sizeof(text) - 1);
  return ZhTwBaseFont::markerMatches(text, n, size, date, time);
}

void attach() {
  const embedded_font::Asset* subset = embedded_font::linkedAsset();
  const auto status = sdAsset().open(ZhTwBaseFont::PATH, ZhTwBaseFont::SIZE, ZhTwBaseFont::CONTENT_HASH, subset);
  if (status != embedded_font::SdAsset::Status::Ok) {
    LOG_ERR("BASEF", "Basic Chinese font not attached (%s); book text waits for it",
            embedded_font::statusName(status));
    return;
  }
  embedded_font::attachAsset(&sdAsset().asset());
  LOG_INF("BASEF", "Basic Chinese font attached from the card");
}

#if !defined(SIMULATOR)
// ---- Recovery from the previous app slot (read only) ---------------------------------------------

bool flashSha256Matches(const esp_partition_t* part, const uint32_t at, uint8_t* buf) {
  uint8_t want[32];
  if (!ZhTwHqFont::parseSha256(ZhTwBaseFont::SHA256, want)) return false;
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, /*is224=*/0);
  bool ok = true;
  for (uint32_t done = 0; done < ZhTwBaseFont::SIZE && ok;) {
    resetTaskWatchdogIfSubscribed();
    yield();  // the render task and the idle task run between chunks
    const uint32_t n = ZhTwBaseFont::SIZE - done < CHUNK ? ZhTwBaseFont::SIZE - done : CHUNK;
    ok = esp_partition_read(part, at + done, buf, n) == ESP_OK;
    if (ok) mbedtls_sha256_update(&ctx, buf, n);
    done += n;
  }
  uint8_t digest[32];
  mbedtls_sha256_finish(&ctx, digest);
  mbedtls_sha256_free(&ctx);
  return ok && std::memcmp(digest, want, sizeof(digest)) == 0;
}

bool headerAt(const esp_partition_t* part, const uint32_t at) {
  if (at > part->size || part->size - at < ZhTwBaseFont::SIZE) return false;
  uint8_t header[ZhTwBaseFont::HEADER_BYTES];
  return esp_partition_read(part, at, header, sizeof(header)) == ESP_OK && ZhTwBaseFont::isBaseHeader(header);
}

// The known offsets first, then every aligned position of the slot (bounded by its size).
bool locate(const esp_partition_t* part, uint8_t* buf, uint32_t& at) {
  for (const uint32_t known : ZhTwBaseFont::KNOWN_IMAGE_OFFSETS) {
    if (headerAt(part, known)) {
      at = known;
      return true;
    }
  }
  for (uint32_t pos = 0; pos < part->size && part->size - pos >= ZhTwBaseFont::SIZE; pos += CHUNK) {
    resetTaskWatchdogIfSubscribed();
    yield();
    const uint32_t n = part->size - pos < CHUNK ? part->size - pos : CHUNK;
    if (esp_partition_read(part, pos, buf, n) != ESP_OK) return false;
    for (size_t i = ZhTwBaseFont::nextMagic(buf, n, 0); i < n; i = ZhTwBaseFont::nextMagic(buf, n, i + 1)) {
      if (headerAt(part, pos + static_cast<uint32_t>(i))) {
        at = pos + static_cast<uint32_t>(i);
        return true;
      }
    }
  }
  return false;
}

// Streams the verified flash bytes into the installer's staging file; the installer then checks it
// again from the card and moves it into place, exactly as after a download.
bool copyToStaging(const esp_partition_t* part, const uint32_t at, uint8_t* buf) {
  uint64_t total = 0, freeBytes = 0;
  const bool spaceOk = Storage.getSpace(total, freeBytes);
  if (ZhTwHqFont::checkSpace(spaceOk, total, freeBytes, ZhTwBaseFont::SIZE) != ZhTwHqFont::Space::Enough) {
    LOG_ERR("BASEF", "Recovery skipped: not enough free space on the card");
    return false;
  }
  if (!Storage.exists(ZhTwHqFont::STAGING_DIR) && !Storage.mkdir(ZhTwHqFont::STAGING_DIR)) return false;
  char partP[160];
  snprintf(partP, sizeof(partP), "%s/%s.part", ZhTwHqFont::STAGING_DIR, ZhTwBaseFont::FILE_NAME);
  HalFile file = Storage.open(partP, O_WRITE | O_CREAT | O_TRUNC);
  if (!file) return false;
  bool ok = true;
  for (uint32_t done = 0; done < ZhTwBaseFont::SIZE && ok;) {
    resetTaskWatchdogIfSubscribed();
    yield();
    const uint32_t n = ZhTwBaseFont::SIZE - done < CHUNK ? ZhTwBaseFont::SIZE - done : CHUNK;
    ok = esp_partition_read(part, at + done, buf, n) == ESP_OK && file.write(buf, n) == n;
    done += n;
  }
  ok = file.close() && ok;
  if (!ok) {
    Storage.remove(partP);
    LOG_ERR("BASEF", "Recovery copy to the card failed");
  }
  return ok;
}

ZhTwBaseFont::RecoveryOutcome recoverFromPreviousApp() {
  using ZhTwBaseFont::RecoveryOutcome;
  auto buf = makeUniqueNoThrow<uint8_t[]>(CHUNK);
  if (!buf) return RecoveryOutcome::Retry;  // no memory this boot: the source was not even looked at
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  const esp_partition_t* source = nullptr;
  uint32_t at = 0;
  for (; it != nullptr; it = esp_partition_next(it)) {
    const esp_partition_t* part = esp_partition_get(it);
    if (part == nullptr || (running != nullptr && part->address == running->address)) continue;
    if (!locate(part, buf.get(), at)) continue;
    LOG_INF("BASEF", "Found the font asset in %s at %u", part->label, static_cast<unsigned>(at));
    if (!flashSha256Matches(part, at, buf.get())) {
      LOG_ERR("BASEF", "Asset in %s does not match the pinned SHA-256", part->label);
      continue;
    }
    source = part;
    break;
  }
  if (it != nullptr) esp_partition_iterator_release(it);
  if (source == nullptr) return RecoveryOutcome::NoSource;
  // From here the source is valid: every failure is the card's, and the next boot tries again.
  if (!copyToStaging(source, at, buf.get())) return RecoveryOutcome::Retry;
  buf.reset();
  zh_tw_hq_font::Installer installer(ZhTwBaseFont::PACKAGE);
  const auto r = installer.inspect(zh_tw_hq_font::Installer::Hooks{});
  const auto c = r == zh_tw_hq_font::Result::OK ? installer.commit() : r;
  if (c != zh_tw_hq_font::Result::OK) {
    LOG_ERR("BASEF", "Recovered copy not installed: %s", zh_tw_hq_font::resultName(c));
    return RecoveryOutcome::Retry;
  }
  rememberVerified();
  LOG_INF("BASEF", "Basic Chinese font recovered from the previous firmware");
  return RecoveryOutcome::Recovered;
}
#endif
}  // namespace

bool fontAvailable() { return embedded_font::readerAsset() != nullptr; }

void rememberVerified() {
  uint32_t size = 0;
  uint16_t date = 0, time = 0;
  if (!stampOf(size, date, time)) return;
  char text[ZhTwBaseFont::MARKER_MAX];
  const int n = ZhTwBaseFont::formatMarker(text, sizeof(text), size, date, time);
  if (n <= 0 || static_cast<size_t>(n) >= sizeof(text)) return;
  HalFile f;
  if (!Storage.openFileForWrite("BASEF", ZhTwBaseFont::MARKER_PATH, f)) return;
  f.write(reinterpret_cast<const uint8_t*>(text), static_cast<size_t>(n));
  f.close();
}

namespace {
// The copy at ZhTwBaseFont::PATH passed its check (the marker, else a full SHA-256 now).
bool copyUsable() {
  if (!Storage.exists(ZhTwBaseFont::PATH)) return false;
  if (markerSaysVerified()) return true;
  LOG_INF("BASEF", "Checking %s", ZhTwBaseFont::PATH);
  if (!zh_tw_hq_font::verifyFile(ZhTwBaseFont::PATH, ZhTwBaseFont::FILES[0])) {
    Storage.remove(ZhTwBaseFont::MARKER_PATH);
    LOG_ERR("BASEF", "%s is incomplete or damaged; not used", ZhTwBaseFont::PATH);
    return false;
  }
  rememberVerified();
  return true;
}
}  // namespace

void rememberPromptDeclined() {
  if (SETTINGS.zhTwBaseFontPromptDeclined != 0) return;
  SETTINGS.zhTwBaseFontPromptDeclined = 1;
  SETTINGS.saveToFile();
}

void prepareAtBoot() {
  // No card (the SD error screen boots fonts too): nothing to recover into or attach.
  if (!embedded_font::needsSdFont() || embedded_font::attachedAsset() != nullptr || !Storage.ready()) return;
  bool usable = copyUsable();
  if (ZhTwBaseFont::shouldAttemptRecovery(true, usable, SETTINGS.zhTwBaseFontRecoveryDone != 0)) {
    SETTINGS.zhTwBaseFontRecoveryDone = 1;  // before the attempt: a crash in it never repeats it
    SETTINGS.saveToFile();
#if !defined(SIMULATOR)
    const auto outcome = recoverFromPreviousApp();
#else
    const auto outcome = ZhTwBaseFont::RecoveryOutcome::NoSource;  // no app slots on a host
#endif
    if (!ZhTwBaseFont::recoveryDoneAfter(outcome)) {
      SETTINGS.zhTwBaseFontRecoveryDone = 0;  // the slot still holds it: the next boot tries again
      SETTINGS.saveToFile();
    }
    // Only an installed copy is used, checked again like any other (verify before use).
    if (outcome == ZhTwBaseFont::RecoveryOutcome::Recovered) usable = copyUsable();
  }
  if (!usable) {
    LOG_INF("BASEF", "No usable basic Chinese font on the card; the UI uses the built-in subset");
    return;
  }
  attach();
  // Attached once: a font that later goes missing is prompted for again.
  if (embedded_font::attachedAsset() != nullptr && SETTINGS.zhTwBaseFontPromptDeclined != 0) {
    SETTINGS.zhTwBaseFontPromptDeclined = 0;
    SETTINGS.saveToFile();
  }
}

}  // namespace zh_tw_base_font
