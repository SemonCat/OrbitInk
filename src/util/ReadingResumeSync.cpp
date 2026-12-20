#include "ReadingResumeSync.h"

#include <Arduino.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>

#include "BlePageTurnerHost.h"
#include "LowBatteryGuard.h"
#include "MappedInputManager.h"
#include "ProgressSyncNetwork.h"
#include "ProgressSyncReceipt.h"
#include "ProgressSyncSchedule.h"
#include "activities/Activity.h"
#include "activities/reader/ReaderUtils.h"

extern MappedInputManager mappedInputManager;

namespace ReadingResumeSync {
namespace {
Gate gate;

// The press that stopped the compare was consumed by its poll: a page turn goes back to the reader.
void handBackPageTurn() {
  const auto turn = ReaderUtils::detectPageTurn(mappedInputManager);
  if (turn.next || turn.prev) mappedInputManager.injectRemotePageTurn(turn.next);
}
}  // namespace

void arm(const std::string& path) {
  gate.arm(path, static_cast<uint32_t>(millis()));
  LOG_INF("BOResume", "Long sleep: BookOrbit compare armed for after the first page");
}

void noteInput() {
  if (!gate.armed()) return;
  gate.cancel();
  LOG_INF("BOResume", "Input before the compare: skipped for this wake");
}

bool armed() { return gate.armed(); }

bool due(const std::string& path, const bool readerReady) {
  if (!gate.due(path, static_cast<uint32_t>(millis()), readerReady)) return false;
  // Never stop a connected page turner for a background compare, and never start the radio when
  // a batch would refuse it anyway (no Wi-Fi, no account, low battery).
  if (pageturner::holdsCpu() || !ProgressSyncNetwork::available()) {
    LOG_INF("BOResume", "Compare not started: %s", pageturner::holdsCpu() ? "Bluetooth radio in use" : "no network");
    gate.cancel();
    return false;
  }
  // Fresh battery check for this background work (X4C: read-only CW2017 voltage), once.
  if (!LowBatteryGuard::backgroundAllowed()) {
    LOG_INF("BOResume", "Compare not started: battery low or unknown");
    gate.cancel();
    return false;
  }
  return true;
}

uint64_t bookIdentity(const std::string& path) {
  if (path.empty()) return 0;
  HalFile file = Storage.open(path.c_str());
  if (!file.isOpen()) return 0;
  const uint64_t size = file.fileSize64();
  file.close();
  return ProgressSyncSchedule::bookIdentity(path.c_str(), size);
}

BookOrbitAutoSync::ResumeResult run(const std::string& path, GfxRenderer& renderer) {
  gate.cancel();
  BookOrbitAutoSync::ResumeResult result;
  // One receipt line per compare, started or refused (ProgressSyncReceipt.h): no path, no account.
  ProgressSyncReceipt::begin(ProgressSyncReceipt::Trigger::Resume);
  // The reader stays alive (book, section, framebuffer): release what can be released, then decide
  // on the heap that is left, before the radio. Each request still has its own TLS gate.
  if (auto* fcm = renderer.getFontCacheManager()) fcm->forceReleaseTransientCaches();
  const uint32_t freeHeap = ESP.getFreeHeap();
  const uint32_t largestBlock = ESP.getMaxAllocHeap();
  if (!heapAllowsCompare(freeHeap, largestBlock)) {
    LOG_INF("BOResume", "Compare not started: %u bytes free, %u largest (need %u, %u) with the reader open",
            static_cast<unsigned>(freeHeap), static_cast<unsigned>(largestBlock),
            static_cast<unsigned>(MIN_FREE_HEAP_BEFORE_WIFI), static_cast<unsigned>(MIN_LARGEST_BLOCK_BEFORE_WIFI));
    ProgressSyncReceipt::commit(0);
    result.refused = true;
    return result;
  }
  // The pre-radio figures, for calibrating the gate on a device (the receipt samples heap at its
  // commit, after the radio is down; see docs/reading-sync-modes.md).
  LOG_INF("BOResume", "Comparing with BookOrbit after the resume: %u bytes free, %u largest before Wi-Fi",
          static_cast<unsigned>(freeHeap), static_cast<unsigned>(largestBlock));
  ProgressSyncNetwork::setInterruptObserver(handBackPageTurn);
  {
    // Normal CPU speed for TLS: the reader's idle loop may have dropped to the low-power clock.
    HalPowerManager::Lock powerLock;
    // No renderer: the Batch must not apply a remote under the open reader.
    ProgressSyncNetwork::Batch batch(path, nullptr);
    result = BookOrbitAutoSync::syncOnResume(path, renderer);
    // Input is polled only where the code can poll: the Wi-Fi association wait, before each request
    // and while a response is read. The TCP connect, the TLS handshake and the request write poll
    // nothing (SDK SecureHttpClient/SecureClient), and InputManager keeps no latch, so a press is
    // seen here only if the button is still down (or its edge is still pending) now. A tap that
    // begins and ends inside such a step leaves no trace and cannot be detected.
    if (!result.interrupted && ProgressSyncNetwork::inputInterrupted()) result.interrupted = true;
  }
  // The Batch has stopped the radio. A press still observable now (held, or its edge pending) is seen
  // here, still with the observer set (a page turn is handed back once), before the reader adopts.
  if (!result.interrupted && ProgressSyncNetwork::inputInterrupted()) result.interrupted = true;
  ProgressSyncNetwork::setInterruptObserver(nullptr);
  ProgressSyncReceipt::commit(0);
  LOG_INF("BOResume", "Compare done: %s%s", result.interrupted ? "stopped by input" : "finished",
          result.remoteStaged ? ", BookOrbit position staged" : "");
  return result;
}

}  // namespace ReadingResumeSync
