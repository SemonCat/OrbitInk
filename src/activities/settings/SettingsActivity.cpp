#include "SettingsActivity.h"

#include <BoardConfig.h>
#include <EmbeddedFontAsset.h>
#include <GfxRenderer.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "AboutActivity.h"
#include "BleSettingsActivity.h"
#include "BookOrbitSettingsActivity.h"
#include "ButtonRemapActivity.h"
#include "ClearCacheActivity.h"
#include "CrossPointSettings.h"
#include "FontDownloadActivity.h"
#include "LanguageSelectActivity.h"
#include "LibraryIndexRebuildActivity.h"
#include "MappedInputManager.h"
#include "OpdsServerListActivity.h"
#include "OtaUpdateActivity.h"
#include "SdCardFontSystem.h"
#include "SdFirmwareUpdateActivity.h"
#include "SettingsList.h"
#include "util/ProgressSyncSchedule.h"
#include "StatusBarSettingsActivity.h"
#include "TextSettingsActivity.h"
#include "ZhTwBaseFont.h"
#include "ZhTwHqFontActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/IntervalSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "network/OtaChannel.h"
#include "fontIds.h"
#include "network/OtaChannel.h"

const StrId SettingsActivity::categoryNames[categoryCount] = {StrId::STR_CAT_DISPLAY, StrId::STR_CAT_READER,
                                                              StrId::STR_CAT_CONTROLS, StrId::STR_CAT_SYSTEM};

