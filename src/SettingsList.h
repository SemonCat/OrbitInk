#pragma once

#include <BoardConfig.h>
#include <HalClock.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <SdCardFontRegistry.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "ReaderFontSizes.h"
#include "activities/settings/SettingsActivity.h"
#include "util/DictionaryRegistry.h"
#include "util/ProgressSyncSchedule.h"

// Build the font family setting dynamically. When registry is non-null, SD card fonts
// are appended after the built-in fonts. Otherwise only built-in fonts are listed.
inline SettingInfo buildFontFamilySetting(const SdCardFontRegistry* registry) {
  // Built-in font labels (StrId)
  std::vector<StrId> enumValues = {StrId::STR_NOTO_SERIF, StrId::STR_NOTO_SANS};
  // Runtime string labels for SD card fonts
  std::vector<std::string> enumStringValues;

  // Reserve: first CrossPointSettings::BUILTIN_FONT_COUNT entries use StrId, rest use strings
  if (registry) {
    const auto& families = registry->getFamilies();
    enumStringValues.reserve(families.size());
    std::transform(families.begin(), families.end(), std::back_inserter(enumStringValues),
                   [](const SdCardFontFamilyInfo& f) { return f.label(); });
  }

  // Capture the SD font count for the lambdas
  const int sdFontCount = static_cast<int>(enumStringValues.size());

  // Total option count = built-in + SD card families
  // For the combined enumStringValues: we need all entries as strings (built-in names + SD names)
  // The render code checks enumStringValues first, then enumValues. So we build enumStringValues
  // with all options when SD fonts are present.
  std::vector<std::string> allStringValues;
  if (sdFontCount > 0) {
    allStringValues.push_back(I18N.get(StrId::STR_NOTO_SERIF));
    allStringValues.push_back(I18N.get(StrId::STR_NOTO_SANS));
    allStringValues.insert(allStringValues.end(), enumStringValues.begin(), enumStringValues.end());
  }

  SettingInfo s;
  s.nameId = StrId::STR_FONT_FAMILY;
  s.type = SettingType::ENUM;
  s.enumValues = std::move(enumValues);
  s.enumStringValues = std::move(allStringValues);
  s.key = "fontFamily";
  s.category = StrId::STR_CAT_READER;
  s.inTextSettings = true;  // matches the static font-family entry it replaces

  // Capture registry families by copy for the lambdas
  std::vector<std::string> sdFamilyNames;
  if (registry) {
    const auto& families = registry->getFamilies();
    sdFamilyNames.reserve(families.size());
    std::transform(families.begin(), families.end(), std::back_inserter(sdFamilyNames),
                   [](const SdCardFontFamilyInfo& f) { return f.name; });
  }

  s.valueGetter = [sdFamilyNames]() -> uint8_t {
    // If an SD card font is selected, find its index
    if (SETTINGS.sdFontFamilyName[0] != '\0') {
      for (int i = 0; i < static_cast<int>(sdFamilyNames.size()); i++) {
        if (sdFamilyNames[i] == SETTINGS.sdFontFamilyName) {
          return static_cast<uint8_t>(CrossPointSettings::BUILTIN_FONT_COUNT + i);
        }
      }
      // A legacy zh-TW name read through the embedded family shows that family.
      if (std::strcmp(SETTINGS.sdFontFamilyName, "GuanKiapTsingKhai") == 0) {
        for (int i = 0; i < static_cast<int>(sdFamilyNames.size()); i++) {
          if (sdFamilyNames[i] == "OrbitInkKai") return static_cast<uint8_t>(CrossPointSettings::BUILTIN_FONT_COUNT + i);
        }
      }
      // SD font name not found in registry — fall through to built-in
    }
    return SETTINGS.fontFamily < CrossPointSettings::BUILTIN_FONT_COUNT ? SETTINGS.fontFamily : 0;
  };

  // Device and web settings both select through here (the web page posts changed values only).
  // A family the user selects is theirs: zhTwEmbeddedFontAuto marks only the profile's own
  // embedded choice, which a complete SD package would otherwise replace.
  s.valueSetter = [sdFamilyNames](uint8_t v) {
    if (v < CrossPointSettings::BUILTIN_FONT_COUNT) {
      SETTINGS.fontFamily = v;
      SETTINGS.sdFontFamilyName[0] = '\0';
      SETTINGS.zhTwEmbeddedFontAuto = 0;
      SETTINGS.zhTwHqFontAuto = 0;
    } else {
      int sdIdx = v - CrossPointSettings::BUILTIN_FONT_COUNT;
      if (sdIdx < static_cast<int>(sdFamilyNames.size())) {
        strncpy(SETTINGS.sdFontFamilyName, sdFamilyNames[sdIdx].c_str(), sizeof(SETTINGS.sdFontFamilyName) - 1);
        SETTINGS.sdFontFamilyName[sizeof(SETTINGS.sdFontFamilyName) - 1] = '\0';
        SETTINGS.zhTwEmbeddedFontAuto = 0;
        SETTINGS.zhTwHqFontAuto = 0;
      }
    }
  };

  return s;
}

