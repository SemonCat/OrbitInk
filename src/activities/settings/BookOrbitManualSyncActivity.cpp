#include "BookOrbitManualSyncActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include "activities/util/PositionChoiceActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"

void BookOrbitManualSyncActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
  performSync();
}

void BookOrbitManualSyncActivity::refreshBookState() {
  const auto latest = BookOrbitAutoSync::bookState(APP_STATE.openEpubPath);
  {
    RenderLock lock(*this);
    bookState = latest;
    state = DONE;
  }
  requestUpdate();
}

void BookOrbitManualSyncActivity::performSync() {
  result = BookOrbitAutoSync::syncNow(APP_STATE.openEpubPath, renderer, errorDetail);
  if (result == BookOrbitAutoSync::SyncNowResult::KEPT_LOCAL) direction = ProgressSyncDeferred::lastKeptDirection();
  // syncNow()'s last apply decided this PULL_PENDING (read now, before anything else applies).
  pendingWillApply = result == BookOrbitAutoSync::SyncNowResult::PULL_PENDING &&
                     ProgressSyncDeferred::lastPendingLayout() == ProgressSyncDeferred::PendingLayout::WillApply;
  pendingCountUnusable = result == BookOrbitAutoSync::SyncNowResult::PULL_PENDING &&
                         ProgressSyncDeferred::lastPendingCountUnusable();
  refreshBookState();
}

// Ask, and Stay on this screen only: the same question the reader asks, answered here with the
// physical buttons. Jump applies now when the chapter is laid out (otherwise when the book opens,
// without asking again); Stay keeps this device's place; Back changes nothing (under Ask the book
// asks again when opened, under Stay the next automatic sync keeps the place as the setting says).
void BookOrbitManualSyncActivity::askPositionChoice() {
  choiceShown = true;
  ProgressSyncDeferred::PositionChoice choice;
  if (!ProgressSyncDeferred::pendingChoice(APP_STATE.openEpubPath, choice)) {
    result = BookOrbitAutoSync::SyncNowResult::ALREADY_SYNCED;
    requestUpdate();
    return;
  }
  direction = choice.direction;
  choiceStayIsTheSetting = choice.stayIsTheSetting;
  startActivityForResult(std::make_unique<PositionChoiceActivity>(renderer, mappedInput, choice),
                         [this](const ActivityResult& answer) {
                           using Result = BookOrbitAutoSync::SyncNowResult;
                           using ProgressSyncDeferred::AnswerResult;
                           const std::string& path = APP_STATE.openEpubPath;
                           if (answer.isCancelled) {
                             choiceDismissed = true;
                           } else if (!std::get<PositionChoiceResult>(answer.data).jump) {
                             const auto saved = ProgressSyncDeferred::answer(path, false);
                             result = saved == AnswerResult::Saved      ? Result::KEPT_LOCAL
                                      : saved == AnswerResult::NotSaved ? Result::CHOICE_SAVE_FAILED
                                                                        : Result::LOCAL_LOAD_FAILED;
                           } else {
                             const auto saved = ProgressSyncDeferred::answer(path, true);
                             DeferredProgress pending;
                             if (saved == AnswerResult::NotAwaiting) {
                               result = Result::LOCAL_LOAD_FAILED;
                             } else if (ProgressSyncDeferred::applyForBook(path, renderer)) {
                               result = Result::PULLED;  // progress.bin now holds BookOrbit's position
                             } else if (ProgressSyncDeferred::lastApplyResult() ==
                                        ProgressSyncDeferred::ApplyResult::SamePosition) {
                               result = Result::ALREADY_SYNCED;
                             } else if (ProgressSyncDeferred::pendingForBook(path, pending)) {
                               // Not applied here (its chapter is not laid out): applied at the next
                               // open -- unless the answer could not be saved, which is said so.
                               result = saved == AnswerResult::Saved ? Result::PULL_PENDING
                                                                     : Result::CHOICE_SAVE_FAILED;
                             } else {
                               result = Result::LOCAL_LOAD_FAILED;
                             }
                           }
                           refreshBookState();
                         });
}

void BookOrbitManualSyncActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_BOOKORBIT_SYNC_NOW));
  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = (pageHeight - height) / 2;

  if (state == SYNCING) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_BOOKORBIT_SYNCING));
  } else {
    using Result = BookOrbitAutoSync::SyncNowResult;
    switch (result) {
      case Result::NO_CREDENTIALS:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_SYNC_FAILED_MSG), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10, tr(STR_SET_CREDENTIALS_FIRST));
        break;
      case Result::NO_OPEN_BOOK:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_NO_OPEN_BOOK), true, EpdFontFamily::BOLD);
        break;
      case Result::NO_WIFI:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_SYNC_FAILED_MSG), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10, tr(STR_WIFI_CONN_FAILED));
        break;
      case Result::NETWORK_ERROR:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_SYNC_FAILED_MSG), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10, errorDetail.c_str());
        break;
      case Result::LOCAL_LOAD_FAILED:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_SYNC_FAILED_MSG), true, EpdFontFamily::BOLD);
        break;
      case Result::ALREADY_SYNCED:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_ALREADY_SYNCED), true, EpdFontFamily::BOLD);
        break;
      case Result::PULLED:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_PROGRESS_APPLIED), true, EpdFontFamily::BOLD);
        break;
      case Result::PUSHED:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPLOAD_SUCCESS), true, EpdFontFamily::BOLD);
        break;
      case Result::CONFLICT:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_BOOKORBIT_SYNC_CONFLICT), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10, tr(STR_BOOKORBIT_SYNC_CONFLICT_DETAIL));
        break;
      case Result::ACCOUNT_HELD:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_BOOKORBIT_STATE_CONFLICT), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10, tr(STR_BOOKORBIT_SYNC_ACCOUNT_HELD));
        break;
      case Result::KEPT_LOCAL: {
        const bool ahead = direction == PositionDifferencePolicy::Direction::Ahead;
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_POSITION_KEPT), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10,
                                  ahead ? tr(STR_BOOKORBIT_IS_AHEAD) : tr(STR_BOOKORBIT_IS_BEHIND));
        // Kept because this direction is set to Stay: say how to follow BookOrbit from now on.
        const auto setting = ahead ? PositionDifferencePolicy::fromStored(SETTINGS.bookOrbitWhenAhead, true,
                                                                         PositionDifferencePolicy::DEFAULT_AHEAD)
                                   : PositionDifferencePolicy::fromStored(SETTINGS.bookOrbitWhenBehind, true,
                                                                         PositionDifferencePolicy::DEFAULT_BEHIND);
        if (setting == PositionDifferencePolicy::Action::Stay) {
          renderer.drawCenteredText(UI_10_FONT_ID, top + (height + 10) * 2, tr(STR_POSITION_KEPT_HINT));
        }
        break;
      }
      case Result::CHOICE_NEEDED:
        if (choiceDismissed) {
          renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_POSITION_NOT_CHANGED), true, EpdFontFamily::BOLD);
          renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10,
                                    choiceStayIsTheSetting ? tr(STR_POSITION_STAY_KEEPS) : tr(STR_POSITION_ASK_AGAIN));
        } else {
          renderer.drawCenteredText(UI_10_FONT_ID, top,
                                    direction == PositionDifferencePolicy::Direction::Ahead
                                        ? tr(STR_BOOKORBIT_IS_AHEAD)
                                        : tr(STR_BOOKORBIT_IS_BEHIND),
                                    true, EpdFontFamily::BOLD);
        }
        break;
      case Result::PULL_PENDING: {
        DeferredProgress pending;
        const bool chosen = ProgressSyncDeferred::pendingForBook(APP_STATE.openEpubPath, pending) &&
                            pending.userChoseJump;
        // Not laid out here. Answered Jump, or already decided (another chapter set to Jump, or a
        // record no setting governs): applied at open. Otherwise the place is in this device's
        // chapter and its side is not known yet: say what the open will do, a Stay on either side
        // may keep it silently, then only a manual sync after opening offers the choice.
        using PositionDifferencePolicy::PendingAtOpen;
        const PendingAtOpen atOpen = PositionDifferencePolicy::pendingAtOpen(
            PositionDifferencePolicy::fromStored(SETTINGS.bookOrbitWhenAhead, true,
                                                 PositionDifferencePolicy::DEFAULT_AHEAD),
            PositionDifferencePolicy::fromStored(SETTINGS.bookOrbitWhenBehind, true,
                                                 PositionDifferencePolicy::DEFAULT_BEHIND));
        // A local place with an unusable page count: the outcome depends on the side and account
        // too, so the neutral line, never a promise.
        const char* detail = chosen || pendingWillApply || atOpen == PendingAtOpen::Applied
                                 ? tr(STR_POSITION_PENDING_JUMP)
                             : pendingCountUnusable ? tr(STR_POSITION_PENDING_DECIDE)
                             : atOpen == PendingAtOpen::MayKeep         ? tr(STR_POSITION_PENDING_SYNC_AGAIN)
                                                                        : tr(STR_POSITION_PENDING_DECIDE);
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_POSITION_PENDING), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10, detail);
        break;
      }
      case Result::CHOICE_SAVE_FAILED:
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_SYNC_FAILED_MSG), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10, tr(STR_POSITION_SAVE_FAILED));
        break;
      case Result::CHRONOLOGY_UNAVAILABLE:
        // A short localized line: the long English detail string (kept for logs) does not fit.
        renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_SYNC_FAILED_MSG), true, EpdFontFamily::BOLD);
        renderer.drawCenteredText(UI_10_FONT_ID, top + height + 10, tr(STR_BOOKORBIT_CHRONOLOGY_KEPT));
        break;
    }
  }

  using SyncResult = BookOrbitAutoSync::SyncNowResult;
  if (state == DONE && result != SyncResult::NO_OPEN_BOOK && result != SyncResult::NO_CREDENTIALS) {
    StrId label = StrId::STR_BOOKORBIT_STATE_LOCAL;
    switch (bookState) {
      case BookOrbitSyncState::State::Local:
        label = StrId::STR_BOOKORBIT_STATE_LOCAL;
        break;
      case BookOrbitSyncState::State::Pending:
        label = StrId::STR_BOOKORBIT_STATE_PENDING;
        break;
      case BookOrbitSyncState::State::Verified:
        label = StrId::STR_BOOKORBIT_STATE_VERIFIED;
        break;
      case BookOrbitSyncState::State::Conflict:
        label = StrId::STR_BOOKORBIT_STATE_CONFLICT;
        break;
    }
    const std::string line = std::string(tr(STR_BOOKORBIT_STATE)) + I18n::getInstance().get(label);
    renderer.drawCenteredText(UI_10_FONT_ID, top + (height + 10) * 3, line.c_str());
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}

void BookOrbitManualSyncActivity::loop() {
  if (state == DONE && result == BookOrbitAutoSync::SyncNowResult::CHOICE_NEEDED && !choiceShown) {
    askPositionChoice();
    return;
  }
  if (state == DONE) {
    int x = 0;
    int y = 0;
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
        mappedInput.wasPressed(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y)) {
      finish();
    }
  }
}