void SettingsActivity::rebuildSettingsLists() {
  displaySettings.clear();
  readerSettings.clear();
  controlsSettings.clear();
  systemSettings.clear();

  // Pick up any fonts uploaded/deleted over the web server since the last
  // reader activity ran — otherwise the font-family picker shows stale list.
  sdFontSystem.refreshIfDirty();

  // Rescan /dictionaries on every rebuild: cheap (one directory listing) and
  // picks up dictionaries copied to the SD card since the last visit.
  std::vector<DictionaryEntry> dictionaries;
  DictionaryRegistry::discover(dictionaries);

  for (auto& setting : getSettingsList(&sdFontSystem.registry(), &dictionaries)) {
    if (setting.category == StrId::STR_NONE_OPT) continue;
    if (setting.category == StrId::STR_CAT_DISPLAY) {
      // Meaningless with grouping off (no series exist to start in) -- hidden entirely rather
      // than shown disabled, matching pwrBtnFootnoteBack's precedent below for the same situation.
      if (setting.valuePtr == &CrossPointSettings::browseBooksStartInSeries && !SETTINGS.groupBySeries) {
        continue;
      }
      const bool isUiTheme = setting.valuePtr == &CrossPointSettings::uiTheme;
      displaySettings.push_back(setting);
      // CrossPoint 2.1: the UI font sits right under the UI theme.
      if (isUiTheme) displaySettings.push_back(SettingInfo::Action(StrId::STR_UI_FONT, SettingAction::UiFont));
    } else if (setting.category == StrId::STR_CAT_READER) {
      // Settings merged into "Text Settings"
      // (they stay in the shared list for the web settings API)
      if (setting.inTextSettings) continue;
      readerSettings.push_back(setting);
    } else if (setting.category == StrId::STR_CAT_CONTROLS) {
      if (setting.valuePtr == &CrossPointSettings::pwrBtnFootnoteBack &&
          SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::FOOTNOTES) {
        continue;
      }
      controlsSettings.push_back(setting);
    } else if (setting.category == StrId::STR_CAT_SYSTEM) {
      // The periodic cadence and its quiet hours apply only to the Aggressive reading sync mode;
      // hidden otherwise (the web page hides their rows the same way), values kept for switching back.
      if ((setting.nameId == StrId::STR_PERIODIC_SYNC_INTERVAL || setting.nameId == StrId::STR_SYNC_QUIET_HOURS) &&
          SETTINGS.readingSyncMode != ProgressSyncSchedule::Aggressive) {
        continue;
      }
      systemSettings.push_back(setting);
    }
  }

  // Append device-only ACTION items
  if (!BoardConfig::hasTouch()) {
    controlsSettings.insert(controlsSettings.begin(),
                            SettingInfo::Action(StrId::STR_REMAP_FRONT_BUTTONS, SettingAction::RemapFrontButtons));
    controlsSettings.insert(
        controlsSettings.begin() + 1,
        SettingInfo::Toggle(StrId::STR_READER_FRONT_BUTTONS_ENABLED, &CrossPointSettings::readerFrontButtonsEnabled,
                            "readerFrontButtonsEnabled", StrId::STR_CAT_CONTROLS));
    controlsSettings.insert(controlsSettings.begin() + 2, SettingInfo::Action(StrId::STR_REMAP_READER_FRONT_BUTTONS,
                                                                              SettingAction::RemapReaderFrontButtons));
  }
  controlsSettings.push_back(SettingInfo::Action(StrId::STR_BLE_PAGE_TURNER, SettingAction::BlePageTurner));

  // CrossPoint 2.1 Controls grouping (ControlsGroups.h): the Controls tab lists one entry per
  // non-empty group, then the rows of no group; each group page lists its rows in the order above.
  {
    using controls_groups::Group;
    const auto groupOf = [](const SettingInfo& s, const Group g) {
      if (s.action == SettingAction::RemapFrontButtons || s.action == SettingAction::RemapReaderFrontButtons) {
        return g == Group::Front;
      }
      if (s.type == SettingType::ACTION) return g == Group::Root;
      return controls_groups::inGroup(s.key, g);
    };
    std::vector<SettingInfo> page;
    if (isGroupPage()) {
      for (auto& s : controlsSettings) {
        if (groupOf(s, controlsGroup)) page.push_back(std::move(s));
      }
    } else {
      static constexpr struct {
        Group group;
        StrId title;
        SettingAction action;
      } kGroups[] = {{Group::Front, StrId::STR_FRONT_BUTTONS, SettingAction::ControlsFront},
                     {Group::Side, StrId::STR_SIDE_BUTTONS, SettingAction::ControlsSide},
                     {Group::Power, StrId::STR_POWER_BUTTON, SettingAction::ControlsPower},
                     {Group::Touch, StrId::STR_TAPS_AND_GESTURES, SettingAction::ControlsTouch}};
      for (const auto& g : kGroups) {
        const bool any = std::any_of(controlsSettings.begin(), controlsSettings.end(),
                                     [&](const SettingInfo& s) { return groupOf(s, g.group); });
        if (any) page.push_back(SettingInfo::Action(g.title, g.action));
      }
      for (auto& s : controlsSettings) {
        if (groupOf(s, Group::Root)) page.push_back(std::move(s));
      }
    }
    controlsSettings = std::move(page);
  }
  systemSettings.push_back(SettingInfo::Action(StrId::STR_WIFI_NETWORKS, SettingAction::Network));
  systemSettings.push_back(SettingInfo::Action(StrId::STR_BOOKORBIT_SYNC, SettingAction::BookOrbitSync));
  systemSettings.push_back(SettingInfo::Action(StrId::STR_OPDS_SERVERS, SettingAction::OPDSBrowser));
  // The BookOrbit Home has no local-library entry; legacy SD files stay reachable here as a
  // maintenance tool (docs/bookorbit-home-library.md §1).
  if (CrossPointSettings::isBookOrbitHomeTheme(SETTINGS.uiTheme)) {
    systemSettings.push_back(SettingInfo::Action(StrId::STR_BO_FILE_MANAGER, SettingAction::FileManager));
  }
  systemSettings.push_back(SettingInfo::Action(StrId::STR_CLEAR_READING_CACHE, SettingAction::ClearCache));
  systemSettings.push_back(SettingInfo::Action(StrId::STR_REBUILD_LIBRARY_INDEX, SettingAction::RebuildLibraryIndex));
  // TODO: touch devices (the S3 "sticky" board) need their own firmware update path/artifacts
  // before OTA is exposed there too -- withheld the same way it always has been, not something
  // this fork's own releases URL changes.
  // The custom X3 build offers it only for its own signed channel (network/OtaChannel.h), never the
  // stock feed.
  if (!BoardConfig::hasTouch() && (!CROSSFADE_CUSTOM_ZH_TW || ota_channel::CONFIGURED)) {
    systemSettings.push_back(SettingInfo::Action(StrId::STR_CHECK_UPDATES, SettingAction::CheckForUpdates));
  }
  systemSettings.push_back(SettingInfo::Action(StrId::STR_SD_FIRMWARE_UPDATE, SettingAction::SdFirmwareUpdate));
  systemSettings.push_back(SettingInfo::Action(StrId::STR_LANGUAGE, SettingAction::Language));
  systemSettings.push_back(SettingInfo::Action(StrId::STR_ABOUT, SettingAction::About));
  readerSettings.insert(readerSettings.begin(),
                        SettingInfo::Action(StrId::STR_TEXT_SETTINGS, SettingAction::TextSettings));
#if !CROSSFADE_CUSTOM_ZH_TW
  readerSettings.insert(readerSettings.begin() + 1,
                        SettingInfo::Action(StrId::STR_MANAGE_FONTS, SettingAction::DownloadFonts));
#else
  // zh-TW: this board's high-quality font (download, retry, re-apply); docs/zh-tw-hq-font.md.
  if (zh_tw_hq_font::boardPackage() != nullptr) {
    readerSettings.insert(readerSettings.begin() + 1, SettingInfo::Action(StrId::STR_HQ_FONT, SettingAction::ZhTwHqFont));
  }
  // UI-subset images: the basic Chinese font for book text (download, retry, check a copy).
  if (embedded_font::needsSdFont()) {
    readerSettings.insert(readerSettings.begin() + 1,
                          SettingInfo::Action(StrId::STR_ZH_BASE_FONT, SettingAction::ZhTwBaseFont));
  }
#endif
  readerSettings.push_back(SettingInfo::Action(StrId::STR_CUSTOMISE_STATUS_BAR, SettingAction::CustomiseStatusBar));

  // Update currentSettings pointer and count for the active category
  switch (selectedCategoryIndex) {
    case 0:
      currentSettings = &displaySettings;
      break;
    case 1:
      currentSettings = &readerSettings;
      break;
    case 2:
      currentSettings = &controlsSettings;
      break;
    case 3:
      currentSettings = &systemSettings;
      break;
  }
  settingsCount = static_cast<int>(currentSettings->size());
}