// Build the font size setting dynamically: the options are the point sizes the
// active family actually ships, so an SD family built at 10/12/14 offers three
// sizes and a family built at 8..18 offers six. The selected point size persists
// in SETTINGS.fontPointSize (saved/loaded manually in CrossPointSettings::
// toJson/fromJson — the generic loop skips dynamic entries), while the ENUM
// contract shared with the web UI stays index-based.
inline SettingInfo buildFontSizeSetting(const SdCardFontRegistry* registry) {
  // Captured by copy: getSettingsList() returns by value and the lambdas outlive
  // this call, so they must not reference the registry.
  const std::vector<uint8_t> sizes = readerFontPointSizes(registry, SETTINGS.sdFontFamilyName);

  // "pt" is deliberately not translated — see the matching note in
  // TextSettingsActivity::rebuildSizeList().
  std::vector<std::string> labels;
  labels.reserve(sizes.size());
  for (const uint8_t pt : sizes) {
    labels.push_back(std::to_string(pt) + " pt");
  }

  SettingInfo s;
  s.nameId = StrId::STR_FONT_SIZE;
  s.type = SettingType::ENUM;
  s.enumStringValues = std::move(labels);
  s.key = "fontSize";
  s.category = StrId::STR_CAT_READER;
  s.inTextSettings = true;  // matches the static font-size entry it replaces

  s.valueGetter = [sizes]() -> uint8_t {
    const uint8_t pt = snapToNearestPointSize(sizes, SETTINGS.fontPointSize);
    for (int i = 0; i < static_cast<int>(sizes.size()); i++) {
      if (sizes[i] == pt) return static_cast<uint8_t>(i);
    }
    return 0;
  };

  s.valueSetter = [sizes](uint8_t v) {
    if (v < sizes.size()) SETTINGS.fontPointSize = sizes[v];
  };

  return s;
}

// Build the dictionary selection setting dynamically from the folders discovered
// under /dictionaries. "None" plus one option per dictionary; the selected folder
// name persists in SETTINGS.dictionaryName (saved/loaded manually in
// CrossPointSettings::toJson/fromJson — the generic loop skips dynamic entries).
inline SettingInfo buildDictionarySetting(const std::vector<DictionaryEntry>& dictionaries) {
  std::vector<std::string> folderNames;
  folderNames.reserve(dictionaries.size());
  std::transform(dictionaries.begin(), dictionaries.end(), std::back_inserter(folderNames),
                 [](const DictionaryEntry& d) { return d.name; });

  SettingInfo s;
  s.nameId = StrId::STR_DICTIONARY;
  s.type = SettingType::ENUM;
  s.enumStringValues.reserve(folderNames.size() + 1);
  s.enumStringValues.push_back(I18N.get(StrId::STR_NONE_OPT));
  s.enumStringValues.insert(s.enumStringValues.end(), folderNames.begin(), folderNames.end());
  s.category = StrId::STR_CAT_READER;

  s.valueGetter = [folderNames]() -> uint8_t {
    for (size_t i = 0; i < folderNames.size(); i++) {
      // Compare within the settings field capacity: an over-long folder name is
      // stored truncated, and must still match its list entry.
      if (strncmp(folderNames[i].c_str(), SETTINGS.dictionaryName, sizeof(SETTINGS.dictionaryName) - 1) == 0) {
        return static_cast<uint8_t>(i + 1);
      }
    }
    return 0;  // "None", also when the stored folder no longer exists
  };

  s.valueSetter = [folderNames](uint8_t v) {
    if (v == 0 || v > folderNames.size()) {
      SETTINGS.dictionaryName[0] = '\0';
      return;
    }
    strncpy(SETTINGS.dictionaryName, folderNames[v - 1].c_str(), sizeof(SETTINGS.dictionaryName) - 1);
    SETTINGS.dictionaryName[sizeof(SETTINGS.dictionaryName) - 1] = '\0';
  };

  return s;
}

