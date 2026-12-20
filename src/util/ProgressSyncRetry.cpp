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

uint32_t pendingTag(const State& state) {
  return ProgressSyncSchedule::chainTag(state.uploadPath.c_str(), state.uploadEvent);
}

// The pending upload, after dropping one that can no longer be made (no Wi-Fi or account, or its
// book is not an EPUB on the card) and counting the attempts RTC memory saw for the same chain.
// The open book plays no part: opening a TXT, or nothing, keeps another book's chain. The local
// position itself is never touched here.
ProgressSyncSchedule::Pending pendingUpload() {
  auto& state = APP_STATE.progressSyncRetry;
  state.prune(APP_STATE.openEpubPath, enabledFor(APP_STATE.openEpubPath));
  if (state.uploadPending()) {
    const bool possible = enabledFor(state.uploadPath) != 0 && Storage.exists(state.uploadPath.c_str());
    if (!possible) LOG_INF("SyncRetry", "Pending upload dropped: its book or account is gone");
    state.pruneUpload(possible);
  }
  if (state.uploadPending()) {
    state.uploadAttempts = ProgressSyncSchedule::reconcileAttempts(
        state.uploadAttempts, HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_RETRY), pendingTag(state));
  }
  return {state.uploadPending(), state.uploadAttempts};
}
}  // namespace

void record(Provider provider, const std::string& path, Outcome outcome, const Upload& upload) {
  ProgressSyncReceipt::noteOutcome(provider, outcome);
  const auto before = APP_STATE.progressSyncRetry;
  APP_STATE.progressSyncRetry.observe(provider, path, outcome);
  if (provider == Provider::BookOrbit) {
    APP_STATE.progressSyncRetry.observeUpload(path, outcome, upload);
    const auto& after = APP_STATE.progressSyncRetry;
    if (after.uploadPath != before.uploadPath || after.uploadEvent != before.uploadEvent) {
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
  const uint64_t delay = ProgressSyncSchedule::sleepDelayMicros(mode, SETTINGS.periodicSyncInterval, providers, pending);
  // A Smart chain is remembered in RTC memory even when no timer is armed for it (exhausted), so a
  // later wake that cannot read the card, or a stale card copy, never starts it over.
  const bool smartChain = mode == ProgressSyncSchedule::Smart && pending.upload;
  HalPowerManager::setRetainedWord(
      ProgressSyncSchedule::RTC_RETRY,
      smartChain ? ProgressSyncSchedule::encodeRetry(pendingTag(APP_STATE.progressSyncRetry), pending.attempts,
                                                     /*retryArmed=*/delay != 0)
                 : 0);
  return delay;
}

std::string timerWakeTarget() {
  using ProgressSyncSchedule::TimerWork;
  auto& state = APP_STATE.progressSyncRetry;
  const auto before = state;
  const auto pending = pendingUpload();
  const std::string target = pending.upload ? state.uploadPath : APP_STATE.openEpubPath;
  const auto work = ProgressSyncSchedule::timerWork(SETTINGS.readingSyncMode, enabledFor(target), pending);
  if (work == TimerWork::PendingUpload) {
    // This wake is an attempt, counted before any network: on the card, and in RTC memory in case
    // the card write or the rest of the wake fails.
    state.consumeAttempt(ProgressSyncSchedule::MAX_RETRY_ATTEMPTS);
    if (SETTINGS.readingSyncMode == ProgressSyncSchedule::Smart) {
      HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_RETRY,
                                       ProgressSyncSchedule::encodeRetry(pendingTag(state), state.uploadAttempts,
                                                                         /*retryArmed=*/false));
    }
  }
  persistIfChanged(before);
  if (work == TimerWork::None) {
    LOG_INF("SyncRetry", "Timer wake has nothing to do in this mode; back to sleep");
    return {};
  }
  return target;
}

void absorbRetainedAttempts() {
  const auto before = APP_STATE.progressSyncRetry;
  pendingUpload();
  persistIfChanged(before);
}
}  // namespace ProgressSyncRetry
