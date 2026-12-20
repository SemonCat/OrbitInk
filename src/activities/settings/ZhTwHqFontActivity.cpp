#include "ZhTwHqFontActivity.h"

#include "BlePageTurnerHost.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <WiFi.h>

#include <cstdio>
#include <string>

#include "MappedInputManager.h"
#include "SdCardFontSystem.h"
#include "SilentRestart.h"
#include "WifiCredentialStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/LowBatteryGuard.h"
#include "util/ZhTwBaseFontSetup.h"

using zh_tw_hq_font::Installer;
using zh_tw_hq_font::Phase;
using zh_tw_hq_font::Result;

void ZhTwHqFontActivity::onEnter() {
  Activity::onEnter();
  LOG_INF("HQF", "%s run for %s%s",
          mode_ == Mode::Auto ? "Automatic" : mode_ == Mode::Prompt ? "Reader prompt" : "Manual",
          installer_.package().family, kind_ == Kind::Base ? " (basic font)" : "");
  cancel_ = false;
  setState(State::Checking);
  workPending_ = true;
}

void ZhTwHqFontActivity::onExit() {
  Activity::onExit();
  // Same exit as every Wi-Fi activity: drop the radio and restart to Home, which frees the TLS heap
  // and, after an install, loads the fonts and settings exactly as a normal boot does.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  } else if (needRestart_) {
    silentRestart();
  }
}

void ZhTwHqFontActivity::setState(const State s) {
  {
    RenderLock lock(*this);
    state_ = s;
    lastPaintKey_ = -1;
  }
  requestUpdate();
}

Installer::Hooks ZhTwHqFontActivity::hooks() {
  Installer::Hooks h;
  h.progress = &ZhTwHqFontActivity::onProgress;
  h.beforeNetwork = &ZhTwHqFontActivity::beforeNetwork;
  h.ctx = this;
  h.cancel = &cancel_;
  return h;
}

void ZhTwHqFontActivity::onProgress(void* ctx) {
  auto* self = static_cast<ZhTwHqFontActivity*>(ctx);
  // The work blocks this task's loop, so input is polled here: Back cancels.
  self->mappedInput.update();
  if (self->mappedInput.isPressed(MappedInputManager::Button::Back) ||
      self->mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    self->cancel_ = true;
  }
  // Repaint on a 2% step, a new file or a new phase only: e-ink cannot show more, and each paint
  // competes with TLS for the heap on the X3.
  const uint64_t total = self->installer_.total();
  const int pct = total > 0 ? static_cast<int>(self->installer_.done() * 50 / total) : 0;
  const int key = static_cast<int>(self->installer_.phase()) * 100000 +
                  static_cast<int>(self->installer_.fileIndex()) * 1000 + pct + (self->cancel_ ? 500 : 0);
  if (key != self->lastPaintKey_) {
    self->lastPaintKey_ = key;
    self->requestUpdate(true);  // immediate: the deferred path waits for a loop() that is blocked
  }
}

void ZhTwHqFontActivity::beforeNetwork(void* ctx) {
  // The TLS handshake needs one large contiguous block; the progress screen's CJK glyph caches are
  // rebuildable (same as OtaUpdateActivity). Under the render lock: never under a paint in flight.
  auto* self = static_cast<ZhTwHqFontActivity*>(ctx);
  RenderLock lock(*self);
  if (auto* fcm = self->renderer.getFontCacheManager()) fcm->forceReleaseTransientCaches();
}

void ZhTwHqFontActivity::fail(const Result r) {
  LOG_ERR("HQF", "Run ended: %s", zh_tw_hq_font::resultName(r));
  failure_ = r;
  setState(State::Failed);
  // The blocking work kept the loop from refreshing the inactivity timer: give the result screen
  // the full normal timeout (see FontDownloadActivity::refreshIdleBaselineOnTerminalState).
  activityManager.requestIdleTimerReset();
}

