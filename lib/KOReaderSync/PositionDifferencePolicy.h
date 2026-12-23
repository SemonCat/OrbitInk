#pragma once

#include <cstdint>
#include <string>

// "When positions differ" (BookOrbit sync settings): what happens when BookOrbit holds a NEWER
// reading event for the open book than this device, at another place. ProgressPullPolicy still
// decides freshness from origin timestamps alone; this only runs for a remote it chose to pull,
// and picks one of the two device settings by where that place is in the book, measured in this
// device's own layout (chapter, then page) -- never by percentage or time.
//
//   BookOrbit further ahead  -> Jump to BookOrbit (default) / Ask each time / Stay here
//   BookOrbit further behind -> Jump to BookOrbit / Ask each time / Stay here (default)
//
// Not subject to it: no local position on this device (the remote is simply resumed), a BookOrbit
// web reset (an explicit request to start over), an equal-time record (the same event: echo and
// tie rules apply), and the same page.
namespace PositionDifferencePolicy {

enum class Action : uint8_t { Jump = 0, Ask = 1, Stay = 2 };
inline constexpr uint8_t ACTION_COUNT = 3;
inline constexpr Action DEFAULT_AHEAD = Action::Jump;
inline constexpr Action DEFAULT_BEHIND = Action::Stay;

// A stored setting, or `fallback` when it is missing or out of range.
constexpr Action fromStored(const uint64_t raw, const bool present, const Action fallback) {
  return present && raw < ACTION_COUNT ? static_cast<Action>(raw) : fallback;
}

enum class Direction : uint8_t { Unknown = 0, Same = 1, Ahead = 2, Behind = 3 };

// Chapter order alone: Unknown within the same chapter (the page decides, once laid out).
constexpr Direction byChapter(const int localSpine, const int remoteSpine) {
  if (remoteSpine > localSpine) return Direction::Ahead;
  if (remoteSpine < localSpine) return Direction::Behind;
  return Direction::Unknown;
}

// Both positions in this device's current layout. Within a chapter the page decides; when the two
// page counts differ (the saved page is from an earlier layout) the chapter fractions are compared.
// An unknown count (0, a chapter start mapped without layout) compares page numbers.
constexpr Direction byPage(const int localSpine, const int localPage, const int localPages, const int remoteSpine,
                           const int remotePage, const int remotePages) {
  const Direction chapter = byChapter(localSpine, remoteSpine);
  if (chapter != Direction::Unknown) return chapter;
  long long local = localPage;
  long long remote = remotePage;
  if (localPages > 0 && remotePages > 0 && localPages != remotePages) {
    local = static_cast<long long>(localPage) * remotePages;
    remote = static_cast<long long>(remotePage) * localPages;
  }
  if (remote > local) return Direction::Ahead;
  if (remote < local) return Direction::Behind;
  return Direction::Same;
}

// Whether the setting is consulted at all for a staged remote (see the namespace comment).
// `localLegacy`: an event older firmware saved without a time; the first server record is newer.
constexpr bool applies(const bool hasLocal, const bool remoteIsReset, const bool localLegacy,
                       const uint64_t localTimestamp, const uint64_t remoteTimestamp) {
  return hasLocal && !remoteIsReset && (localLegacy || remoteTimestamp > localTimestamp);
}

enum class Step : uint8_t {
  Apply,        // move to BookOrbit's position (as before)
  Keep,         // stay; the remote is not applied and nothing is uploaded for it
  AwaitChoice,  // keep it staged, unapplied, until the reader answers on screen
  NeedLayout,   // same chapter: map the page first, then decide by page
};

// `userChoseJump`: the reader already answered Jump for this very staged event.
constexpr Step decide(const Direction direction, const Action ahead, const Action behind, const bool userChoseJump) {
  if (direction == Direction::Same) return Step::Apply;
  if (direction == Direction::Unknown) return Step::NeedLayout;
  if (userChoseJump) return Step::Apply;
  const Action action = direction == Direction::Ahead ? ahead : behind;
  if (action == Action::Jump) return Step::Apply;
  if (action == Action::Stay) return Step::Keep;
  return Step::AwaitChoice;
}

// Manual "Sync now" only: the reader asked for a sync on the sync screen, so a Stay setting is put
// to them as the same question (Stay preselected) instead of being kept without a word. Jump, Ask,
// the same page and an unlaid chapter decide exactly as decide(). Every automatic trigger (open,
// close, sleep, timer, boot resume) uses decide(), so nothing ever jumps past Stay by itself.
constexpr Step decideOnManualSync(const Direction direction, const Action ahead, const Action behind,
                                  const bool userChoseJump) {
  const Step step = decide(direction, ahead, behind, userChoseJump);
  return step == Step::Keep ? Step::AwaitChoice : step;
}

// A staged event in this device's own chapter whose page could not be laid out here (the direction
// is not known yet, Step::NeedLayout): what opening the book will do with it, from the two settings.
// The reader lays the chapter out and then follows the side the page turns out to be on, so a Stay
// on either side may keep it without a word (a manual "Sync now" after opening can then offer the
// choice), a Jump on both sides applies it, anything else asks or applies.
enum class PendingAtOpen : uint8_t { Applied, AskedOrApplied, MayKeep };
constexpr PendingAtOpen pendingAtOpen(const Action ahead, const Action behind) {
  if (ahead == Action::Stay || behind == Action::Stay) return PendingAtOpen::MayKeep;
  if (ahead == Action::Jump && behind == Action::Jump) return PendingAtOpen::Applied;
  return PendingAtOpen::AskedOrApplied;
}

// A remote event this device did not apply for this book and account (per-account file next to
// the book's sync state), with how it was kept. It only spares the background from redoing the
// same decision: it never locks a position out.
//   - Kept by the Stay setting: holds while that direction's setting is still Stay. Changing it to
//     Jump or Ask lets the next sync jump or ask.
//   - Kept by answering Stay to Ask: holds for close, sleep and timer syncs while the setting is
//     still Ask (no prompt there, nothing staged, nothing uploaded). The next book open asks again
//     if BookOrbit still differs; Jump jumps; Stay keeps it as above.
//   - Manual "Sync now" ignores it and decides from the settings again.
// It names one remote event and the local event it was compared with: a newer BookOrbit event is
// decided afresh, and a page turned since is a newer local event that syncs normally (pushed).
struct Kept {
  uint64_t remoteTimestamp = 0;
  std::string remoteXpath;
  uint64_t localTimestamp = 0;
  bool localLegacy = false;
  Direction direction = Direction::Unknown;
  bool answered = false;
};

constexpr Action actionFor(const Direction direction, const Action ahead, const Action behind) {
  return direction == Direction::Ahead ? ahead : behind;
}

// Which local event an automatic sync may match a kept record against (keptStillHolds() below then
// requires the very same event). A usable local place, as before. Otherwise the raw record the
// reader uses (its chapter and page; a saved page outside its count, which the apply keeps
// against): only when it is not another account's (recorded owner, else the claim) and its time is
// known or it is a legacy event. Never another account's event or an unknown time.
constexpr bool keptLocalEvent(const bool usableLocal, const bool readerLocal, const bool otherAccount,
                              const bool timeKnownOrLegacy) {
  return usableLocal || (readerLocal && !otherAccount && timeKnownOrLegacy);
}

// Automatic syncs only (manual sync never consults it). `bookOpen`: the sync of a book being
// opened in the foreground, where Ask is asked again.
inline bool keptStillHolds(const Kept& kept, const uint64_t remoteTimestamp, const std::string& remoteXpath,
                           const uint64_t localTimestamp, const bool localLegacy, const Action ahead,
                           const Action behind, const bool bookOpen) {
  if (kept.direction != Direction::Ahead && kept.direction != Direction::Behind) return false;
  if (kept.remoteTimestamp != remoteTimestamp || kept.remoteXpath != remoteXpath) return false;
  if (kept.localTimestamp != localTimestamp || kept.localLegacy != localLegacy) return false;
  switch (actionFor(kept.direction, ahead, behind)) {
    case Action::Stay:
      return true;
    case Action::Ask:
      return kept.answered && !bookOpen;
    case Action::Jump:
      return false;
  }
  return false;
}

}  // namespace PositionDifferencePolicy
