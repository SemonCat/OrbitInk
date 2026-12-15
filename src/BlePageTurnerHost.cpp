#include "BlePageTurnerHost.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <Logging.h>
#include <PersistableStore.h>
#include <WiFi.h>

#include <cstdio>
#include <cstring>
#include <iterator>

#include "MappedInputManager.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"

#if defined(FREEINK_CAP_BLE_HID_HOST) && FREEINK_CAP_BLE_HID_HOST && !defined(SIMULATOR)
#include <esp_heap_caps.h>
#include <nvs.h>
#define PAGETURNER_DEVICE 1
#else
#define PAGETURNER_DEVICE 0
#endif

extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;
extern ActivityManager activityManager;

namespace {

constexpr const char* CONFIG_PATH = "/.crosspoint/ble-page-turner.json";
constexpr const char* NVS_NAMESPACE = "orbitink";
constexpr const char* NVS_KEEP_KEY = "ble_keep";

bleturner::Config pageTurnerConfig;

#if PAGETURNER_DEVICE
// The boot-time decision, read once from NVS. Arduino's initArduino() initializes NVS and then
// asks btInUse() whether to keep the BT controller memory (about 36 KB on these chips) or hand it
// to the heap for good. Linking NimBLE would otherwise keep it on every boot, page turner on or
// off; here it is kept only while the user has the page turner enabled.
int8_t reservedDecision = -1;

bool readKeepFlag() {
  nvs_handle_t handle;
  uint8_t value = 0;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
    if (nvs_get_u8(handle, NVS_KEEP_KEY, &value) != ESP_OK) value = 0;
    nvs_close(handle);
  }
  return value != 0;
}

bool writeKeepFlag(const bool keep) {
  nvs_handle_t handle;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
  const bool ok = nvs_set_u8(handle, NVS_KEEP_KEY, keep ? 1 : 0) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}
#endif

bleturner::Heap internalHeap() {
#if PAGETURNER_DEVICE
  return {heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
          heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)};
#else
  return {ESP.getFreeHeap(), ESP.getMaxAllocHeap()};
#endif
}

// Only TRIES the render lock: a page render in flight keeps its fonts, the start waits a pass.
bool releaseCaches() {
  RenderLock lock(false);
  if (!lock.locked()) return false;
  if (auto* fcm = renderer.getFontCacheManager()) fcm->forceReleaseTransientCaches();
  return true;
}

void deliver(const bleturner::Action action) {
  // The ordinary input path: the next activity loop sees a page-turn key press and release, as
  // from the side keys, and the reader turns (and records) the page exactly as it does for them.
  if (action == bleturner::Action::NextPage) mappedInputManager.injectRemotePageTurn(true);
  if (action == bleturner::Action::PrevPage) mappedInputManager.injectRemotePageTurn(false);
}

void logLine(const bool error, const char* format, va_list args) {
  char line[160];
  vsnprintf(line, sizeof(line), format, args);
  const size_t n = strlen(line);
  if (n > 0 && line[n - 1] == '\n') line[n - 1] = '\0';
  if (error) {
    LOG_ERR("BLE", "%s", line);
  } else {
    LOG_INF("BLE", "%s", line);
  }
}

bool wifiOn() { return WiFi.getMode() != WIFI_MODE_NULL; }

const bleturner::Host kHost{internalHeap, releaseCaches, deliver, logLine, wifiOn};

void copyField(char* dest, const char* src, const size_t size) {
  strncpy(dest, src != nullptr ? src : "", size - 1);
  dest[size - 1] = '\0';
}

}  // namespace

#if PAGETURNER_DEVICE
// Strong override of the framework's weak btInUse() (esp32-hal-bt.c). Runs inside initArduino(),
// before setup(), with NVS already initialized.
extern "C" bool btInUse(void) {
  if (reservedDecision < 0) reservedDecision = readKeepFlag() ? 1 : 0;
  return reservedDecision == 1;
}
#endif

