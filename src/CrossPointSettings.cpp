#include "CrossPointSettings.h"

#include <HalGPIO.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <ObfuscationUtils.h>
#include <PositionDifferencePolicy.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string>

#include "I18nKeys.h"
#include "ReaderFontSizes.h"
#include "ReaderLineSpacing.h"
#include "SettingsList.h"
#include "fontIds.h"
#include "network/OtaChannel.h"
#include "util/ProgressSyncSchedule.h"
#include "util/DeviceTarget.h"

namespace {

// Stack buffer for "<key>_obf" key construction — avoids a std::string
// allocation per obfuscated setting on every save and load.
constexpr size_t OBF_KEY_BUF = 64;

// Null-terminated copy into a fixed-size settings field.
void copyToField(char* dest, const char* src, const size_t maxLen) {
  strncpy(dest, src, maxLen - 1);
  dest[maxLen - 1] = '\0';
}

bool hasDuplicate(const uint8_t (&mapping)[4]) {
  for (size_t i = 0; i < 4; i++) {
    for (size_t j = i + 1; j < 4; j++) {
      if (mapping[i] == mapping[j]) return true;
    }
  }
  return false;
}

}  // namespace

void CrossPointSettings::migrateLegacySettingsFile() {
  if (Storage.exists(getFilePath())) {
    return;  // Already seeded, or already saved fresh under this fork -- never overwrite.
  }
  constexpr const char* legacyPath = "/.crosspoint/settings.json";
  JsonDocument doc;
  if (!readDocFromFile(legacyPath, doc)) {
    return;  // No legacy file -- a normal fresh install, nothing to seed from.
  }
  if (!writeDocToFile(getFilePath(), doc)) {
    LOG_ERR("SETTINGS", "Failed to seed %s from %s", getFilePath(), legacyPath);
  }
}

void CrossPointSettings::validateFrontButtonMapping(CrossPointSettings& settings) {
  const uint8_t mapping[] = {settings.frontButtonBack, settings.frontButtonConfirm, settings.frontButtonLeft,
                             settings.frontButtonRight};
  if (hasDuplicate(mapping)) {
    settings.frontButtonBack = FRONT_HW_BACK;
    settings.frontButtonConfirm = FRONT_HW_CONFIRM;
    settings.frontButtonLeft = FRONT_HW_LEFT;
    settings.frontButtonRight = FRONT_HW_RIGHT;
  }

  // Independent of the system mapping above: a collision here only resets the reader-specific
  // table, never the system one, and doesn't touch readerFrontButtonsEnabled.
  const uint8_t readerMapping[] = {settings.readerFrontButtonBack, settings.readerFrontButtonConfirm,
                                   settings.readerFrontButtonLeft, settings.readerFrontButtonRight};
  if (hasDuplicate(readerMapping)) {
    settings.readerFrontButtonBack = FRONT_HW_BACK;
    settings.readerFrontButtonConfirm = FRONT_HW_CONFIRM;
    settings.readerFrontButtonLeft = FRONT_HW_LEFT;
    settings.readerFrontButtonRight = FRONT_HW_RIGHT;
  }
}

uint8_t CrossPointSettings::sleepTimeoutEnumToMinutes(const uint8_t legacyValue) {
  switch (legacyValue) {
    case SLEEP_1_MIN:
      return 1;
    case SLEEP_5_MIN:
      return 5;
    case SLEEP_15_MIN:
      return 15;
    case SLEEP_30_MIN:
      return 30;
    case SLEEP_10_MIN:
    default:
      return 10;
  }
}

bool CrossPointSettings::isValidDeviceName(const std::string& name) {
  return name.size() >= MIN_DEVICE_NAME_LENGTH && name.size() <= MAX_DEVICE_NAME_LENGTH;
}

std::string CrossPointSettings::getDefaultDeviceName() {
  return device_target::X4C ? "OrbitInk X4C" : gpio.deviceIsX3() ? "OrbitInk X3" : "OrbitInk X4";
}