// Shared settings list used by both the device settings UI and the web settings API.
// Each entry has a key (for JSON API) and category (for grouping).
// ACTION-type entries and entries without a key are device-only.
//
// The base list, as a visitor: each entry is built on the stack, handed to fn, and destroyed
// before the next one, so nothing of it stays on the heap between calls. Before, the list was a
// boot-lifetime static std::vector<SettingInfo> (one ~130 B SettingInfo per entry plus each
// entry's label vector), resident from the first settings load to power-off; CrossPoint #4085
// made the same change. Persistence still borrows each entry in place (no per-save copy of the
// list), which was what the static list was for; UI callers take an owning copy
// (getSettingsList). Conditions here must not depend on runtime probes: settings load walks this
// list early in boot.
template <typename Fn>
void forEachBaseSetting(Fn&& fn) {
  // Enum settings are persisted as numeric values. Assign these labels by enum
  // value so a reordered menu or enum cannot silently swap their behavior.
  std::vector<StrId> sleepScreenValues(CrossPointSettings::SLEEP_SCREEN_MODE_COUNT);
  sleepScreenValues[CrossPointSettings::DARK] = StrId::STR_DARK;
  sleepScreenValues[CrossPointSettings::LIGHT] = StrId::STR_LIGHT;
  sleepScreenValues[CrossPointSettings::CUSTOM] = StrId::STR_CUSTOM;
  sleepScreenValues[CrossPointSettings::COVER] = StrId::STR_COVER;
  sleepScreenValues[CrossPointSettings::COVER_CUSTOM] = StrId::STR_COVER_CUSTOM;
  sleepScreenValues[CrossPointSettings::BLANK] = StrId::STR_NONE_OPT;
  sleepScreenValues[CrossPointSettings::QUICK_RESUME] = StrId::STR_QUICK_RESUME;
  sleepScreenValues[CrossPointSettings::TRANSPARENT_OVERLAY] = StrId::STR_SLEEP_OVERLAY;

  std::vector<StrId> statusBarClockValues(CrossPointSettings::STATUS_BAR_CLOCK_MODE_COUNT);
  statusBarClockValues[CrossPointSettings::STATUS_BAR_CLOCK_HIDE] = StrId::STR_HIDE;
  statusBarClockValues[CrossPointSettings::STATUS_BAR_CLOCK_RIGHT] = StrId::STR_DIR_RIGHT;
  statusBarClockValues[CrossPointSettings::STATUS_BAR_CLOCK_LEFT] = StrId::STR_DIR_LEFT;

  // --- Display ---
  fn(SettingInfo::Enum(StrId::STR_SLEEP_SCREEN, &CrossPointSettings::sleepScreen, std::move(sleepScreenValues),
                       "sleepScreen", StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Enum(StrId::STR_SLEEP_COVER_MODE, &CrossPointSettings::sleepScreenCoverMode,
                       {StrId::STR_FIT, StrId::STR_CROP}, "sleepScreenCoverMode", StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Enum(StrId::STR_SLEEP_COVER_FILTER, &CrossPointSettings::sleepScreenCoverFilter,
                       {StrId::STR_NONE_OPT, StrId::STR_FILTER_CONTRAST, StrId::STR_INVERTED},
                       "sleepScreenCoverFilter", StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Enum(StrId::STR_QUICK_RESUME_TIMEOUT, &CrossPointSettings::quickResumeSleepScreen,
                       {StrId::STR_STATE_OFF, StrId::STR_STATE_ON}, "quickResumeSleepScreen",
                       StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Enum(StrId::STR_HIDE_BATTERY, &CrossPointSettings::hideBatteryPercentage,
                       {StrId::STR_NEVER, StrId::STR_IN_READER, StrId::STR_ALWAYS}, "hideBatteryPercentage",
                       StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Enum(
         StrId::STR_REFRESH_FREQ, &CrossPointSettings::refreshFrequency,
         {StrId::STR_PAGES_1, StrId::STR_PAGES_5, StrId::STR_PAGES_10, StrId::STR_PAGES_15, StrId::STR_PAGES_30},
         "refreshFrequency", StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Enum(StrId::STR_UI_THEME, &CrossPointSettings::uiTheme,
                       {StrId::STR_THEME_CLASSIC, StrId::STR_THEME_LYRA, StrId::STR_THEME_LYRA_EXTENDED,
                        StrId::STR_THEME_ROUNDEDRAFF, StrId::STR_THEME_LYRA_CAROUSEL, StrId::STR_THEME_DASHBOARD,
                        StrId::STR_THEME_BOOKORBIT, StrId::STR_THEME_JOURNAL},
                       "uiTheme", StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Toggle(StrId::STR_SUNLIGHT_FADING_FIX, &CrossPointSettings::fadingFix, "fadingFix",
                         StrId::STR_CAT_DISPLAY));

  // --- Reader ---
  // Built-in font-family entry. Replaced per-call with a registry-aware
  // version when SD fonts are installed.
  fn(SettingInfo::Enum(StrId::STR_FONT_FAMILY, &CrossPointSettings::fontFamily,
                       {StrId::STR_NOTO_SERIF, StrId::STR_NOTO_SANS}, "fontFamily", StrId::STR_CAT_READER)
         .withTextSettings());
  // Placeholder: the selectable sizes depend on the active font family, so
  // this entry is always replaced by buildFontSizeSetting() below. It only
  // fixes the setting's position in the Reader category.
  fn(SettingInfo::Enum(StrId::STR_FONT_SIZE, nullptr, {}, "fontSize", StrId::STR_CAT_READER).withTextSettings());
  // "readerLineSpacing": seven steps. fromJson() maps a file holding only the old four-step
  // "lineSpacing" key onto the same multipliers; toJson() keeps writing that old key too.
  fn(SettingInfo::Enum(StrId::STR_LINE_SPACING, &CrossPointSettings::lineSpacing,
                       {StrId::STR_LINE_SPACING_EXTRA_TIGHT, StrId::STR_TIGHT, StrId::STR_NORMAL, StrId::STR_WIDE,
                        StrId::STR_EXTRA_WIDE, StrId::STR_LINE_SPACING_VERY_WIDE, StrId::STR_LINE_SPACING_WIDEST},
                       "readerLineSpacing", StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Enum(StrId::STR_PARAGRAPH_INDENT, &CrossPointSettings::paragraphIndent,
                       {StrId::STR_INDENT_BOOK, StrId::STR_INDENT_NONE, StrId::STR_INDENT_ONE_CHAR,
                        StrId::STR_INDENT_TWO_CHARS},
                       "paragraphIndent", StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Value(StrId::STR_SCREEN_MARGIN, &CrossPointSettings::screenMargin,
                        {CrossPointSettings::SCREEN_MARGIN_MIN, CrossPointSettings::SCREEN_MARGIN_MAX,
                         CrossPointSettings::SCREEN_MARGIN_STEP},
                        "screenMargin", StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Enum(StrId::STR_PARA_ALIGNMENT, &CrossPointSettings::paragraphAlignment,
                       {StrId::STR_JUSTIFY, StrId::STR_ALIGN_LEFT, StrId::STR_CENTER, StrId::STR_ALIGN_RIGHT,
                        StrId::STR_BOOK_S_STYLE},
                       "paragraphAlignment", StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Toggle(StrId::STR_EMBEDDED_STYLE, &CrossPointSettings::embeddedStyle, "embeddedStyle",
                         StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Toggle(StrId::STR_FOCUS_READING, &CrossPointSettings::focusReadingEnabled, "focusReadingEnabled",
                         StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Toggle(StrId::STR_HYPHENATION, &CrossPointSettings::hyphenationEnabled, "hyphenationEnabled",
                         StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Enum(
         StrId::STR_ORIENTATION, &CrossPointSettings::orientation,
         {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_ORIENTATION_INVERTED, StrId::STR_LANDSCAPE_CCW},
         "orientation", StrId::STR_CAT_READER));
  fn(SettingInfo::Toggle(StrId::STR_EXTRA_SPACING, &CrossPointSettings::extraParagraphSpacing,
                         "extraParagraphSpacing", StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Toggle(StrId::STR_TEXT_AA, &CrossPointSettings::textAntiAliasing, "textAntiAliasing",
                         StrId::STR_CAT_READER)
         .withTextSettings());
  fn(SettingInfo::Enum(StrId::STR_IMAGES, &CrossPointSettings::imageRendering,
                       {StrId::STR_IMAGES_DISPLAY, StrId::STR_IMAGES_PLACEHOLDER, StrId::STR_IMAGES_SUPPRESS,
                        StrId::STR_IMAGES_DISPLAY_BW},
                       "imageRendering", StrId::STR_CAT_READER));
  // --- Controls ---
  fn(SettingInfo::Enum(StrId::STR_SIDE_BTN_LAYOUT, &CrossPointSettings::sideButtonLayout,
                       {StrId::STR_PREV_NEXT, StrId::STR_NEXT_PREV, StrId::STR_DISABLED}, "sideButtonLayout",
                       StrId::STR_CAT_CONTROLS));
  fn(SettingInfo::Enum(StrId::STR_TOUCH_READER_CONTROLS, &CrossPointSettings::touchReaderControls,
                       {StrId::STR_STATE_OFF, StrId::STR_STATE_ON}, "touchReaderControls", StrId::STR_CAT_CONTROLS));
  fn(SettingInfo::Toggle(StrId::STR_FRONT_BTN_FOLLOW_ORIENTATION, &CrossPointSettings::frontButtonFollowOrientation,
                         "frontButtonFollowOrientation", StrId::STR_CAT_CONTROLS));
  fn(SettingInfo::Toggle(StrId::STR_SIDE_BTN_FOLLOW_ORIENTATION, &CrossPointSettings::sideButtonFollowOrientation,
                         "sideButtonFollowOrientation", StrId::STR_CAT_CONTROLS));
  fn(SettingInfo::Enum(StrId::STR_LONG_PRESS_BEHAVIOR, &CrossPointSettings::longPressButtonBehavior,
                       {StrId::STR_LONG_PRESS_BEHAVIOR_OFF, StrId::STR_LONG_PRESS_BEHAVIOR_SKIP,
                        StrId::STR_LONG_PRESS_BEHAVIOR_ORIENTATION},
                       "longPressButtonBehavior", StrId::STR_CAT_CONTROLS));
  // Shown as 停用/書籤/字典 over the unchanged stored values 1/2/3. Stored 0 (the retired KOSync
  // action) reads as 停用 and is kept on disk until the user picks something. Persisted
  // explicitly in CrossPointSettings::toJson/fromJson, since this entry has no valuePtr.
  fn(SettingInfo::DynamicEnum(
         StrId::STR_LONG_PRESS_MENU, {StrId::STR_DISABLED, StrId::STR_BOOKMARK_OPTION, StrId::STR_DICTIONARY},
         [] { return CrossPointSettings::longPressMenuChoice(SETTINGS.longPressMenuFunction); },
         [](uint8_t choice) { SETTINGS.longPressMenuFunction = CrossPointSettings::longPressMenuStored(choice); },
         "longPressMenuFunction", StrId::STR_CAT_CONTROLS));
  fn(SettingInfo::Enum(
         StrId::STR_SHORT_PWR_BTN, &CrossPointSettings::shortPwrBtn,
         {StrId::STR_IGNORE, StrId::STR_SLEEP, StrId::STR_PAGE_TURN, StrId::STR_FORCE_REFRESH, StrId::STR_FOOTNOTES},
         "shortPwrBtn", StrId::STR_CAT_CONTROLS));
  // Persisted on every board (boot load runs before the IMU probe); getSettingsList() hides it
  // where no QMI8658 IMU answered.
  fn(SettingInfo::Enum(StrId::STR_TILT_PAGE_TURN, &CrossPointSettings::tiltPageTurn,
                    {StrId::STR_STATE_OFF, StrId::STR_NORMAL, StrId::STR_INVERTED}, "tiltPageTurn",
                    StrId::STR_CAT_CONTROLS));
  fn(SettingInfo::Toggle(StrId::STR_PWR_BTN_FOOTNOTE_BACK, &CrossPointSettings::pwrBtnFootnoteBack,
                         "pwrBtnFootnoteBack", StrId::STR_CAT_CONTROLS));
  fn(SettingInfo::Toggle(StrId::STR_BACK_SHORT_TO_FILE_BROWSER, &CrossPointSettings::backShortToFileBrowser,
                         "backShortToFileBrowser", StrId::STR_CAT_CONTROLS));

  // --- System ---
#if CROSSFADE_CUSTOM_ZH_TW
  fn(SettingInfo::Enum(StrId::STR_OTA_CHANNEL, &CrossPointSettings::otaChannel,
                       {StrId::STR_OTA_STABLE, StrId::STR_OTA_NIGHTLY},
                       "otaChannel", StrId::STR_CAT_SYSTEM));
#endif
  fn(SettingInfo::Value(
         StrId::STR_TIME_TO_SLEEP, &CrossPointSettings::sleepTimeoutMinutes,
         {CrossPointSettings::MIN_SLEEP_TIMEOUT_MINUTES, CrossPointSettings::MAX_SLEEP_TIMEOUT_MINUTES, 1},
         "sleepTimeoutMinutes", StrId::STR_CAT_SYSTEM));
  // Reading sync mode: exactly three choices, values ProgressSyncSchedule::Mode. Migrated and
  // validated in CrossPointSettings::fromJson() (the generic clamp runs first).
  fn(SettingInfo::Enum(StrId::STR_READING_SYNC_MODE, &CrossPointSettings::readingSyncMode,
                       {StrId::STR_SYNC_MODE_SAVER, StrId::STR_SYNC_MODE_SMART, StrId::STR_SYNC_MODE_AGGRESSIVE},
                       "readingSyncMode", StrId::STR_CAT_SYSTEM));
  // The Aggressive cadence: positive intervals only, so no index means Off. Shown on the device and
  // the web page only while the mode is Aggressive; persisted by hand in toJson()/fromJson().
  fn(SettingInfo::DynamicEnum(
      StrId::STR_PERIODIC_SYNC_INTERVAL,
      {StrId::STR_SYNC_EVERY_30_MINUTES, StrId::STR_SYNC_EVERY_1_HOUR, StrId::STR_SYNC_EVERY_3_HOURS,
       StrId::STR_SYNC_EVERY_6_HOURS, StrId::STR_SYNC_EVERY_12_HOURS, StrId::STR_SYNC_EVERY_24_HOURS},
      [] { return ProgressSyncSchedule::cadenceChoice(SETTINGS.periodicSyncInterval); },
      [](uint8_t choice) { SETTINGS.periodicSyncInterval = ProgressSyncSchedule::cadenceFromChoice(choice); },
      "aggressiveSyncInterval", StrId::STR_CAT_SYSTEM));
  // Aggressive quiet hours: a plain toggle (missing or malformed reads as off). Shown, like the
  // cadence, only while the mode is Aggressive; kept in the other modes.
  fn(SettingInfo::Toggle(StrId::STR_SYNC_QUIET_HOURS, &CrossPointSettings::aggressiveQuietHours,
                         "aggressiveQuietHours", StrId::STR_CAT_SYSTEM));
  fn(SettingInfo::Toggle(StrId::STR_SHOW_HIDDEN_FILES, &CrossPointSettings::showHiddenFiles, "showHiddenFiles",
                         StrId::STR_CAT_SYSTEM));
  fn(SettingInfo::Enum(StrId::STR_FILE_BROWSER_VIEW, &CrossPointSettings::fileBrowserView,
                       {StrId::STR_FILE_BROWSER_VIEW_FILES, StrId::STR_FILE_BROWSER_VIEW_COVERS,
                        StrId::STR_FILE_BROWSER_VIEW_TITLES},
                       "fileBrowserView", StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Enum(StrId::STR_RECENT_BOOKS_VIEW, &CrossPointSettings::recentBooksView,
                       {StrId::STR_FILE_BROWSER_VIEW_LIST, StrId::STR_FILE_BROWSER_VIEW_COVERS}, "recentBooksView",
                       StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Toggle(StrId::STR_GROUP_BY_SERIES, &CrossPointSettings::groupBySeries, "groupBySeries",
                         StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Toggle(StrId::STR_BROWSE_BOOKS_START_IN_SERIES, &CrossPointSettings::browseBooksStartInSeries,
                         "browseBooksStartInSeries", StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Enum(StrId::STR_COVER_GRID_DIRECTION, &CrossPointSettings::coverGridDirection,
                       {StrId::STR_COVER_GRID_DIRECTION_VERTICAL, StrId::STR_COVER_GRID_DIRECTION_HORIZONTAL},
                       "coverGridDirection", StrId::STR_CAT_DISPLAY));
  fn(SettingInfo::Toggle(StrId::STR_SHOW_COVER_PROGRESS, &CrossPointSettings::showCoverProgress, "showCoverProgress",
                         StrId::STR_CAT_SYSTEM));
  fn(SettingInfo::Toggle(StrId::STR_REMOVE_READ_FROM_RECENTS, &CrossPointSettings::removeReadBooksFromRecents,
                         "removeReadBooksFromRecents", StrId::STR_CAT_SYSTEM));
  fn(SettingInfo::Toggle(StrId::STR_MOVE_FINISHED_TO_READ, &CrossPointSettings::moveFinishedToReadFolder,
                         "moveFinishedToReadFolder", StrId::STR_CAT_SYSTEM));
  fn(SettingInfo::Toggle(StrId::STR_PIN_BOOK_TO_HOME, &CrossPointSettings::pinBookToHome, "pinBookToHome",
                         StrId::STR_CAT_SYSTEM));
  fn(SettingInfo::Toggle(StrId::STR_TRACK_READING_STATS, &CrossPointSettings::trackReadingStats, "trackReadingStats",
                         StrId::STR_CAT_SYSTEM));
  fn(SettingInfo::Toggle(StrId::STR_HIDE_BUTTON_HINTS, &CrossPointSettings::hideButtonHints, "hideButtonHints",
                         StrId::STR_CAT_CONTROLS));
  fn(SettingInfo::String(StrId::STR_DEVICE_NAME, &SETTINGS.deviceName[0], sizeof(SETTINGS.deviceName), "deviceName",
                         StrId::STR_CAT_SYSTEM));

  // OPDS download folder: persisted + web-exposed, but category-less so it
  // is hidden from the on-device Settings screen (edited via OPDS UI).
  fn(SettingInfo::String(StrId::STR_OPDS_DOWNLOAD_FOLDER, &SETTINGS.opdsDownloadFolder[0],
                         sizeof(SETTINGS.opdsDownloadFolder), "opdsDownloadFolder"));
  // OPDS download filename format: persisted + web-exposed, category-less so it
  // is hidden from the on-device Settings screen (cycled from the OPDS UI).
  fn(SettingInfo::Enum(StrId::STR_OPDS_FILENAME_FORMAT, &CrossPointSettings::opdsFilenameFormat,
                       {StrId::STR_FMT_AUTHOR_TITLE, StrId::STR_FMT_TITLE_AUTHOR, StrId::STR_FMT_TITLE},
                       "opdsFilenameFormat"));

  // --- Status Bar Settings (web-only, uses StatusBarSettingsActivity) ---
  fn(SettingInfo::Toggle(StrId::STR_CHAPTER_PAGE_COUNT, &CrossPointSettings::statusBarChapterPageCount,
                         "statusBarChapterPageCount", StrId::STR_CUSTOMISE_STATUS_BAR));
  fn(SettingInfo::Toggle(StrId::STR_BOOK_PROGRESS_PERCENTAGE, &CrossPointSettings::statusBarBookProgressPercentage,
                         "statusBarBookProgressPercentage", StrId::STR_CUSTOMISE_STATUS_BAR));
  fn(SettingInfo::Enum(StrId::STR_PROGRESS_BAR, &CrossPointSettings::statusBarProgressBar,
                       {StrId::STR_BOOK, StrId::STR_CHAPTER, StrId::STR_HIDE}, "statusBarProgressBar",
                       StrId::STR_CUSTOMISE_STATUS_BAR));
  fn(SettingInfo::Enum(StrId::STR_PROGRESS_BAR_THICKNESS, &CrossPointSettings::statusBarProgressBarThickness,
                       {StrId::STR_PROGRESS_BAR_THIN, StrId::STR_PROGRESS_BAR_MEDIUM, StrId::STR_PROGRESS_BAR_THICK},
                       "statusBarProgressBarThickness", StrId::STR_CUSTOMISE_STATUS_BAR));
  fn(SettingInfo::Enum(StrId::STR_TITLE, &CrossPointSettings::statusBarTitle,
                       {StrId::STR_BOOK, StrId::STR_CHAPTER, StrId::STR_HIDE}, "statusBarTitle",
                       StrId::STR_CUSTOMISE_STATUS_BAR));
  fn(SettingInfo::Toggle(StrId::STR_BATTERY, &CrossPointSettings::statusBarBattery, "statusBarBattery",
                         StrId::STR_CUSTOMISE_STATUS_BAR));
  fn(SettingInfo::Enum(StrId::STR_XTC_STATUS_BAR, &CrossPointSettings::xtcStatusBarMode,
                       {StrId::STR_HIDE, StrId::STR_BOTTOM, StrId::STR_TOP}, "xtcStatusBarMode",
                       StrId::STR_CUSTOMISE_STATUS_BAR));
  // Clock entries (web settings only; device UI uses ClockOffsetActivity for the offset).
  // Range 0..104 = quarter-hour steps from UTC-12:00 to UTC+14:00, biased by 48.
  fn(SettingInfo::Enum(StrId::STR_CLOCK, &CrossPointSettings::statusBarClock, std::move(statusBarClockValues),
                       "statusBarClock", StrId::STR_CUSTOMISE_STATUS_BAR));
  fn(SettingInfo::Value(StrId::STR_CLOCK_UTC_OFFSET, &CrossPointSettings::clockUtcOffsetQ, {0, 104, 1},
                        "clockUtcOffsetQ", StrId::STR_CUSTOMISE_STATUS_BAR));
  fn(SettingInfo::Enum(StrId::STR_CLOCK_FORMAT, &CrossPointSettings::clockFormat,
                       {StrId::STR_CLOCK_FORMAT_24H, StrId::STR_CLOCK_FORMAT_12H}, "clockFormat",
                       StrId::STR_CUSTOMISE_STATUS_BAR));
  // Persistence flag for NTP debounce. Resetting from the web UI forces a re-sync
  // on next WiFi connect, which is useful when crossing time zones.
  fn(SettingInfo::Toggle(StrId::STR_CLOCK_SYNCED, &CrossPointSettings::clockHasBeenSynced, "clockHasBeenSynced",
                         StrId::STR_CUSTOMISE_STATUS_BAR));
}

// Board-dependent entries getSettingsList() drops. Shared with forEachPersistedSetting so load,
// save and the UI agree on the key set (a dropped entry is neither shown nor persisted).
inline bool settingHiddenOnThisBoard(const SettingInfo& s) {
  if (!BoardConfig::hasTouch()) return s.nameId == StrId::STR_TOUCH_READER_CONTROLS;
  return s.nameId == StrId::STR_FRONT_BTN_FOLLOW_ORIENTATION || s.nameId == StrId::STR_SUNLIGHT_FADING_FIX;
}

// Visits, in list order and by const reference, exactly the entries CrossPointSettings::toJson()/
// fromJson() persist generically (valuePtr or stringOffset, not hidden on this board). Unlike
// getSettingsList() it copies no SettingInfo (labels, enum vectors, std::function captures) and
// rebuilds no font entries -- those carry no valuePtr and are persisted by hand. Synchronous;
// each reference is valid only for the duration of its fn call.
template <typename Fn>
void forEachPersistedSetting(Fn&& fn) {
  forEachBaseSetting([&fn](const SettingInfo& info) {
    if (!info.key || (!info.valuePtr && !info.stringOffset) || settingHiddenOnThisBoard(info)) return;
    fn(info);
  });
}

// Owning copy of the base list for UI and web callers, which filter and edit it. When an
// SdCardFontRegistry is supplied AND has SD card fonts installed, the font-family entry is
// replaced in that copy with a registry-aware version. The font-size entry is always rebuilt,
// since its options are point sizes read from the active family rather than a fixed enum.
inline std::vector<SettingInfo> getSettingsList(const SdCardFontRegistry* registry = nullptr,
                                                const std::vector<DictionaryEntry>* dictionaries = nullptr) {
  std::vector<SettingInfo> v;
  v.reserve(64);
  const bool tiltAvailable = halTiltSensor.isAvailable();
  forEachBaseSetting([&v, tiltAvailable](const SettingInfo& s) {
    // Keep the retired key in the base list for persistence only.
    if (settingHiddenOnThisBoard(s) || s.nameId == StrId::STR_QUICK_RESUME_TIMEOUT) return;
    if (s.nameId == StrId::STR_TILT_PAGE_TURN && !tiltAvailable) return;
    v.push_back(s);
  });
  v.shrink_to_fit();
  if (registry && registry->getFamilyCount() > 0) {
    auto it = std::find_if(v.begin(), v.end(), [](const SettingInfo& s) { return s.nameId == StrId::STR_FONT_FAMILY; });
    if (it != v.end()) {
      *it = buildFontFamilySetting(registry);
    }
  }
  {
    // Unconditional: even with no SD fonts installed the sizes come from the
    // built-in family rather than a fixed Small/Medium/Large/XL enum.
    auto it = std::find_if(v.begin(), v.end(), [](const SettingInfo& s) { return s.nameId == StrId::STR_FONT_SIZE; });
    if (it != v.end()) {
      *it = buildFontSizeSetting(registry);
    }
  }
  if (dictionaries && !dictionaries->empty()) {
    // Insert at the end of the Reader category (just before the first Controls entry).
    auto it =
        std::find_if(v.begin(), v.end(), [](const SettingInfo& s) { return s.category == StrId::STR_CAT_CONTROLS; });
    v.insert(it, buildDictionarySetting(*dictionaries));
  }
  return v;
}
