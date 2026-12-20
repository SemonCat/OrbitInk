#include "ProgressSyncNetwork.h"

#include "BlePageTurnerHost.h"

#include <HalGPIO.h>
#include <BookOrbitCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <Logging.h>
#include <WiFi.h>

#include <optional>
#include <utility>

#include "LowBatteryGuard.h"
#include "ProgressSyncDeferred.h"
#include "ProgressSyncReceipt.h"
#include "WifiCredentialStore.h"

namespace ProgressSyncNetwork {
namespace {
unsigned depth = 0;
bool attempted = false;
unsigned long budgetMs = CONNECT_BUDGET_MS;
std::string identityPath;
std::string identity;
bool wasInterrupted = false;
InterruptObserver interruptObserver = nullptr;

void stop() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}
}  // namespace

Batch::Batch(std::string bookPath, GfxRenderer* gfx, unsigned long connectBudgetMs)
    : path(std::move(bookPath)), renderer(gfx) {
  if (depth++ == 0) {
    attempted = false;
    wasInterrupted = false;
    budgetMs = connectBudgetMs;
    identityPath = path;
    identity.clear();
  }
}

Batch::~Batch() {
  if (depth > 1) {
    --depth;
    return;
  }
  if (attempted) {
    stop();
    LowBatteryGuard::pollSoon();  // a sync can pull a low cell under SYSDWN: re-check now
  }
  attempted = false;
  // No provider transport survives its call, and the radio is off before mapping.
  if (renderer) ProgressSyncDeferred::applyForBook(path, *renderer);
  depth = 0;
  budgetMs = CONNECT_BUDGET_MS;
  identityPath.clear();
  identity.clear();
}

bool active() { return depth != 0; }

bool inputInterrupted() {
  gpio.update();
  if (!gpio.wasAnyPressed()) return false;
  if (!wasInterrupted && interruptObserver) interruptObserver();
  wasInterrupted = true;
  return true;
}

bool interrupted() { return wasInterrupted; }

void setInterruptObserver(const InterruptObserver observer) { interruptObserver = observer; }

bool available() {
  return WIFI_STORE.getCredentialCount() > 0 && BOOKORBIT_STORE.hasCredentials() &&
         LowBatteryGuard::unattendedAllowed();
}

std::string binaryDocument(const std::string& path) {
  if (!active() || path != identityPath) return KOReaderDocumentId::calculateForStats(path);
  if (identity.empty()) identity = KOReaderDocumentId::calculateForStats(path);
  return identity;
}

bool connect() {
  // The one radio entry for automatic batches (open/close/sleep/timer) and manual
  // sync: TDA, SYSDWN, FD or an untrusted gauge refuses a batch before the radio
  // starts, without a retry; Critical refuses manual sync too.
  if (active() ? !LowBatteryGuard::unattendedAllowed() : LowBatteryGuard::critical()) return false;
  if (active() && attempted) return WiFi.status() == WL_CONNECTED;
  if (active()) attempted = true;
  if (WIFI_STORE.getCredentialCount() == 0) return false;
  std::optional<WifiCredential> credential;
  const auto ssid = WIFI_STORE.getLastConnectedSsid();
  if (!ssid.empty()) credential = WIFI_STORE.findCredential(ssid);
  if (!credential) credential = WIFI_STORE.getCredentialAt(0);
  if (!credential) return false;

  // The Bluetooth page turner and Wi-Fi never run together; a radio that cannot stop in time
  // defers this sync rather than sharing the antenna and the heap.
  if (!pageturner::prepareForWifi()) {
    LOG_ERR("SYNC", "Bluetooth radio did not stop; sync deferred");
    return false;
  }
  WiFi.mode(WIFI_STA);
  if (credential->password.empty()) {
    WiFi.begin(credential->ssid.c_str());
  } else {
    WiFi.begin(credential->ssid.c_str(), credential->password.c_str());
  }
  const unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - start >= budgetMs || inputInterrupted()) {
      ProgressSyncReceipt::noteWifi(false, millis() - start);
      return false;
    }
    delay(50);
  }
  ProgressSyncReceipt::noteWifi(true, millis() - start);
  return true;
}

void disconnect() {
  if (!active()) stop();
}
}  // namespace ProgressSyncNetwork