std::string CrossPointSettings::getEffectiveDeviceName() const {
  return isValidDeviceName(deviceName) ? deviceName : getDefaultDeviceName();
}

void CrossPointSettings::toJson(JsonDocument& doc) const {
  const CrossPointSettings& s = *this;

  // Borrowed in place: a getSettingsList() copy per save cost every SettingInfo plus a font-size
  // rebuild. Same entries in the same order (dynamic entries are stored in their own files).
  forEachPersistedSetting([&](const SettingInfo& info) {
    if (info.stringOffset) {
      const char* strPtr = (const char*)&s + info.stringOffset;
      if (info.obfuscated) {
        char obfKey[OBF_KEY_BUF];
        snprintf(obfKey, sizeof(obfKey), "%s_obf", info.key);
        doc[obfKey] = obfuscation::obfuscateToBase64(strPtr);
      } else {
        doc[info.key] = strPtr;
      }
    } else {
      doc[info.key] = s.*(info.valuePtr);
    }
  });

  // Mapped settings entry (see SettingsList.h): the raw stored value, unchanged key.
  doc["longPressMenuFunction"] = longPressMenuFunction;
  // The seven-step spacing persists as "readerLineSpacing" (generic loop above). The nearest of
  // the old four options keeps its old key, so a downgraded firmware keeps a close spacing.
  doc["lineSpacing"] = reader_line_spacing::toLegacy(lineSpacing);

  // Front button remap — managed by RemapFrontButtons sub-activity, not in SettingsList.
  doc["frontButtonBack"] = frontButtonBack;
  doc["frontButtonConfirm"] = frontButtonConfirm;
  doc["frontButtonLeft"] = frontButtonLeft;
  doc["frontButtonRight"] = frontButtonRight;
  // Reader-specific front button remap — same reasoning, managed by the same sub-activity in
  // forReader mode. readerFrontButtonsEnabled itself IS in SettingsList (a plain toggle), so the
  // generic loop above already handles it.
  doc["readerFrontButtonBack"] = readerFrontButtonBack;
  doc["readerFrontButtonConfirm"] = readerFrontButtonConfirm;
  doc["readerFrontButtonLeft"] = readerFrontButtonLeft;
  doc["readerFrontButtonRight"] = readerFrontButtonRight;
  // Font family and size — both use dynamic getter/setters in SettingsList (the
  // option lists depend on the SD font registry), so the generic loop skips them.
  doc["fontFamily"] = fontFamily;
  doc["fontSize"] = fontPointSize;
  // SD card font family name — not in SettingsList, save manually
  if (sdFontFamilyName[0] != '\0') {
    doc["sdFontFamilyName"] = sdFontFamilyName;
  }
  // UI font family name — set from Display -> UI font (SettingsActivity), save manually
  if (uiFontFamilyName[0] != '\0') {
    doc["uiFontFamilyName"] = uiFontFamilyName;
  }
  // Dictionary folder name — uses dynamic getter/setter in SettingsList, save manually
  if (dictionaryName[0] != '\0') {
    doc["dictionaryName"] = dictionaryName;
  }

  // Language -- managed by LanguageSelectActivity, not in SettingsList.
  // Stored as ISO code string ("EN", "DE", ...) for stability across enum reorders.
  doc["language"] = (language < getLanguageCount()) ? LANGUAGE_CODES[language] : "EN";
  doc["zhTwCustomProfileApplied"] = zhTwCustomProfileApplied;
  doc["zhTwPerformanceProfileApplied"] = zhTwPerformanceProfileApplied;
  doc["zhTwHomeProfileApplied"] = zhTwHomeProfileApplied;
  doc["zhTwJournalProfileApplied"] = zhTwJournalProfileApplied;
  doc["zhTwEmbeddedFontAuto"] = zhTwEmbeddedFontAuto;
  doc["zhTwX4cReaderProfileApplied"] = zhTwX4cReaderProfileApplied;
  doc["zhTwHqFontAutoDone"] = zhTwHqFontAutoDone;
  doc["zhTwHqFontAuto"] = zhTwHqFontAuto;
  doc["zhTwHqFontPixelAutoDone"] = zhTwHqFontPixelAutoDone;
  doc["zhTwHqFontReplacedLegacy"] = zhTwHqFontReplacedLegacy;
  doc["zhTwBaseFontAutoDone"] = zhTwBaseFontAutoDone;
  doc["zhTwBaseFontRecoveryDone"] = zhTwBaseFontRecoveryDone;
  doc["zhTwBaseFontPromptDeclined"] = zhTwBaseFontPromptDeclined;
  doc["bookOrbitSetupGuideDismissed"] = bookOrbitSetupGuideDismissed;
  doc["bookOrbitWhenAhead"] = bookOrbitWhenAhead;
  doc["bookOrbitWhenBehind"] = bookOrbitWhenBehind;
  // The Aggressive cadence is a DynamicEnum (choices 30 min..24 h only); its own key, plus the
  // key older firmware reads, so a downgrade keeps Saver's "no timer" (ProgressSyncSchedule.h).
  doc["aggressiveSyncInterval"] = ProgressSyncSchedule::normalizeCadence(periodicSyncInterval);
  doc["periodicSyncInterval"] = ProgressSyncSchedule::legacyInterval(readingSyncMode, periodicSyncInterval);

  // Identity stamp, not a compatibility gate: unlike book.bin/library_index.bin's binary FORK_MAGIC
  // (see Serialization.h), this file's fields are self-describing JSON keys, so there's no
  // positional-misread risk for a marker to guard against, and rejecting a whole settings file over
  // a marker mismatch would mean discarding a user's irreplaceable preferences instead of a
  // freely-regenerable cache. Written purely so a settings file that ends up somewhere unexpected
  // is unambiguous about which fork wrote it -- see fromJson()'s handling.
  doc["_fork"] = "crossfade";
}

