#include "BleSettingsActivity.h"

#include <BlePageTurner.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>

#include <cstdio>

#include "BlePageTurnerHost.h"
#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr uint32_t SCAN_MS = 8000;
constexpr unsigned long LEARN_TIMEOUT_MS = 15000;
constexpr unsigned long PAIR_TIMEOUT_MS = 20000;
constexpr unsigned long POLL_REDRAW_MS = 500;

// "0x4F" for a learned HID usage; the default set otherwise.
std::string keyLabel(const uint8_t usage) {
  if (usage == bleturner::kUsageNone) return tr(STR_BLE_DEFAULT_KEYS);
  char buf[8];
  snprintf(buf, sizeof(buf), "0x%02X", usage);
  return buf;
}
}  // namespace

void BleSettingsActivity::onEnter() {
  Activity::onEnter();
  if (pageturner::config().enabled) startRadio();
  requestUpdate();
}

void BleSettingsActivity::onExit() {
  unpair_.cancel();
  bleturner::switchOff();
  Activity::onExit();
}

void BleSettingsActivity::startRadio() {
  radioRefused_ = !bleturner::switchOn();
  if (radioRefused_) LOG_INF("BLE", "Settings screen radio refused (%u)", static_cast<unsigned>(bleturner::status().why));
}

int BleSettingsActivity::fixedRowCount() const {
  const auto& c = pageturner::config();
  Row rows[blesettings::MAX_FIXED_ROWS];
  return blesettings::fixedRows(c.enabled, pageturner::memoryReservedThisBoot(), c.peerAddr[0] != '\0', rows);
}

BleSettingsActivity::Row BleSettingsActivity::fixedRow(const int index) const {
  const auto& c = pageturner::config();
  Row rows[blesettings::MAX_FIXED_ROWS];
  const int n = blesettings::fixedRows(c.enabled, pageturner::memoryReservedThisBoot(), c.peerAddr[0] != '\0', rows);
  return index >= 0 && index < n ? rows[index] : Row::Enabled;
}

int BleSettingsActivity::rowCount() const {
  const bool listFound = pageturner::config().enabled && pageturner::memoryReservedThisBoot();
  return fixedRowCount() + (listFound ? bleturner::foundCount() : 0);
}

std::string BleSettingsActivity::rowTitle(const int index) const {
  const int fixed = fixedRowCount();
  if (index >= fixed) {
    const auto peer = bleturner::found(static_cast<uint8_t>(index - fixed));
    return peer.name != nullptr && peer.name[0] != '\0' ? peer.name : (peer.addr != nullptr ? peer.addr : "");
  }
  switch (fixedRow(index)) {
    case Row::Enabled:
      return tr(STR_BLE_PAGE_TURNER);
    case Row::Pair:
      return tr(STR_BLE_PAIR_REMOTE);
    case Row::Paired:
      return pageturner::config().peerName[0] != '\0' ? pageturner::config().peerName : pageturner::config().peerAddr;
    case Row::LearnNext:
      return tr(STR_BLE_LEARN_NEXT);
    case Row::LearnPrev:
      return tr(STR_BLE_LEARN_PREV);
    case Row::ResetKeys:
      return tr(STR_BLE_RESET_KEYS);
    case Row::Unpair:
      return tr(STR_BLE_FORGET);
    case Row::Restart:
      return tr(STR_BLE_RESTART_NOW);
  }
  return "";
}

std::string BleSettingsActivity::rowValue(const int index) const {
  const auto& c = pageturner::config();
  if (index >= fixedRowCount()) return "";
  switch (fixedRow(index)) {
    case Row::Enabled:
      return c.enabled ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
    case Row::Pair:
      return scanning_ ? tr(STR_BLE_SCANNING) : "";
    case Row::Paired: {
      const auto st = bleturner::status();
      if (st.connected) return tr(STR_BLE_CONNECTED);
      if (st.connecting) return tr(STR_BLE_CONNECTING);
      return tr(STR_BLE_NOT_CONNECTED);
    }
    case Row::Unpair:
      return unpairArmed_ ? tr(STR_BLE_FORGET_CONFIRM) : "";
    case Row::LearnNext:
      return learning_ == Learn::Next ? tr(STR_BLE_PRESS_KEY) : keyLabel(c.nextKeyUsage);
    case Row::LearnPrev:
      return learning_ == Learn::Prev ? tr(STR_BLE_PRESS_KEY) : keyLabel(c.prevKeyUsage);
    case Row::ResetKeys:
    case Row::Restart:
      return "";
  }
  return "";
}

std::string BleSettingsActivity::statusText() const {
  const auto& c = pageturner::config();
  const auto st = bleturner::status();
  if (!st.compiledIn) return tr(STR_BLE_UNAVAILABLE);
  if (!c.enabled) return "";
  if (!st.memoryReserved) return tr(STR_BLE_RESTART_NEEDED);
  if (st.why == bleturner::Why::BondMissing) return tr(STR_BLE_REPAIR_NEEDED);
  if (pairing_) return tr(STR_BLE_CONNECTING);
  if (pairFailed_) return tr(STR_BLE_PAIR_FAILED);
  if (keySaved_) return tr(STR_BLE_KEY_SAVED);
  if (!st.running && radioRefused_) {
    switch (st.why) {
      case bleturner::Why::WifiActive:
        return tr(STR_BLE_WIFI_ACTIVE);
      case bleturner::Why::HeapLow:
        return tr(STR_BLE_LOW_MEMORY);
      default:
        break;
    }
  }
  if (c.peerAddr[0] == '\0') return tr(STR_BLE_NOT_PAIRED);
  return tr(STR_BLE_PAIRED);
}