void ZhTwHqFontActivity::runCheck() {
  requestUpdateAndWait();
  const Result r = installer_.inspect(hooks());
  if (r != Result::OK) {
    fail(r);
    return;
  }
  if (!installer_.needsNetwork()) {
    finishInstall();  // every file is already verified on the card: no space needed
    return;
  }
  // Before any connection or write: an unattended run must not fill the card with hidden files.
  const Result space = installer_.checkSpace();
  if (space != Result::OK) {
    fail(space);
    return;
  }
  if (wifiStarted_ && WiFi.status() == WL_CONNECTED) {  // Retry with the network still up
    setState(State::Downloading);
    workPending_ = true;
    return;
  }
  // Ask first: nothing to connect to on its own (never scan uninvited), or a package so large
  // (KaiPixel, ZhTwHqFont::autoRunAsksFirst) that the screen shows its size first. With a saved
  // network that offer starts the download by itself after ZhTwHqFont::AUTO_START_DELAY_MS unless
  // Back is pressed (ZhTwHqFont::offerStartsByItself); without one it waits for Confirm.
  const bool savedNetwork = WIFI_STORE.getCredentialCount() > 0;
  // The reader's prompt always asks (the user came to read, not to download) and never counts down.
  // The basic font's automatic offer asks too and never counts down: no Wi-Fi uninvited on a wake.
  const bool baseAuto = kind_ == Kind::Base && mode_ == Mode::Auto;
  if (mode_ == Mode::Prompt || baseAuto ||
      (mode_ == Mode::Auto && (!savedNetwork || ZhTwHqFont::autoRunAsksFirst(installer_.bytesToDownload())))) {
    offerStartsByItself_ = ZhTwHqFont::offerStartsByItself(
        mode_ == Mode::Auto && kind_ == Kind::Hq, savedNetwork, LowBatteryGuard::unattendedAllowed() && !LowBatteryGuard::warning());
    offerShownAt_ = millis();
    setState(State::Offer);
    activityManager.requestIdleTimerReset();
    return;
  }
  startNetwork();
}

void ZhTwHqFontActivity::startNetwork() {
  // The check before this blocked the loop (hashing staged files can be long): give the Wi-Fi
  // screens the full inactivity timeout.
  activityManager.requestIdleTimerReset();
  setState(State::Wifi);
  wifiStarted_ = true;
  // Bluetooth page turner off first: the radio and Wi-Fi never run together. WifiSelection starts
  // Wi-Fi only once the radio is off, and reports it if it is not.
  if (!pageturner::prepareForWifi()) {
    LOG_ERR("BLE", "Radio did not stop; Wi-Fi left to WifiSelection");
  } else {
    WiFi.mode(WIFI_STA);
  }
  // Connects to a saved network on its own (with its own cancellable screen); otherwise lists
  // networks. Back there ends this run.
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) { onWifiResult(!result.isCancelled); });
}

void ZhTwHqFontActivity::onWifiResult(const bool connected) {
  if (!connected) {
    LOG_INF("HQF", "No network; the embedded font stays in use");
    if (mode_ == Mode::Prompt) zh_tw_base_font::rememberPromptDeclined();  // backed out of the network list
    close();  // the network screen closes on a press: its release must not reach the next screen
    return;
  }
  setState(State::Downloading);
  workPending_ = true;
}

void ZhTwHqFontActivity::runDownload() {
  requestUpdateAndWait();
#if !defined(SIMULATOR)
  WiFi.setSleep(false);  // steadier throughput for the transfer, as OtaUpdater does
#endif
  const Result r = installer_.download(hooks());
#if !defined(SIMULATOR)
  WiFi.setSleep(true);
#endif
  if (r != Result::OK) {
    fail(r);
    return;
  }
  finishInstall();
}

void ZhTwHqFontActivity::finishInstall() {
  const Result r = installer_.commit();
  if (r != Result::OK) {
    fail(r);
    return;
  }
  needRestart_ = true;  // the family folder changed or was confirmed: rescan and reload at boot
  // Also rescan without that restart: on the simulator ESP.restart() returns, and a stale registry
  // would clear the new selection at the next font load.
  sdFontSystem.markRegistryDirty();
  if (kind_ == Kind::Base) {
    // Checked just now: the next boot attaches it without hashing it again. No setting changes.
    zh_tw_base_font::rememberVerified();
    applied_ = false;
  } else {
    applied_ = zh_tw_hq_font::activateIfManaged(installer_.package());
  }
  setState(State::Done);
  activityManager.requestIdleTimerReset();
}

bool ZhTwHqFontActivity::buttonHeld() const {
  using B = MappedInputManager::Button;
  for (const B b : {B::Back, B::Confirm, B::Left, B::Right, B::Up, B::Down, B::Power, B::PageBack, B::PageForward}) {
    if (mappedInput.isPressed(b)) return true;
  }
  return false;
}

void ZhTwHqFontActivity::close() {
  closing_ = true;
  if (!closed_ && ZhTwHqFont::leaveNow(closing_, buttonHeld())) {
    closed_ = true;
    finish();
  }
}