bool CrossPointSettings::fromJson(JsonVariantConst doc) {
  CrossPointSettings& s = *this;
  bool needsResave = false;

  const char* fork = doc["_fork"] | "";
  if (fork[0] != '\0' && strcmp(fork, "crossfade") != 0) {
    // Diagnostic only -- see toJson()'s comment on why this never blocks loading.
    LOG_ERR("CPS", "Settings file's fork marker is '%s', not 'crossfade' -- loading anyway", fork);
  }

  auto clamp = [](uint8_t val, uint8_t maxVal, uint8_t def) -> uint8_t { return val < maxVal ? val : def; };

  forEachPersistedSetting([&](const SettingInfo& info) {
    if (info.stringOffset) {
      // destPtr starts out holding the struct-initializer default; it stays that
      // way unless the document actually carries a value for this key.
      char* destPtr = (char*)&s + info.stringOffset;
      if (info.stringMaxLen == 0) {
        LOG_ERR("CPS", "Misconfigured SettingInfo: stringMaxLen is 0 for key '%s'", info.key);
        destPtr[0] = '\0';
        needsResave = true;
        return;
      }

      bool loaded = false;
      if (info.obfuscated) {
        char obfKey[OBF_KEY_BUF];
        snprintf(obfKey, sizeof(obfKey), "%s_obf", info.key);
        bool ok = false;
        bool tooLong = false;
        const std::string decoded =
            obfuscation::deobfuscateFromBase64(doc[obfKey] | "", info.stringMaxLen - 1, &ok, &tooLong);
        if (tooLong) {
          LOG_ERR("CPS", "Oversized obfuscated value for key '%s'", info.key);
          needsResave = true;
        }
        if (ok && !decoded.empty()) {
          copyToField(destPtr, decoded.c_str(), info.stringMaxLen);
          loaded = true;
        }
      }
      if (!loaded) {
        // Read as const char*, never `| std::string(...)`: ArduinoJson's
        // std::string converter drags a per-TU copy of the serializer into
        // flash. See the note in PersistableStore.h.
        const char* raw = doc[info.key].is<const char*>() ? doc[info.key].as<const char*>() : nullptr;
        if (raw) {
          // Obfuscated field recovered from a legacy plaintext value -> resave.
          if (info.obfuscated && strcmp(raw, destPtr) != 0) needsResave = true;
          copyToField(destPtr, raw, info.stringMaxLen);
        }
      }
    } else {
      const uint8_t fieldDefault = s.*(info.valuePtr);  // struct-initializer default, read before we overwrite it
      uint8_t v = doc[info.key] | fieldDefault;
      if (info.type == SettingType::ENUM) {
        v = clamp(v, (uint8_t)info.enumValues.size(), fieldDefault);
      } else if (info.type == SettingType::TOGGLE) {
        v = clamp(v, (uint8_t)2, fieldDefault);
      } else if (info.type == SettingType::VALUE) {
        if (v < info.valueRange.min)
          v = info.valueRange.min;
        else if (v > info.valueRange.max)
          v = info.valueRange.max;
      }
      s.*(info.valuePtr) = v;
    }
  });

#if CROSSFADE_CUSTOM_ZH_TW
  const JsonVariantConst channelValue = doc["otaChannel"];
  otaChannel = channelValue.is<uint64_t>() ? ota_channel::normalizeSelection(channelValue.as<uint64_t>()) : 0;
#endif

  // Reading sync mode and the Aggressive cadence (ProgressSyncSchedule::migrate). The original JSON
  // numbers are parsed explicitly, so a corrupt value larger than uint8_t cannot wrap into another
  // valid option. A file from before the modes: Off becomes Saver, a positive interval Smart with
  // that interval kept for Aggressive; missing or invalid values read as Smart and one hour.
  const auto storedNumber = [&doc](const char* key) {
    ProgressSyncSchedule::StoredNumber n;
    const JsonVariantConst value = doc[key];
    n.present = !value.isNull();
    n.numeric = value.is<uint64_t>();
    n.raw = n.numeric ? value.as<uint64_t>() : UINT64_MAX;
    return n;
  };
  const auto sync = ProgressSyncSchedule::migrate(storedNumber("readingSyncMode"), storedNumber("aggressiveSyncInterval"),
                                                  storedNumber("periodicSyncInterval"));
  readingSyncMode = sync.mode;
  periodicSyncInterval = sync.cadence;
  if (sync.resave) needsResave = true;
  // Aggressive quiet hours: parsed explicitly too, so anything but the number 1 is off.
  const auto quiet = storedNumber("aggressiveQuietHours");
  aggressiveQuietHours = ProgressSyncSchedule::storedQuietHours(quiet);
  if (ProgressSyncSchedule::quietHoursNeedResave(quiet)) needsResave = true;

  // Files written before the seven-step spacing hold only the old 0..3 "lineSpacing" value. Map it
  // to the same multiplier at its new index; the next save writes both keys.
  if (doc["readerLineSpacing"].isNull()) {
    const JsonVariantConst legacySpacing = doc["lineSpacing"];
    lineSpacing = legacySpacing.is<uint64_t>()
                      ? reader_line_spacing::fromLegacy(static_cast<unsigned>(std::min<uint64_t>(legacySpacing.as<uint64_t>(), 255)))
                      : reader_line_spacing::DEFAULT_INDEX;
    if (!legacySpacing.isNull()) needsResave = true;
  }

  if (doc["sleepTimeoutMinutes"].isNull() && !doc["sleepTimeout"].isNull()) {
    const uint8_t legacyValue =
        clamp(doc["sleepTimeout"] | (uint8_t)SLEEP_10_MIN, SLEEP_TIMEOUT_COUNT, (uint8_t)SLEEP_10_MIN);
    sleepTimeoutMinutes = sleepTimeoutEnumToMinutes(legacyValue);
    needsResave = true;
  }
  // Front button remap — managed by RemapFrontButtons sub-activity, not in SettingsList.
  longPressMenuFunction =
      clamp(doc["longPressMenuFunction"] | (uint8_t)LP_MENU_DISABLED, (uint8_t)(LP_MENU_DICTIONARY + 1), LP_MENU_DISABLED);
  frontButtonBack = clamp(doc["frontButtonBack"] | (uint8_t)FRONT_HW_BACK, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_BACK);
  frontButtonConfirm =
      clamp(doc["frontButtonConfirm"] | (uint8_t)FRONT_HW_CONFIRM, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_CONFIRM);
  frontButtonLeft = clamp(doc["frontButtonLeft"] | (uint8_t)FRONT_HW_LEFT, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_LEFT);
  frontButtonRight =
      clamp(doc["frontButtonRight"] | (uint8_t)FRONT_HW_RIGHT, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_RIGHT);
  // Reader-specific front button remap — same reasoning as above.
  readerFrontButtonBack =
      clamp(doc["readerFrontButtonBack"] | (uint8_t)FRONT_HW_BACK, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_BACK);
  readerFrontButtonConfirm =
      clamp(doc["readerFrontButtonConfirm"] | (uint8_t)FRONT_HW_CONFIRM, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_CONFIRM);
  readerFrontButtonLeft =
      clamp(doc["readerFrontButtonLeft"] | (uint8_t)FRONT_HW_LEFT, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_LEFT);
  readerFrontButtonRight =
      clamp(doc["readerFrontButtonRight"] | (uint8_t)FRONT_HW_RIGHT, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_RIGHT);
  validateFrontButtonMapping(s);

  // Reader font size — an actual point size since 1.5. Files written by 1.4 and
  // earlier hold the old SMALL/MEDIUM/LARGE/EXTRA_LARGE slot in 0..3; no font is
  // renderable at those sizes, so the range is unambiguous and folds to the
  // point sizes those slots used to mean. Drop this once 1.4 upgrades are done.
  uint8_t storedFontSize = doc["fontSize"] | DEFAULT_FONT_POINT_SIZE;
  if (storedFontSize <= LEGACY_FONT_SIZE_MAX) {
    storedFontSize = 12 + storedFontSize * 2;  // 0,1,2,3 -> 12,14,16,18
    needsResave = true;
  }
  fontPointSize = storedFontSize;

  // Font family — uses dynamic getter/setter in SettingsList so the generic loop skips it.
  const uint8_t storedFontFamily = doc["fontFamily"] | (uint8_t)0;
  fontFamily = clamp(storedFontFamily, BUILTIN_FONT_COUNT, 0);
  // SD card font family name — not in SettingsList, load manually
  const char* sfn = doc["sdFontFamilyName"] | "";
  strncpy(sdFontFamilyName, sfn, sizeof(sdFontFamilyName) - 1);
  sdFontFamilyName[sizeof(sdFontFamilyName) - 1] = '\0';
  if (storedFontFamily == LEGACY_OPENDYSLEXIC && sdFontFamilyName[0] == '\0') {
    fontFamily = NOTOSERIF;
    strncpy(sdFontFamilyName, "OpenDyslexic", sizeof(sdFontFamilyName) - 1);
    sdFontFamilyName[sizeof(sdFontFamilyName) - 1] = '\0';
    needsResave = true;
  } else if (storedFontFamily >= BUILTIN_FONT_COUNT) {
    needsResave = true;
  }
  // UI font family name — load manually (absent in older files: the default UI font)
  copyToField(uiFontFamilyName, doc["uiFontFamilyName"] | "", sizeof(uiFontFamilyName));
  // Dictionary folder name — uses dynamic getter/setter in SettingsList, load manually
  copyToField(dictionaryName, doc["dictionaryName"] | "", sizeof(dictionaryName));

  // Language -- stored as code string for stability across enum reorders.
  if (doc["language"].is<const char*>()) {
    language = static_cast<uint8_t>(I18n::languageFromCode(doc["language"].as<const char*>()));
  }
  zhTwCustomProfileApplied = doc["zhTwCustomProfileApplied"] | static_cast<uint8_t>(0);
  zhTwPerformanceProfileApplied = doc["zhTwPerformanceProfileApplied"] | static_cast<uint8_t>(0);
  zhTwHomeProfileApplied = doc["zhTwHomeProfileApplied"] | static_cast<uint8_t>(0);
  zhTwJournalProfileApplied = doc["zhTwJournalProfileApplied"] | static_cast<uint8_t>(0);
  zhTwEmbeddedFontAuto = doc["zhTwEmbeddedFontAuto"] | static_cast<uint8_t>(0);
  zhTwX4cReaderProfileApplied = doc["zhTwX4cReaderProfileApplied"] | static_cast<uint8_t>(0);
  zhTwHqFontAutoDone = doc["zhTwHqFontAutoDone"] | static_cast<uint8_t>(0);
  zhTwHqFontAuto = doc["zhTwHqFontAuto"] | static_cast<uint8_t>(0);
  zhTwHqFontPixelAutoDone = doc["zhTwHqFontPixelAutoDone"] | static_cast<uint8_t>(0);
  zhTwHqFontReplacedLegacy = doc["zhTwHqFontReplacedLegacy"] | static_cast<uint8_t>(0);
  zhTwBaseFontAutoDone = doc["zhTwBaseFontAutoDone"] | static_cast<uint8_t>(0);
  zhTwBaseFontRecoveryDone = doc["zhTwBaseFontRecoveryDone"] | static_cast<uint8_t>(0);
  zhTwBaseFontPromptDeclined = doc["zhTwBaseFontPromptDeclined"] | static_cast<uint8_t>(0);
  bookOrbitSetupGuideDismissed = doc["bookOrbitSetupGuideDismissed"] | static_cast<uint8_t>(0);
  // Parsed as the full JSON number (a corrupt 258 must not wrap to a valid 2); missing or invalid
  // reads as the default and is not resaved, so it stays the default until the user picks one.
  {
    const auto positionAction = [&doc](const char* key, const PositionDifferencePolicy::Action fallback) {
      const JsonVariantConst value = doc[key];
      const bool numeric = value.is<uint64_t>();
      return static_cast<uint8_t>(
          PositionDifferencePolicy::fromStored(numeric ? value.as<uint64_t>() : 0, numeric, fallback));
    };
    bookOrbitWhenAhead = positionAction("bookOrbitWhenAhead", PositionDifferencePolicy::DEFAULT_AHEAD);
    bookOrbitWhenBehind = positionAction("bookOrbitWhenBehind", PositionDifferencePolicy::DEFAULT_BEHIND);
  }

  if (needsResave) {
    LOG_DBG("CPS", "Resaving settings to update format");
    requestResave();
  }

  LOG_DBG("CPS", "Settings loaded from file");

  return true;
}

