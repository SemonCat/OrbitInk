#pragma once

#include <cstdint>
#include <cstring>

// Grouping of the Controls settings into sub-pages, following CrossPoint 2.1.0's ControlsGroup
// (src/activities/settings/SettingsActivity.cpp belongsToControlsGroup): Front buttons, Side
// buttons, Power button, Taps and gestures, and whatever belongs to none of them on the Controls
// page itself. Keyed on the persisted setting key so the stored values, their defaults and the web
// settings API are untouched -- only where a row is shown changes. Pure, host-tested in test/cp21_ux.
namespace controls_groups {

enum class Group : uint8_t { Root, Front, Side, Power, Touch };

inline bool keyIs(const char* key, const char* name) { return key != nullptr && std::strcmp(key, name) == 0; }

// The long-press page-turn behavior concerns both button groups and appears in both, as upstream.
inline bool inGroup(const char* key, const Group group) {
  const bool shared = keyIs(key, "longPressButtonBehavior");
  switch (group) {
    case Group::Front:
      return shared || keyIs(key, "frontButtonFollowOrientation") || keyIs(key, "readerFrontButtonsEnabled") ||
             keyIs(key, "longPressMenuFunction") || keyIs(key, "backShortToFileBrowser");
    case Group::Side:
      return shared || keyIs(key, "sideButtonLayout") || keyIs(key, "sideButtonFollowOrientation");
    case Group::Power:
      return keyIs(key, "shortPwrBtn") || keyIs(key, "pwrBtnFootnoteBack");
    case Group::Touch:
      return keyIs(key, "touchReaderControls");
    case Group::Root:
      return !inGroup(key, Group::Front) && !inGroup(key, Group::Side) && !inGroup(key, Group::Power) &&
             !inGroup(key, Group::Touch);
  }
  return false;
}

}  // namespace controls_groups
