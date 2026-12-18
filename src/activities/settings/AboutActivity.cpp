#include "AboutActivity.h"

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>

#include "MappedInputManager.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "network/OtaChannel.h"
#include "util/DeviceTarget.h"
#include "util/SdSpaceText.h"

namespace {
enum Row { ROW_DEVICE = 0, ROW_FIRMWARE, ROW_SD_SIZE, ROW_SD_USED, ROW_SD_FREE };
const StrId LABELS[] = {StrId::STR_ABOUT_DEVICE, StrId::STR_ABOUT_FIRMWARE, StrId::STR_SD_SIZE, StrId::STR_SD_USED,
                        StrId::STR_SD_FREE};
}  // namespace

void AboutActivity::onEnter() {
  Activity::onEnter();
  values[ROW_DEVICE] = std::string("Xteink ") + device_target::name();
  // Same display form as the Settings header: the full CROSSPOINT_VERSION without "-dev..." suffix.
  const std::string fullVersion = CROSSPOINT_VERSION;
  const size_t devSuffix = fullVersion.find("-dev");
  const std::string runtimeVersion = devSuffix != std::string::npos ? fullVersion.substr(0, devSuffix) : fullVersion;
  values[ROW_FIRMWARE] = ota_channel::displayVersion(ota_channel::CHANNEL, runtimeVersion.c_str());

  // The free-cluster count can walk the whole FAT (seconds on a large card): say so first. onEnter
  // runs without the render lock; take it for the popup, as CrossPoint 2.1 does.
  {
    RenderLock lock;
    GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));  // draws and displays
  }
  uint64_t total = 0;
  uint64_t free = 0;
  const bool ok = Storage.getSpace(total, free);
  const auto sd = sd_space::rows(ok, total, free);
  values[ROW_SD_SIZE] = sd.known ? sd.total : tr(STR_SD_UNKNOWN);
  values[ROW_SD_USED] = sd.known ? sd.used : tr(STR_SD_UNKNOWN);
  values[ROW_SD_FREE] = sd.known ? sd.available : tr(STR_SD_UNKNOWN);
  requestUpdate();
}

void AboutActivity::loop() {
  // On the press: Settings opens this screen on the Select press, and its release would otherwise
  // close the screen again at once (onEnter blocks for the space query, so that release lands here).
  if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
      mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    finish();
  }
}

void AboutActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_ABOUT));
  const int top = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  GUI.drawList(
      renderer, Rect{0, top, pageWidth, pageHeight - top - metrics.buttonHintsHeight - metrics.verticalSpacing}, ROWS,
      -1, [](const int i) { return std::string(I18N.get(LABELS[i])); }, nullptr, nullptr,
      [this](const int i) { return values[i]; });
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