CrossPointSettings::StatusBarSpec CrossPointSettings::statusBarSpec() const {
  StatusBarSpec spec;
  spec.showChapterPageCount = statusBarChapterPageCount != 0;
  spec.showBookProgressPercent = statusBarBookProgressPercentage != 0;
  spec.titleMode = statusBarTitle;
  spec.showBattery = statusBarBattery != 0;
  spec.showBatteryPercent = hideBatteryPercentage == HIDE_NEVER;
  spec.clockMode = statusBarClock;
  spec.clock12h = clockFormat == 1;
  spec.clockUtcOffsetQ = clockUtcOffsetQ;
  spec.progressBarMode = statusBarProgressBar;
  spec.progressBarHeightPx =
      statusBarProgressBar != HIDE_PROGRESS ? static_cast<uint8_t>((statusBarProgressBarThickness + 1) * 2) : 0;
  spec.xtcMode = xtcStatusBarMode;
  return spec;
}

ReaderRenderSpec CrossPointSettings::readerRenderSpec(const uint16_t viewportWidth,
                                                      const uint16_t viewportHeight) const {
  ReaderRenderSpec spec;
  spec.fontId = getReaderFontId();
  spec.lineCompression = getReaderLineCompression();
  spec.extraParagraphSpacing = extraParagraphSpacing != 0;
  spec.paragraphAlignment = paragraphAlignment;
  spec.viewportWidth = viewportWidth;
  spec.viewportHeight = viewportHeight;
  spec.hyphenationEnabled = hyphenationEnabled != 0;
  spec.embeddedStyle = embeddedStyle != 0;
  // Black/white images lay out exactly as displayed images: only the refresh differs, so the
  // section cache built for one serves the other.
  spec.imageRendering = imageRendering == IMAGES_DISPLAY_BW ? static_cast<uint8_t>(IMAGES_DISPLAY) : imageRendering;
  spec.paragraphIndent = paragraphIndent;
  spec.focusReadingEnabled = focusReadingEnabled != 0;
  return spec;
}