void BleSettingsActivity::activate(const int index) {
  auto& c = pageturner::config();
  pairFailed_ = false;
  keySaved_ = false;
  const int fixed = fixedRowCount();
  if (index >= fixed || fixedRow(index) != Row::Unpair) unpair_.cancel();
  if (index >= fixed) {
    const auto peer = bleturner::found(static_cast<uint8_t>(index - fixed));
    if (peer.addr == nullptr || peer.addr[0] == '\0') return;
    scanning_ = false;
    pairing_ = bleturner::pair(peer.addr, peer.name);
    pairStartedMs_ = millis();
    pairFailed_ = !pairing_;
    requestUpdate();
    return;
  }
  switch (fixedRow(index)) {
    case Row::Enabled: {
      const bool usable = pageturner::setEnabled(!c.enabled);
      if (c.enabled && usable) startRadio();
      if (!c.enabled) {
        scanning_ = false;
        pairing_ = false;
        learning_ = Learn::None;
      }
      selected_ = 0;
      break;
    }
    case Row::Pair:
      if (!bleturner::status().running) startRadio();
      if (bleturner::status().running) {
        bleturner::scan(SCAN_MS);
        scanning_ = true;
      }
      break;
    case Row::Paired:
      break;  // shows the remote and its link; erasing is the separate, confirmed 取消配對 row
    case Row::Unpair:
      if (unpair_.press(millis())) {
        if (bleturner::forgetAll()) pageturner::saveConfig();
        learning_ = Learn::None;
        selected_ = 0;
      }
      break;
    case Row::LearnNext:
    case Row::LearnPrev:
      learning_ = fixedRow(index) == Row::LearnNext ? Learn::Next : Learn::Prev;
      learnStartedMs_ = millis();
      break;
    case Row::ResetKeys:
      c.prevKeyUsage = bleturner::kUsageNone;
      c.nextKeyUsage = bleturner::kUsageNone;
      pageturner::saveConfig();
      break;
    case Row::Restart:
      silentRestart();
      return;
  }
  requestUpdate();
}

void BleSettingsActivity::loop() {
  const unsigned long now = millis();
  // Connection work: a candidate that linked becomes the paired remote.
  if (bleturner::status().running && bleturner::service()) {
    pageturner::saveConfig();
    pairing_ = false;
    unpair_.cancel();
    selected_ = blesettings::focusAfterPairing();
    requestUpdate();
  }
  if (pairing_) {
    char reason[48];
    if (bleturner::takeConnectFailure(reason, sizeof(reason)) || now - pairStartedMs_ > PAIR_TIMEOUT_MS) {
      // A failed or timed-out candidate is dropped (and any bond made for it forgotten); the
      // previously paired remote, if any, stays the chosen one.
      bleturner::cancelPairing();
      pairing_ = false;
      pairFailed_ = true;
      requestUpdate();
    }
  }
  if (learning_ != Learn::None) {
    uint8_t usage = 0;
    uint8_t mods = 0;
    if (bleturner::pollKey(usage, mods)) {
      if (mods == 0 && bleturner::learnKey(pageturner::config(), learning_ == Learn::Next, usage)) {
        pageturner::saveConfig();
        keySaved_ = true;
      }
      learning_ = Learn::None;
      requestUpdate();
    } else if (now - learnStartedMs_ > LEARN_TIMEOUT_MS) {
      learning_ = Learn::None;
      requestUpdate();
    }
  }
  if (scanning_ && !bleturner::status().scanning && now - lastPollMs_ > POLL_REDRAW_MS) scanning_ = false;
  if (now - lastPollMs_ > POLL_REDRAW_MS) {
    lastPollMs_ = now;
    const uint8_t found = bleturner::foundCount();
    if (found != lastFoundCount_ || scanning_) {
      lastFoundCount_ = found;
      requestUpdate();
    }
  }

  if (unpairArmed_ != unpair_.armed(now)) {
    unpairArmed_ = !unpairArmed_;  // expired: the row reads 取消配對 again
    requestUpdate();
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    if (unpair_.armed(now)) {
      unpair_.cancel();  // Back first disarms a pending unpair
      unpairArmed_ = false;
      requestUpdate();
      return;
    }
    if (pairing_) {
      bleturner::cancelPairing();  // Back first cancels a pairing in flight
      pairing_ = false;
      requestUpdate();
      return;
    }
    finish();
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    activate(selected_);
    unpairArmed_ = unpair_.armed(millis());
    requestUpdate();
    return;
  }
  const int total = rowCount();
  if (selected_ >= total) selected_ = total > 0 ? total - 1 : 0;
  buttonNavigator_.onNextRelease([this, total] {
    unpair_.cancel();
    unpairArmed_ = false;
    selected_ = ButtonNavigator::nextIndex(selected_, total);
    requestUpdate();
  });
  buttonNavigator_.onPreviousRelease([this, total] {
    unpair_.cancel();
    unpairArmed_ = false;
    selected_ = ButtonNavigator::previousIndex(selected_, total);
    requestUpdate();
  });
}

void BleSettingsActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const std::string status = statusText();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_BLE_PAGE_TURNER),
                 status.empty() ? nullptr : status.c_str());

  const int contentTop = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  const int contentHeight = pageHeight - contentTop - metrics.buttonHintsHeight - metrics.verticalSpacing;
  GUI.drawList(
      renderer, Rect{0, contentTop, pageWidth, contentHeight}, rowCount(), selected_,
      [this](int index) { return rowTitle(index); }, nullptr, nullptr, [this](int index) { return rowValue(index); },
      true);

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
