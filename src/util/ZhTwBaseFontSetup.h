#pragma once

#include <ZhTwBaseFont.h>

// The basic Chinese font on the SD card for UI-subset images (lib/CustomZhTwProfile/ZhTwBaseFont.h,
// docs/zh-tw-hq-font.md). Boot side only: the download is the HQ installer with
// ZhTwBaseFont::PACKAGE (util/ZhTwHqFontInstaller.h, activities/settings/ZhTwHqFontActivity.h).
namespace zh_tw_base_font {

// Before the first font loads (SdCardFontSystem::begin), on images whose linked asset is the UI
// subset; a no-op elsewhere:
//   1. no copy on the card and never tried with these settings: one bounded, read-only recovery of
//      the pinned asset from the previous app slot (an OTA from a full image), written through the
//      installer's staging folder and checked like a download;
//   2. a copy on the card: SHA-256 checked unless the verified marker describes it, then attached as
//      the reader font (embedded_font::attachAsset), accelerated by the linked subset.
// Never fails the boot: any problem leaves book text without the font and the UI on the subset.
void prepareAtBoot();

// Book text has OrbitInk Kai this boot (the linked full font, or the attached SD font).
bool fontAvailable();

// Records the copy now at ZhTwBaseFont::PATH as verified (after an install checked it).
void rememberVerified();

// The reader's prompt was declined: not shown again until the font has been attached once.
void rememberPromptDeclined();

}  // namespace zh_tw_base_font