float CrossPointSettings::getReaderLineCompression() const {
  // SD card fonts use the same multipliers as the built-in serif (the most neutral values).
  const bool builtinSans = sdFontFamilyName[0] == '\0' && fontFamily == NOTOSANS;
  return reader_line_spacing::multiplier(lineSpacing, builtinSans);
}

unsigned long CrossPointSettings::getSleepTimeoutMs() const {
  if (sleepTimeoutMinutes >= SLEEP_TIMEOUT_NEVER_MINUTES) return 0UL;
  const uint8_t minutes =
      std::clamp(sleepTimeoutMinutes, MIN_SLEEP_TIMEOUT_MINUTES, static_cast<uint8_t>(SLEEP_TIMEOUT_NEVER_MINUTES - 1));
  return static_cast<unsigned long>(minutes) * 60UL * 1000UL;
}

int CrossPointSettings::getRefreshFrequency() const {
  switch (refreshFrequency) {
    case REFRESH_1:
      return 1;
    case REFRESH_5:
      return 5;
    case REFRESH_10:
      return 10;
    case REFRESH_15:
    default:
      return 15;
    case REFRESH_30:
      return 30;
  }
}

void CrossPointSettings::clearSdFontFamily() {
  sdFontFamilyName[0] = '\0';
  fontPointSize =
      snapToNearestPointSize(BUILTIN_READER_POINT_SIZES, std::size(BUILTIN_READER_POINT_SIZES), fontPointSize);
  saveToFile();
}

