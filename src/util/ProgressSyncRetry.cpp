#include "ProgressSyncRetry.h"

#include <BookOrbitCredentialStore.h>
#include <FsHelpers.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <WifiCredentialStore.h>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "ProgressSyncReceipt.h"
#include "ProgressSyncSchedule.h"

namespace ProgressSyncRetry {
namespace {
// Set by timerWakeTarget() for the one transaction of a timer wake that retries an upload.
bool timerRetry = false;

bool sameState(const State& a, const State& b) {
  return a.providers == b.providers && a.path == b.path && a.uploadPath == b.uploadPath &&
         a.uploadEvent == b.uploadEvent && a.uploadAttempts == b.uploadAttempts;
}

void persistIfChanged(const State& before) {
  if (sameState(before, APP_STATE.progressSyncRetry)) return;
  if (!APP_STATE.saveToFile()) LOG_ERR("SyncRetry", "Could not persist progress retry state");
}

uint8_t enabledFor(const std::string& book) {
  return ProgressSyncSchedule::enabledProviders(WIFI_STORE.getCredentialCount() != 0,
                                                FsHelpers::hasEpubExtension(book), BOOKORBIT_STORE.hasCredentials());
}

// The pending upload, after dropping one that can no longer be made (no Wi-Fi or account, or its
// book is gone from the card). Its local position is never touched here.
ProgressSyncSchedule::Pending pendingUpload() {
  auto& state = APP_STATE.progressSyncRetry;
  state.prune(APP_STATE.openEpubPath, enabledFor(APP_STATE.openEpubPath));
  if (state.uploadPending() && (enabledFor(state.uploadPath) == 0 || !Storage.exists(state.uploadPath.c_str()))) {
    LOG_INF("SyncRetry", "Pending upload dropped: its book or account is gone");
    state.clearUpload();
  }
  return {state.uploadPending(), state.uploadAttempts};
}
}  // namespace

void record(Provider provider, const std::string& path, Outcome outcome, const Upload& upload) {
  ProgressSyncReceipt::noteOutcome(provider, outcome);
  const auto before = APP_STATE.progressSyncRetry;
  APP_STATE.progressSyncRetry.observe(provider, path, outcome);
  if (provider == Provider::BookOrbit) {
    Upload counted = upload;
    counted.timer = timerRetry && path == before.uploadPath;
    APP_STATE.progressSyncRetry.observeUpload(path, outcome, counted, ProgressSyncSchedule::MAX_RETRY_ATTEMPTS);
    const auto& after = APP_STATE.progressSyncRetry;
    if (after.uploadPath != before.uploadPath || after.uploadAttempts != before.uploadAttempts) {
      LOG_INF("SyncRetry", "Pending upload: %s, %u timer attempt(s)", after.uploadPending() ? "yes" : "no",
              static_cast<unsigned>(after.uploadAttempts));
    }
  }
  persistIfChanged(before);
}

void confirm(Provider provider, const std::string& path) {
  // A manual/open transaction for another book must not cancel pending work.
  if (APP_STATE.progressSyncRetry.path == path || APP_STATE.progressSyncRetry.uploadPath == path) {
    record(provider, path, Outcome::Confirmed);
  }
}

uint64_t sleepDelayMicros() {
  const auto before = APP_STATE.progressSyncRetry;
  const auto pending = pendingUpload();
  persistIfChanged(before);
  const uint8_t mode = SETTINGS.readingSyncMode;
  // The timer wake syncs the pending book, or the open one for the Aggressive cadence.
  const std::string& target =
      pending.upload ? APP_STATE.progressSyncRetry.uploadPath : APP_STATE.openEpubPath;
  const uint8_t providers = enabledFor(target);
  HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_RETRY,
                                   ProgressSyncSchedule::armedRetry(mode, providers, pending));
  return ProgressSyncSchedule::sleepDelayMicros(mode, SETTINGS.periodicSyncInterval, providers, pending);
}

std::string timerWakeTarget(const uint8_t retainedRetry) {
  using ProgressSyncSchedule::TimerWork;
  auto& state = APP_STATE.progressSyncRetry;
  const auto before = state;
  auto pending = pendingUpload();
  if (pending.upload) {
    state.uploadAttempts = ProgressSyncSchedule::reconcileAttempts(state.uploadAttempts, retainedRetry);
    pending.attempts = state.uploadAttempts;
  }
  persistIfChanged(before);
  const std::string target = pending.upload ? state.uploadPath : APP_STATE.openEpubPath;
  const auto work = ProgressSyncSchedule::timerWork(SETTINGS.readingSyncMode, enabledFor(target), pending);
  timerRetry = work == TimerWork::PendingUpload;
  if (work == TimerWork::None) {
    LOG_INF("SyncRetry", "Timer wake has nothing to do in this mode; back to sleep");
    return {};
  }
  return target;
}

bool timerRetryActive() { return timerRetry; }
}  // namespace ProgressSyncRetry