void SettingsActivity::onEnter() {
  Activity::onEnter();

  // Reset selection to first category; a Controls group page starts on its first row.
  selectedCategoryIndex = isGroupPage() ? 2 : 0;
  selectedSettingIndex = isGroupPage() ? 1 : 0;

  rebuildSettingsLists();

  // Trigger first update
  requestUpdate();
}

void SettingsActivity::onExit() {
  Activity::onExit();

  UITheme::getInstance().reload();  // Re-apply theme in case it was changed
}

void SettingsActivity::loop() {
  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return;
  if (isGroupPage()) selectedSettingIndex = std::max(1, std::min(selectedSettingIndex, std::max(1, settingsCount)));

  bool hasChangedCategory = false;

  auto applyCategorySelection = [this] {
    switch (selectedCategoryIndex) {
      case 0:
        currentSettings = &displaySettings;
        break;
      case 1:
        currentSettings = &readerSettings;
        break;
      case 2:
        currentSettings = &controlsSettings;
        break;
      case 3:
        currentSettings = &systemSettings;
        break;
    }
    settingsCount = static_cast<int>(currentSettings->size());
  };

  // Handle actions with early return
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    if (selectedSettingIndex == 0 && !isGroupPage()) {
      selectedCategoryIndex = (selectedCategoryIndex < categoryCount - 1) ? (selectedCategoryIndex + 1) : 0;
      hasChangedCategory = true;
      requestUpdate();
    } else {
      toggleCurrentSetting();
      requestUpdate();
      return;
    }
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    if (isGroupPage()) {
      // A Controls group page: Back returns to the Controls tab it was opened from.
      SETTINGS.saveToFile();
      finish();
      return;
    }
    if (selectedSettingIndex > 0) {
      selectedSettingIndex = 0;
      requestUpdate();
    } else {
      SETTINGS.saveToFile();
      onGoHome();
    }
    return;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  int tx = 0;
  int ty = 0;
  const int tabTop = metrics.topPadding + metrics.headerHeight;
  const int listTop = metrics.topPadding + metrics.headerHeight + metrics.tabBarHeight + metrics.verticalSpacing;
  const int listHeight =
      renderer.getScreenHeight() - (metrics.topPadding + metrics.headerHeight + metrics.tabBarHeight +
                                    metrics.buttonHintsHeight + metrics.verticalSpacing * 2);
  auto buildTabs = [&]() {
    std::vector<TabInfo> tabs;
    tabs.reserve(categoryCount);
    for (int i = 0; i < categoryCount; i++) {
      tabs.push_back({I18N.get(categoryNames[i]), selectedCategoryIndex == i});
    }
    return tabs;
  };
  auto settingIndexFromPoint = [&](const int x, const int y, int& settingIndex) {
    (void)x;
    if (settingsCount <= 0 || y < listTop || y >= listTop + listHeight) return false;
    const int rowStep = GUI.getListRowStep(false);
    if (rowStep <= 0) return false;
    const int pageItems = GUI.getListPageItems(listHeight, false);
    const int selectedRow = std::max(0, selectedSettingIndex - 1);
    const int pageStart = selectedRow / pageItems * pageItems;
    const int row = (y - listTop) / rowStep;
    const int touched = pageStart + row;
    if (row < 0 || row >= pageItems || touched < 0 || touched >= settingsCount) return false;
    settingIndex = touched + 1;
    return true;
  };

  if (mappedInput.wasScreenTouchDown(tx, ty)) {
    int touchedCategory = -1;
    const auto tabs = buildTabs();
    if (!isGroupPage() && GUI.tabIndexFromPoint(renderer, Rect{0, tabTop, renderer.getScreenWidth(), metrics.tabBarHeight}, tabs, tx, ty,
                              touchedCategory)) {
      if (selectedCategoryIndex != touchedCategory || selectedSettingIndex != 0) {
        selectedCategoryIndex = touchedCategory;
        selectedSettingIndex = 0;
        applyCategorySelection();
        requestUpdate();
      }
      return;
    }

    int touchedSetting = -1;
    if (settingIndexFromPoint(tx, ty, touchedSetting)) {
      if (selectedSettingIndex != touchedSetting) {
        selectedSettingIndex = touchedSetting;
        requestUpdate();
      }
      return;
    }
  }

  if (mappedInput.wasScreenTapped(tx, ty)) {
    int tappedCategory = -1;
    const auto tabs = buildTabs();
    if (!isGroupPage() && GUI.tabIndexFromPoint(renderer, Rect{0, tabTop, renderer.getScreenWidth(), metrics.tabBarHeight}, tabs, tx, ty,
                              tappedCategory)) {
      selectedCategoryIndex = tappedCategory;
      selectedSettingIndex = 0;
      applyCategorySelection();
      requestUpdate();
      return;
    }

    int tappedSetting = -1;
    if (settingIndexFromPoint(tx, ty, tappedSetting)) {
      selectedSettingIndex = tappedSetting;
      toggleCurrentSetting();
      requestUpdate();
      return;
    }
  }

  // Handle navigation
  const auto& navMetrics = UITheme::getInstance().getMetrics();
  const int settingsListHeight =
      renderer.getScreenHeight() - (navMetrics.topPadding + navMetrics.headerHeight + navMetrics.tabBarHeight +
                                    navMetrics.buttonHintsHeight + navMetrics.verticalSpacing * 2);
  const int settingsPageItems = GUI.getListPageItems(settingsListHeight, false);
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    selectedSettingIndex = selectedSettingIndex == 0 ? 1
                                                     : ButtonNavigator::nextPageIndex(
                                                           selectedSettingIndex, settingsCount + 1, settingsPageItems);
    requestUpdate();
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    selectedSettingIndex =
        ButtonNavigator::previousPageIndex(selectedSettingIndex, settingsCount + 1, settingsPageItems);
    requestUpdate();
    return;
  }

  if (isGroupPage()) {
    // Rows only (no tab row to land on), and no category change by holding.
    if (settingsCount > 0) {
      buttonNavigator.onNextRelease([this] {
        selectedSettingIndex = ButtonNavigator::nextIndex(selectedSettingIndex - 1, settingsCount) + 1;
        requestUpdate();
      });
      buttonNavigator.onPreviousRelease([this] {
        selectedSettingIndex = ButtonNavigator::previousIndex(selectedSettingIndex - 1, settingsCount) + 1;
        requestUpdate();
      });
    }
    selectedSettingIndex = std::max(1, std::min(selectedSettingIndex, std::max(1, settingsCount)));
    return;
  }

  buttonNavigator.onNextRelease([this] {
    selectedSettingIndex = ButtonNavigator::nextIndex(selectedSettingIndex, settingsCount + 1);
    requestUpdate();
  });

  buttonNavigator.onPreviousRelease([this] {
    selectedSettingIndex = ButtonNavigator::previousIndex(selectedSettingIndex, settingsCount + 1);
    requestUpdate();
  });

  buttonNavigator.onNextContinuous([this, &hasChangedCategory] {
    hasChangedCategory = true;
    selectedCategoryIndex = ButtonNavigator::nextIndex(selectedCategoryIndex, categoryCount);
    requestUpdate();
  });

  buttonNavigator.onPreviousContinuous([this, &hasChangedCategory] {
    hasChangedCategory = true;
    selectedCategoryIndex = ButtonNavigator::previousIndex(selectedCategoryIndex, categoryCount);
    requestUpdate();
  });

  if (hasChangedCategory) {
    selectedSettingIndex = (selectedSettingIndex == 0) ? 0 : 1;
    applyCategorySelection();
  }
}

