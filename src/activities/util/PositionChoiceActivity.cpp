#include "PositionChoiceActivity.h"

#include <I18n.h>

#include <cmath>
#include <cstdio>

#include "HalDisplay.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
// Fewest decimals (0..2) that tell the two places apart; in a long book both can round to the
// same whole percent.
int distinguishingDecimals(const float a, const float b) {
  for (int decimals = 0; decimals < 2; ++decimals) {
    const float scale = std::pow(10.0f, static_cast<float>(decimals + 2));
    if (std::lround(a * scale) != std::lround(b * scale)) return decimals;
  }
  return 2;
}

std::string percentText(const float fraction, const int decimals) {
  const float clamped = std::isfinite(fraction) ? std::fmin(std::fmax(fraction, 0.0f), 1.0f) : 0.0f;
  char text[16];
  snprintf(text, sizeof(text), "%.*f%%", decimals, static_cast<double>(clamped * 100.0f));
  return text;
}

std::string placeLine(const char* who, const float fraction, const int decimals, const int spine) {
  // A negative fraction is unknown (a saved page outside its count): the chapter alone, no percentage.
  if (fraction < 0.0f && spine >= 0) {
    return std::string(who) + ": " + tr(STR_CHAPTER) + " " + std::to_string(spine + 1);
  }
  std::string line = std::string(who) + ": " + percentText(fraction, decimals);
  if (spine >= 0) line += std::string(" (") + tr(STR_CHAPTER) + " " + std::to_string(spine + 1) + ")";
  return line;
}

using Button = MappedInputManager::Button;
constexpr Button ALL_BUTTONS[] = {Button::Back,     Button::Confirm,     Button::Left,    Button::Right,
                                  Button::Up,       Button::Down,        Button::Power,   Button::PageBack,
                                  Button::PageForward, Button::NavNext, Button::NavPrevious};
}  // namespace

PositionChoiceActivity::PositionChoiceActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                               const ProgressSyncDeferred::PositionChoice& choice)
    : Activity("PositionChoice", renderer, mappedInput), choice(choice) {}

void PositionChoiceActivity::onEnter() {
  Activity::onEnter();
  const int decimals = distinguishingDecimals(choice.remotePercentage, choice.localPercentage);
  remoteLine = placeLine("BookOrbit", choice.remotePercentage, decimals, choice.remoteSpine);
  localLine = placeLine(tr(STR_POSITION_THIS_DEVICE), choice.localPercentage, decimals, choice.localSpine);
  const bool ahead = choice.direction == PositionDifferencePolicy::Direction::Ahead;
  const StrId options[] = {StrId::STR_POSITION_STAY, StrId::STR_POSITION_JUMP};
  popup.show(ahead ? StrId::STR_BOOKORBIT_IS_AHEAD : StrId::STR_BOOKORBIT_IS_BEHIND, options, 2, 0, [this](int idx) {
    settle(ActivityResult{PositionChoiceResult{idx == 1}});
  });
  requestUpdate(true);
}

// The popup acts on the press; the release that follows must not reach the reader (or the sync
// screen) underneath, where Back closes the book and Confirm opens the menu. The answer is handed
// over only on a loop where every button is up and none was released, so the next screen starts
// from a fresh, idle frame and only a new press acts there.
void PositionChoiceActivity::settle(ActivityResult&& result) {
  answered = true;
  setResult(std::move(result));
}

bool PositionChoiceActivity::inputIdle() const {
  for (const Button button : ALL_BUTTONS) {
    if (mappedInput.isPressed(button) || mappedInput.wasReleased(button) || mappedInput.wasPressed(button)) {
      return false;
    }
  }
  return true;
}

void PositionChoiceActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  // Above the centred popup, so both places stay readable while choosing.
  int y = renderer.getScreenHeight() / 8;
  renderer.drawCenteredText(UI_10_FONT_ID, y, remoteLine.c_str(), true, EpdFontFamily::BOLD);
  y += lineHeight + 12;
  renderer.drawCenteredText(UI_10_FONT_ID, y, localLine.c_str());
  // Asked on a manual sync although the setting is Stay: say so, Stay stays preselected.
  if (choice.stayIsTheSetting) {
    y += lineHeight + 12;
    renderer.drawCenteredText(UI_10_FONT_ID, y, tr(STR_POSITION_STAY_SETTING_NOTE));
  }
  if (popup.processRender(renderer, mappedInput)) return;
  renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
}

void PositionChoiceActivity::loop() {
  if (answered) {
    if (!finishing && inputIdle()) {
      finishing = true;
      finish();
    }
    return;
  }
  if (popup.handleInput(mappedInput, [this] { requestUpdate(); })) return;
  // Dismissed without a choice (Back, or a tap outside): no answer.
  ActivityResult result;
  result.isCancelled = true;
  settle(std::move(result));
}