namespace pageturner {

bleturner::Config& config() { return pageTurnerConfig; }

bool memoryReservedThisBoot() {
#if PAGETURNER_DEVICE
  return btInUse();
#else
  return false;
#endif
}

bool saveConfig() {
  JsonDocument doc;
  doc["enabled"] = pageTurnerConfig.enabled;
  doc["peerAddr"] = pageTurnerConfig.peerAddr;
  doc["peerName"] = pageTurnerConfig.peerName;
  doc["prevKeyUsage"] = pageTurnerConfig.prevKeyUsage;
  doc["nextKeyUsage"] = pageTurnerConfig.nextKeyUsage;
  // Remotes paired here before the chosen one (most recent first). Older files have none: then
  // only the chosen remote is known, exactly as before.
  JsonArray known = doc["knownAddr"].to<JsonArray>();
  for (const auto& addr : pageTurnerConfig.knownAddr) {
    if (addr[0] != '\0') known.add(addr);
  }
  return PersistableStoreBase::writeDocToFile(CONFIG_PATH, doc);
}

bool setEnabled(const bool enabled) {
  // Radio down before any flash write: the X3 controller runs from flash (CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY).
  if (!enabled) bleturner::switchOff();
  pageTurnerConfig.enabled = enabled ? 1 : 0;
  saveConfig();
#if PAGETURNER_DEVICE
  if (!writeKeepFlag(enabled)) LOG_ERR("BLE", "Could not record the boot-time memory decision");
#endif
  return !enabled || memoryReservedThisBoot();
}

void begin() {
  JsonDocument doc;
  if (PersistableStoreBase::readDocFromFile(CONFIG_PATH, doc)) {
    pageTurnerConfig.enabled = (doc["enabled"] | uint8_t{0}) ? 1 : 0;
    copyField(pageTurnerConfig.peerAddr, doc["peerAddr"] | "", sizeof(pageTurnerConfig.peerAddr));
    copyField(pageTurnerConfig.peerName, doc["peerName"] | "", sizeof(pageTurnerConfig.peerName));
    pageTurnerConfig.prevKeyUsage = doc["prevKeyUsage"] | uint8_t{0};
    pageTurnerConfig.nextKeyUsage = doc["nextKeyUsage"] | uint8_t{0};
    size_t n = 0;
    for (JsonVariantConst addr : doc["knownAddr"].as<JsonArrayConst>()) {
      const char* text = addr.as<const char*>();
      // Only well-formed "AA:BB:CC:DD:EE:FF" addresses; anything else is ignored, never trusted.
      if (n >= std::size(pageTurnerConfig.knownAddr) || !bleturner::wellFormedAddr(text)) continue;
      copyField(pageTurnerConfig.knownAddr[n++], text, sizeof(pageTurnerConfig.knownAddr[0]));
    }
  }
#if PAGETURNER_DEVICE
  // Keep the NVS decision in step with the saved setting (a reflash erases NVS, a card swap
  // brings another setting): the next boot then reserves, or releases, accordingly.
  if ((pageTurnerConfig.enabled != 0) != readKeepFlag()) writeKeepFlag(pageTurnerConfig.enabled != 0);
#endif
  bleturner::begin(kHost, pageTurnerConfig, memoryReservedThisBoot());
  LOG_INF("BLE", "Page turner %s, controller memory %s this boot", pageTurnerConfig.enabled ? "on" : "off",
          memoryReservedThisBoot() ? "reserved" : "released");
}

bool tick() {
  bleturner::Scene scene;
  scene.where = activityManager.isForegroundReader() ? bleturner::Where::Reader : bleturner::Where::Elsewhere;
  scene.visit = activityManager.readerVisit();
  scene.pageShown = activityManager.readerPageShown();
  scene.bookIndexing = activityManager.readerBuildingLayout();
  scene.storageBusy = false;
  scene.wifiOn = wifiOn();
  scene.nowMs = millis();
  return bleturner::tick(scene);
}

bool prepareForWifi() { return bleturner::beforeWifi(3000); }

void prepareForWifiAsync() { bleturner::requestStopForWifi(); }

void beforeSleep() {
  if (!bleturner::beforeSleep(2000)) LOG_ERR("BLE", "Radio did not stop before sleep");
}

bool holdsCpu() { return bleturner::holdsCpu(); }

}  // namespace pageturner
