#include "ReadingResumeSync.h"

#include <Arduino.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>

#include "BlePageTurnerHost.h"
#include "LowBatteryGuard.h"
#include "MappedInputManager.h"
#include "ProgressSyncNetwork.h"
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
  LOG_INF("BOResume", "Comparing with BookOrbit after the resume");
  ProgressSyncNetwork::setInterruptObserver(handBackPageTurn);
  BookOrbitAutoSync::ResumeResult result;
  {
    // Normal CPU speed for TLS: the reader's idle loop may have dropped to the low-power clock.
    HalPowerManager::Lock powerLock;
    // No renderer: the Batch must not apply a remote under the open reader.
    ProgressSyncNetwork::Batch batch(path, nullptr);
    result = BookOrbitAutoSync::syncOnResume(path, renderer);
    // A request that blocked (TLS read, the simulator's bridge) polled nothing meanwhile: a press
    // made during it is seen here, before the reader could move under the reader's fingers.
    if (!result.interrupted && ProgressSyncNetwork::inputInterrupted()) result.interrupted = true;
  }
  ProgressSyncNetwork::setInterruptObserver(nullptr);
  LOG_INF("BOResume", "Compare done: %s%s", result.interrupted ? "stopped by input" : "finished",
          result.remoteStaged ? ", BookOrbit position staged" : "");
  return result;
}

}  // namespace ReadingResumeSync