int CrossPointSettings::getReaderFontId() const {
  // Check SD card font first
  if (sdFontFamilyName[0] != '\0' && sdFontIdResolver) {
    int id = sdFontIdResolver(sdFontResolverCtx, sdFontFamilyName, fontPointSize);
    if (id != 0) return id;
    // Fall through to built-in if SD font not found
  }

  // A built-in family only exists at BUILTIN_READER_POINT_SIZES, so a size
  // carried over from an SD family may not be one of them. ensureLoaded()
  // normally persists the snap; snap again here (without allocating — this runs
  // in the page render loop) so rendering is correct even before it has run.
  const uint8_t pt =
      snapToNearestPointSize(BUILTIN_READER_POINT_SIZES, std::size(BUILTIN_READER_POINT_SIZES), fontPointSize);
  const bool sans = (fontFamily == NOTOSANS);
  switch (pt) {
    case 10:
      return sans ? NOTOSANS_10_FONT_ID : NOTOSERIF_10_FONT_ID;
    case 12:
      return sans ? NOTOSANS_12_FONT_ID : NOTOSERIF_12_FONT_ID;
    case 16:
      return sans ? NOTOSANS_16_FONT_ID : NOTOSERIF_16_FONT_ID;
    case 18:
      return sans ? NOTOSANS_18_FONT_ID : NOTOSERIF_18_FONT_ID;
    case 14:
    default:
      return sans ? NOTOSANS_14_FONT_ID : NOTOSERIF_14_FONT_ID;
  }
}