void SettingsActivity::toggleCurrentSetting() {
  int selectedSetting = selectedSettingIndex - 1;
  if (selectedSetting < 0 || selectedSetting >= settingsCount) {
    return;
  }

  const auto& setting = (*currentSettings)[selectedSetting];

  if (setting.nameId == StrId::STR_TIME_TO_SLEEP) {
    openSleepTimeoutPicker();
    return;
  }

  if (setting.nameId == StrId::STR_DEVICE_NAME) {
    openDeviceNameEditor();
    return;
  }

  if (setting.type == SettingType::TOGGLE && setting.valuePtr != nullptr) {
    // Toggle the boolean value using the member pointer
    const bool currentValue = SETTINGS.*(setting.valuePtr);
    SETTINGS.*(setting.valuePtr) = !currentValue;
  } else if (setting.type == SettingType::ENUM && setting.valuePtr != nullptr) {
    const uint8_t currentValue = SETTINGS.*(setting.valuePtr);
    if (setting.enumValues.size() > 2) {
      const auto valuePtr = setting.valuePtr;
      optionPopup.show(setting.nameId, setting.enumValues.data(), static_cast<int>(setting.enumValues.size()),
                       currentValue, [this, valuePtr](int idx) {
                         SETTINGS.*valuePtr = idx;
                         SETTINGS.saveToFile();
                         rebuildSettingsLists();
                       });
      requestUpdate();
      return;
    }
    SETTINGS.*(setting.valuePtr) = (currentValue + 1) % static_cast<uint8_t>(setting.enumValues.size());
  } else if (setting.type == SettingType::ENUM && setting.valueGetter && setting.valueSetter) {
    const uint8_t totalValues = setting.enumStringValues.empty()
                                    ? static_cast<uint8_t>(setting.enumValues.size())
                                    : static_cast<uint8_t>(setting.enumStringValues.size());
    const uint8_t cur = setting.valueGetter();
    if (totalValues > 2) {
      const auto valueSetter = setting.valueSetter;
      auto onSelect = [this, valueSetter](int idx) {
        valueSetter(idx);
        SETTINGS.saveToFile();
        rebuildSettingsLists();
      };
      if (!setting.enumStringValues.empty()) {
        optionPopup.show(setting.nameId, setting.enumStringValues, cur, std::move(onSelect));
      } else {
        optionPopup.show(setting.nameId, setting.enumValues.data(), static_cast<int>(setting.enumValues.size()), cur,
                         std::move(onSelect));
      }
      requestUpdate();
      return;
    }
    setting.valueSetter((cur + 1) % totalValues);
  } else if (setting.type == SettingType::VALUE && setting.valuePtr != nullptr) {
    const int8_t currentValue = SETTINGS.*(setting.valuePtr);
    if (currentValue + setting.valueRange.step > setting.valueRange.max) {
      SETTINGS.*(setting.valuePtr) = setting.valueRange.min;
    } else {
      SETTINGS.*(setting.valuePtr) = currentValue + setting.valueRange.step;
    }
  } else if (setting.type == SettingType::ACTION) {
    auto resultHandler = [this](const ActivityResult&) { SETTINGS.saveToFile(); };

    switch (setting.action) {
      case SettingAction::RemapFrontButtons:
        startActivityForResult(std::make_unique<ButtonRemapActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::RemapReaderFrontButtons:
        startActivityForResult(std::make_unique<ButtonRemapActivity>(renderer, mappedInput, /*forReader=*/true),
                               resultHandler);
        break;
      case SettingAction::CustomiseStatusBar:
        startActivityForResult(std::make_unique<StatusBarSettingsActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::BookOrbitSync:
        startActivityForResult(std::make_unique<BookOrbitSettingsActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::OPDSBrowser:
        startActivityForResult(std::make_unique<OpdsServerListActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::Network:
        startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, false), resultHandler);
        break;
      case SettingAction::ClearCache:
        startActivityForResult(std::make_unique<ClearCacheActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::RebuildLibraryIndex:
        startActivityForResult(std::make_unique<LibraryIndexRebuildActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::CheckForUpdates:
        startActivityForResult(std::make_unique<OtaUpdateActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::SdFirmwareUpdate:
        startActivityForResult(std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::DownloadFonts:
        startActivityForResult(std::make_unique<FontDownloadActivity>(renderer, mappedInput),
                               [this](const ActivityResult&) {
                                 SETTINGS.saveToFile();
                                 rebuildSettingsLists();
                               });
        break;
      case SettingAction::ZhTwHqFont:
        if (const auto* package = zh_tw_hq_font::boardPackage()) {
          startActivityForResult(std::make_unique<ZhTwHqFontActivity>(renderer, mappedInput, *package,
                                                                      ZhTwHqFontActivity::Mode::Manual),
                                 resultHandler);
        }
        break;
      case SettingAction::ZhTwBaseFont:
        startActivityForResult(std::make_unique<ZhTwHqFontActivity>(renderer, mappedInput, ZhTwBaseFont::PACKAGE,
                                                                    ZhTwHqFontActivity::Mode::Manual,
                                                                    ZhTwHqFontActivity::Kind::Base),
                               resultHandler);
        break;
      case SettingAction::TextSettings:
        startActivityForResult(std::make_unique<TextSettingsActivity>(renderer, mappedInput, &sdFontSystem.registry(),
                                                                      TextSettingsActivity::Tab::Family),
                               [this](const ActivityResult&) {
                                 // TextSettingsActivity saves on each change; no save needed here.
                                 rebuildSettingsLists();
                               });
        break;
      case SettingAction::Language:
        startActivityForResult(std::make_unique<LanguageSelectActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::FileManager:
        activityManager.goToFileBrowser();
        break;
      case SettingAction::BlePageTurner:
        startActivityForResult(std::make_unique<BleSettingsActivity>(renderer, mappedInput),
                               [this](const ActivityResult&) { requestUpdate(); });
        break;
      case SettingAction::UiFont:
        openUiFontPicker();
        break;
      case SettingAction::ControlsFront:
        openControlsGroup(controls_groups::Group::Front);
        break;
      case SettingAction::ControlsSide:
        openControlsGroup(controls_groups::Group::Side);
        break;
      case SettingAction::ControlsPower:
        openControlsGroup(controls_groups::Group::Power);
        break;
      case SettingAction::ControlsTouch:
        openControlsGroup(controls_groups::Group::Touch);
        break;
      case SettingAction::About:
        startActivityForResult(std::make_unique<AboutActivity>(renderer, mappedInput),
                               [this](const ActivityResult&) { requestUpdate(); });
        break;
      case SettingAction::None:
        // Do nothing
        break;
    }
    return;  // Results will be handled in the result handler, so we can return early here
  } else {
    return;
  }

  SETTINGS.saveToFile();
  rebuildSettingsLists();
  selectedSettingIndex = std::min(selectedSettingIndex, settingsCount);
}

void SettingsActivity::openSleepTimeoutPicker() {
  startActivityForResult(
      std::make_unique<IntervalSelectionActivity>(
          renderer, mappedInput, "SleepTimeoutInterval", StrId::STR_TIME_TO_SLEEP, SETTINGS.sleepTimeoutMinutes,
          CrossPointSettings::MIN_SLEEP_TIMEOUT_MINUTES, CrossPointSettings::MAX_SLEEP_TIMEOUT_MINUTES, 1, 5,
          StrId::STR_SLEEP_TIMER_VALUE_FORMAT, false, true, StrId::STR_SLEEP_NEVER),
      [this](const ActivityResult& result) {
        if (!result.isCancelled) {
          SETTINGS.sleepTimeoutMinutes = static_cast<uint8_t>(std::get<IntervalResult>(result.data).value);
          SETTINGS.saveToFile();
        }
        requestUpdate();
      });
}

// Display -> UI font (CrossPoint 2.1.0 SettingsActivity UiFont, adapted to OptionPopup): "Default"
// first, then every family SdCardFontSystem::offersUiFont() accepts, current one marked. A choice is
// applied at once; one that does not load keeps the previous UI font and says so.
void SettingsActivity::openUiFontPicker() {
  const auto& families = sdFontSystem.registry().getFamilies();
  std::vector<std::string> labels;
  std::vector<std::string> names;
  labels.reserve(families.size() + 1);
  names.reserve(families.size() + 1);
  labels.emplace_back(tr(STR_DEFAULT_VALUE));
  names.emplace_back();
  int current = 0;
  for (const auto& family : families) {
    if (!SdCardFontSystem::offersUiFont(family)) continue;
    if (family.name == sdFontSystem.activeUiFontName()) current = static_cast<int>(names.size());
    labels.push_back(family.label());
    names.push_back(family.name);
  }
  optionPopup.show(StrId::STR_UI_FONT, labels, current, [this, names](const int idx) {
    if (idx < 0 || idx >= static_cast<int>(names.size())) return;
    const std::string& name = names[idx];
    bool applied = false;
    {
      RenderLock lock;
      if (name == sdFontSystem.activeUiFontName() && name == SETTINGS.uiFontFamilyName) return;
      const std::string previous = sdFontSystem.activeUiFontName();
      applied = sdFontSystem.applyUiFont(renderer, name.c_str());
      if (!applied) sdFontSystem.applyUiFont(renderer, previous.c_str());  // "" restores the default
    }
    if (!applied) {
      const char* options[] = {tr(STR_OK_BUTTON)};
      optionPopup.show(tr(STR_UI_FONT_LOAD_FAILED), options, 1, 0, [](int) {});
      requestUpdate();
      return;
    }
    if (name != SETTINGS.uiFontFamilyName) {
      snprintf(SETTINGS.uiFontFamilyName, sizeof(SETTINGS.uiFontFamilyName), "%s", name.c_str());
      SETTINGS.saveToFile();
    }
    rebuildSettingsLists();
    requestUpdate();
  });
  requestUpdate();
}

const char* SettingsActivity::groupTitle() const {
  switch (controlsGroup) {
    case controls_groups::Group::Front:
      return tr(STR_FRONT_BUTTONS);
    case controls_groups::Group::Side:
      return tr(STR_SIDE_BUTTONS);
    case controls_groups::Group::Power:
      return tr(STR_POWER_BUTTON);
    case controls_groups::Group::Touch:
      return tr(STR_TAPS_AND_GESTURES);
    case controls_groups::Group::Root:
      break;
  }
  return tr(STR_CAT_CONTROLS);
}

void SettingsActivity::openControlsGroup(const controls_groups::Group group) {
  startActivityForResult(std::make_unique<SettingsActivity>(renderer, mappedInput, group),
                         [this](const ActivityResult&) {
                           // A changed power-button action shows or hides its footnote row.
                           rebuildSettingsLists();
                           requestUpdate();
                         });
}

void SettingsActivity::openDeviceNameEditor() {
  // Prefilled with the effective (fallback-resolved) name, not the raw field, so an unset
  // device shows its hardware default as a starting point instead of an empty box. A save
  // shorter than MIN_DEVICE_NAME_LENGTH just means getEffectiveDeviceName() keeps falling
  // back to the default -- no separate validation/reject step needed.
  startActivityForResult(std::make_unique<KeyboardEntryActivity>(
                             renderer, mappedInput, tr(STR_DEVICE_NAME), SETTINGS.getEffectiveDeviceName(),
                             CrossPointSettings::MAX_DEVICE_NAME_LENGTH, InputType::Text),
                         [this](const ActivityResult& result) {
                           if (!result.isCancelled) {
                             const auto& kb = std::get<KeyboardResult>(result.data);
                             strncpy(SETTINGS.deviceName, kb.text.c_str(), sizeof(SETTINGS.deviceName) - 1);
                             SETTINGS.deviceName[sizeof(SETTINGS.deviceName) - 1] = '\0';
                             SETTINGS.saveToFile();
                             rebuildSettingsLists();
                           }
                           requestUpdate();
                         });
}

void SettingsActivity::render(RenderLock&&) {
  if (optionPopup.processRender(renderer, mappedInput)) return;

  renderer.clearScreen();

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  const auto& metrics = UITheme::getInstance().getMetrics();

  // Display-only cleanup: CROSSPOINT_VERSION keeps its full "1.0.0-dev-<branch>-<sha>" form for
  // logs/crash reports/the network User-Agent (see git_branch.py) -- only this on-screen label
  // drops the "-dev-branch-hash" suffix, so it reads "OrbitInk 1.0.0" regardless of which
  // environment built it, and "OrbitInk nightly" for a nightly-channel image.
  const std::string fullVersion = CROSSPOINT_VERSION;
  const size_t devSuffixPos = fullVersion.find("-dev");
  const std::string runtimeVersion =
      devSuffixPos != std::string::npos ? fullVersion.substr(0, devSuffixPos) : fullVersion;
  const std::string versionDisplay =
      std::string("OrbitInk ") + ota_channel::displayVersion(ota_channel::CHANNEL, runtimeVersion.c_str());

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_SETTINGS_TITLE),
                 versionDisplay.c_str());

  std::vector<TabInfo> tabs;
  tabs.reserve(categoryCount);
  if (isGroupPage()) {
    // Same geometry as the tabs, so rows sit where they do on the Controls tab.
    tabs.push_back({groupTitle(), true});
  } else {
    for (int i = 0; i < categoryCount; i++) {
      tabs.push_back({I18N.get(categoryNames[i]), selectedCategoryIndex == i});
    }
  }
  GUI.drawTabBar(renderer, Rect{0, metrics.topPadding + metrics.headerHeight, pageWidth, metrics.tabBarHeight}, tabs,
                 selectedSettingIndex == 0);

  const auto& settings = *currentSettings;
  GUI.drawList(
      renderer,
      Rect{0, metrics.topPadding + metrics.headerHeight + metrics.tabBarHeight + metrics.verticalSpacing, pageWidth,
           pageHeight - (metrics.topPadding + metrics.headerHeight + metrics.tabBarHeight + metrics.buttonHintsHeight +
                         metrics.verticalSpacing * 2)},
      settingsCount, selectedSettingIndex - 1,
      [&settings](int index) { return std::string(I18N.get(settings[index].nameId)); }, nullptr, nullptr,
      [&settings](int i) {
        const auto& setting = settings[i];
        std::string valueText = "";
        if (setting.nameId == StrId::STR_DEVICE_NAME) {
          valueText = SETTINGS.getEffectiveDeviceName();
        } else if (setting.action == SettingAction::UiFont) {
          const char* active = sdFontSystem.activeUiFontName();
          if (active[0] != '\0') {
            const auto* family = sdFontSystem.registry().findFamily(active);
            valueText = family ? family->label() : std::string(active);
          } else if (SETTINGS.uiFontFamilyName[0] != '\0') {
            // Saved but not on this card (or not loadable now): the default fonts render the UI.
            valueText = tr(STR_UI_FONT_UNAVAILABLE);
          } else {
            valueText = tr(STR_DEFAULT_VALUE);
          }
        } else if (setting.type == SettingType::TOGGLE && setting.valuePtr != nullptr) {
          const bool value = SETTINGS.*(setting.valuePtr);
          valueText = value ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
        } else if (setting.type == SettingType::ENUM && setting.valuePtr != nullptr) {
          const uint8_t value = SETTINGS.*(setting.valuePtr);
          valueText = I18N.get(setting.enumValues[value]);
        } else if (setting.type == SettingType::ENUM && setting.valueGetter) {
          const uint8_t value = setting.valueGetter();
          if (!setting.enumStringValues.empty() && value < setting.enumStringValues.size()) {
            valueText = setting.enumStringValues[value];
          } else if (value < setting.enumValues.size()) {
            valueText = I18N.get(setting.enumValues[value]);
          }
        } else if (setting.type == SettingType::VALUE && setting.valuePtr != nullptr) {
          if (setting.nameId == StrId::STR_TIME_TO_SLEEP) {
            char valueBuffer[32];
            if (SETTINGS.sleepTimeoutMinutes >= CrossPointSettings::SLEEP_TIMEOUT_NEVER_MINUTES) {
              valueText = tr(STR_SLEEP_NEVER);
            } else {
              snprintf(valueBuffer, sizeof(valueBuffer), tr(STR_SLEEP_TIMER_VALUE_FORMAT),
                       static_cast<unsigned int>(SETTINGS.*(setting.valuePtr)));
              valueText = valueBuffer;
            }
          } else {
            valueText = std::to_string(SETTINGS.*(setting.valuePtr));
          }
        }
        return valueText;
      },
      true);

  // Draw help text
  const auto isSelectNotToggle = [](const StrId nameId) {
    return nameId == StrId::STR_TIME_TO_SLEEP || nameId == StrId::STR_DEVICE_NAME || nameId == StrId::STR_UI_FONT ||
           nameId == StrId::STR_FRONT_BUTTONS || nameId == StrId::STR_SIDE_BUTTONS ||
           nameId == StrId::STR_POWER_BUTTON || nameId == StrId::STR_TAPS_AND_GESTURES || nameId == StrId::STR_ABOUT;
  };
  const auto confirmLabel =
      (selectedSettingIndex == 0)
          ? I18N.get(categoryNames[(selectedCategoryIndex + 1) % categoryCount])
          : (selectedSettingIndex > 0 && isSelectNotToggle((*currentSettings)[selectedSettingIndex - 1].nameId)
                 ? tr(STR_SELECT)
                 : tr(STR_TOGGLE));

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirmLabel, tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  // Always use standard refresh for settings screen
  renderer.displayBuffer();
}