void ZhTwHqFontActivity::loop() {
  // Closing on a press (skip, cancel, done): leave only once every key is up, so the release (and a
  // held key's long-press timer) never reaches the screen underneath, a book the reader opens next,
  // or Home. Ends on the frame of the release: the next press belongs to the next screen.
  if (closing_) {
    if (!closed_ && ZhTwHqFont::leaveNow(closing_, buttonHeld())) {
      closed_ = true;
      finish();
    }
    return;
  }
  if (workPending_) {
    workPending_ = false;
    if (state_ == State::Checking) {
      runCheck();
    } else if (state_ == State::Downloading) {
      runDownload();
    }
    return;
  }
  const bool back = mappedInput.wasPressed(MappedInputManager::Button::Back);
  const bool confirm = mappedInput.wasPressed(MappedInputManager::Button::Confirm);
  switch (state_) {
    case State::Offer: {
      // Back pressed or still held always wins over Confirm and the countdown.
      const bool backNow = back || mappedInput.isPressed(MappedInputManager::Button::Back);
      switch (ZhTwHqFont::offerStep(offerStartsByItself_, millis() - offerShownAt_, backNow, confirm)) {
        case ZhTwHqFont::OfferStep::Skip:
          LOG_INF("HQF", "Skipped; Settings can download it later");
          if (mode_ == Mode::Prompt) zh_tw_base_font::rememberPromptDeclined();
          close();
          break;
        case ZhTwHqFont::OfferStep::Connect:
          if (!confirm) {
            LOG_INF("HQF", "No Back within %u s: downloading",
                    static_cast<unsigned>(ZhTwHqFont::AUTO_START_DELAY_MS / 1000));
          }
          offerStartsByItself_ = false;
          startNetwork();
          break;
        case ZhTwHqFont::OfferStep::Wait:
          break;
      }
      break;
    }
    case State::Done:
      if (confirm || back) close();
      break;
    case State::Failed:
      if (back) {
        close();
      } else if (confirm && failure_ != Result::CONFLICT) {
        cancel_ = false;
        setState(State::Checking);
        workPending_ = true;
      }
      break;
    default:
      break;
  }
}

namespace {
const char* failureText(const Result r) {
  switch (r) {
    case Result::CANCELLED:
      return tr(STR_HQ_FONT_CANCELLED);
    case Result::CONFLICT:
      return tr(STR_HQ_FONT_ERR_CONFLICT);
    case Result::SD_ERROR:
      return tr(STR_HQ_FONT_ERR_SD);
    case Result::VERIFY:
      return tr(STR_HQ_FONT_ERR_VERIFY);
    case Result::OOM:
      return tr(STR_HQ_FONT_ERR_MEMORY);
    case Result::NO_SPACE:
      return tr(STR_HQ_FONT_ERR_SPACE);
    case Result::NETWORK:
    case Result::OK:
      break;
  }
  return tr(STR_HQ_FONT_ERR_NETWORK);
}

constexpr double MIB = 1024.0 * 1024.0;

std::string megabytes(const uint64_t done, const uint64_t total) {
  char buf[40];
  snprintf(buf, sizeof(buf), "%.1f / %.1f MB", static_cast<double>(done) / MIB, static_cast<double>(total) / MIB);
  return buf;
}

std::string megabytes(const uint64_t total) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(total) / MIB);
  return buf;
}
}  // namespace

void ZhTwHqFontActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  renderer.clearScreen();
  const bool base = kind_ == Kind::Base;
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight},
                 base ? tr(STR_ZH_BASE_FONT) : tr(STR_HQ_FONT));

  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  const int centerY = (pageHeight - lineHeight) / 2;
  const Rect bar{metrics.contentSidePadding, centerY + metrics.verticalSpacing,
                 pageWidth - metrics.contentSidePadding * 2, metrics.progressBarHeight};
  const auto percent = [this]() {
    const uint64_t total = installer_.total();
    const uint64_t done = installer_.done() < total ? installer_.done() : total;
    return total > 0 ? static_cast<int>(done * 100 / total) : 0;
  };
  const std::string counter =
      " " + std::to_string(installer_.fileIndex() + 1) + "/" + std::to_string(installer_.fileCount());

  // The basic font's offer has two more lines below (where an offline copy goes): it starts higher.
  const int lift = base ? lineHeight * 2 : 0;

  switch (state_) {
    case State::Checking:
    case State::Downloading: {
      const Phase phase = installer_.phase();
      const bool downloading = phase == Phase::Downloading || (state_ == State::Downloading && phase == Phase::Idle);
      const char* title = downloading                  ? tr(STR_DOWNLOADING)
                          : phase == Phase::Verifying  ? tr(STR_HQ_FONT_VERIFYING)
                          : phase == Phase::Installing ? tr(STR_HQ_FONT_INSTALLING)
                                                       : tr(STR_HQ_FONT_CHECKING);
      renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineHeight, (std::string(title) + counter).c_str());
      GUI.drawProgressBar(renderer, bar, percent(), 100);
      if (phase == Phase::Downloading) {
        renderer.drawCenteredText(SMALL_FONT_ID, bar.y + bar.height + lineHeight + metrics.verticalSpacing,
                                  megabytes(installer_.done(), installer_.total()).c_str());
      }
      if (cancel_) {
        renderer.drawCenteredText(UI_10_FONT_ID, bar.y + bar.height + lineHeight * 2 + metrics.verticalSpacing * 2,
                                  tr(STR_HQ_FONT_STOPPING));
      }
      const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      break;
    }
    case State::Offer: {
      renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineHeight - lift,
                                base ? tr(STR_ZH_BASE_FONT_OFFER) : tr(STR_HQ_FONT_OFFER), true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(SMALL_FONT_ID, centerY + metrics.verticalSpacing - lift,
                                megabytes(installer_.bytesToDownload()).c_str());
      renderer.drawCenteredText(UI_10_FONT_ID, centerY + lineHeight + metrics.verticalSpacing * 2 - lift,
                                tr(STR_HQ_FONT_LATER_HINT));
      if (offerStartsByItself_) {
        // Drawn once: the countdown is announced, not animated (e-ink).
        char autoStart[96];
        snprintf(autoStart, sizeof(autoStart), tr(STR_HQ_FONT_AUTO_START),
                 static_cast<unsigned>(ZhTwHqFont::AUTO_START_DELAY_MS / 1000));
        renderer.drawCenteredText(UI_10_FONT_ID, centerY + lineHeight * 2 + metrics.verticalSpacing * 3 - lift,
                                  autoStart, true, EpdFontFamily::BOLD);
      }
      if (base) {
        // The path is the same in every language.
        renderer.drawCenteredText(UI_10_FONT_ID, centerY + lineHeight * 3 + metrics.verticalSpacing * 4 - lift,
                                  tr(STR_ZH_BASE_FONT_COPY_HINT));
        renderer.drawCenteredText(SMALL_FONT_ID, centerY + lineHeight * 4 + metrics.verticalSpacing * 4 - lift,
                                  ZhTwBaseFont::PATH);
      }
      const auto labels = mappedInput.mapLabels(tr(STR_HQ_FONT_SKIP), tr(STR_CONNECT), "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      break;
    }
    case State::Wifi:
      renderer.drawCenteredText(UI_10_FONT_ID, centerY, tr(STR_CONNECTING));
      break;
    case State::Done: {
      renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineHeight,
                                base       ? tr(STR_FONT_INSTALLED)
                                : applied_ ? tr(STR_HQ_FONT_APPLIED)
                                           : tr(STR_HQ_FONT_INSTALLED),
                                true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, centerY + metrics.verticalSpacing, tr(STR_HQ_FONT_RESTART));
      const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_DONE), "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      break;
    }
    case State::Failed: {
      renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineHeight, tr(STR_FONT_INSTALL_FAILED), true,
                                EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, centerY + metrics.verticalSpacing, failureText(failure_));
      if (failure_ == Result::CONFLICT) {
        renderer.drawCenteredText(SMALL_FONT_ID, centerY + lineHeight + metrics.verticalSpacing * 2,
                                  installer_.conflictFile());
      } else if (failure_ == Result::NO_SPACE) {
        char need[64];
        snprintf(need, sizeof(need), tr(STR_HQ_FONT_SPACE_NEEDED),
                 megabytes(installer_.bytesToDownload() + ZhTwHqFont::SPACE_RESERVE).c_str());
        renderer.drawCenteredText(SMALL_FONT_ID, centerY + lineHeight + metrics.verticalSpacing * 2, need);
      } else if (failure_ == Result::NETWORK || failure_ == Result::CANCELLED) {
        renderer.drawCenteredText(UI_10_FONT_ID, centerY + lineHeight + metrics.verticalSpacing * 2,
                                  tr(STR_HQ_FONT_KEPT));
      }
      const auto labels =
          mappedInput.mapLabels(tr(STR_BACK), failure_ == Result::CONFLICT ? "" : tr(STR_RETRY), "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      break;
    }
  }
  renderer.displayBuffer();
}
