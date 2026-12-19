# CrossPoint 2.1 UX selection (X3 and X4C)

OrbitInk takes four user-facing improvements from CrossPoint 2.1.0 (tag `2.1.0`, commit
`67cd59b8ee37008f0d766fd36ee4be4cebf0fb50`, MIT). The UX follows upstream; rendering and buttons
stay OrbitInk's own: the tabbed Settings screen, the BookOrbit settings, the default button
mapping and the embedded zh-TW font. Names below are the zh-TW labels with the English ones in
parentheses.

Simulator key names (`CROSSPOINT_SIM_INPUT_SCRIPT`): `ENTER` = Select, `BACK`, `LEFT`/`RIGHT` =
the front arrow keys, `UP`/`DOWN` = the side keys. In Settings the tab row is row 0: `ENTER` there
moves to the next tab (顯示 → 閱讀器 → 控制 → 系統), `DOWN` enters the list, and `UP` from the
tab row jumps to the last row.

## 介面字型 (UI Font) — Settings › 顯示

- The row sits directly under 主題 (UI theme): row 7 of 顯示 on X3/X4C (`DOWN` ×7, then `ENTER`).
- The picker lists 預設 (Default), then every family that has every UI point size (14 pt on the
  zh-TW builds) as a `.cpfont` or embedded size. On X4C it also lists families with a TTF/OTF/TTC
  file. The embedded OrbitInk Kai is always listed on embedded images.
- A choice applies immediately and is saved as `uiFontFamilyName`. If the family does not load, the
  previous UI font stays and 無法載入介面字型 is shown. A family fails to load when it lacks CJK
  glyphs, its file does not load, the X3 has less than a 24 KB free block before loading or less
  than 50 KB free after, or the X4C PSRAM gate is closed for a TTF-only family.
- Scope: the chosen family renders every UI string that the built-in UI font cannot draw. That is
  every zh-TW string, because the renderer sends a CJK-containing string to the UI font as a whole.
  Built-in Latin-only strings keep the built-in face. Upstream also replaces the Latin UI face, by
  re-registering the built-in UI font ids with the chosen family in its own font system
  (SdCardFontSystem::applyUiFont). That part is not ported; it needs no SDK API, and neither pinned
  SDK (freeink-sdk 566fce3 for the X3, freeink-sdk-x4c f588436 for the X4C) changes this.
- Default keeps the earlier behavior: the reader family's 14 pt size when it covers CJK, otherwise
  the embedded font.
- If the card lacks the saved family, the row reads 無法使用，用預設 and the default fonts render
  the UI. The name is kept, so the font comes back with the card. Deleting the family through the
  web font manager resets the setting to 預設.
- Only one UI font stays loaded at a time. A separate UI family releases the reader family's extra
  UI sizes, so the X3 never holds a third 14 pt table.

## Controls grouping and 側邊按鍵隨橫向調整 (Orient Side Buttons) — Settings › 控制

- 控制 now opens with 前方按鍵 (Front buttons), 側邊按鍵 (Side buttons) and 電源鍵 (Power button).
  A 觸控與手勢 (Taps and gestures) entry appears only on touch boards. The rows that belong to no
  group follow: tilt page turn when the sensor exists, hide button hints, and the Bluetooth page
  turner.
- Each group is a page with the same layout under a single tab naming it. `UP`/`DOWN` move, `ENTER`
  changes a value, and `BACK` returns to 控制.
- Pages:
  - 前方按鍵: remap front buttons, reader front buttons on/off, remap reader front buttons, front
    buttons follow orientation, long-press behavior, long-press menu, Back to file browser.
  - 側邊按鍵: side button layout, 側邊按鍵隨橫向調整, long-press behavior. Long-press behavior is
    shared with 前方按鍵, as upstream.
  - 電源鍵: short power press, plus "power button returns from footnote" while short press is
    footnotes.
- Stored keys, defaults and the web settings API are unchanged.
- 側邊按鍵隨橫向調整 is off by default (`sideButtonFollowOrientation`, as upstream). When on, the
  two side page-turn buttons swap roles while the reader is rendered landscape (clockwise or
  counter-clockwise). Upstream also swaps them in inverted portrait, always. OrbitInk does not,
  because that would change its existing default.
- Key path: 控制 tab, then `DOWN` ×2 to 側邊按鍵 and `ENTER`, then `DOWN` to row 2 and `ENTER` to
  toggle it.

## 跳至百分比 (Go to %) keypad — reader menu

- The slider is replaced by a keypad (1 2 3 / 4 5 6 / 7 8 9 / 刪除 0 確定), with the value shown
  above it.
- `LEFT`/`RIGHT` move along a row and `UP`/`DOWN` move between rows; both wrap and repeat when
  held. `ENTER` presses the focused key and `BACK` cancels without jumping.
- The first digit replaces the starting percent and later digits append. A digit that would pass
  100 is refused, so the result is always 0–100. 刪除 removes the last digit, and 確定 jumps.
- Focus starts on 1, as upstream; pressing 確定 straight away keeps the current position. On touch
  boards a key can be tapped.
- Example, jump to 57 %: `DOWN RIGHT ENTER DOWN LEFT ENTER DOWN RIGHT RIGHT ENTER`.

## 關於 (About) — Settings › 系統

- The last row of 系統: from the tab row, `UP` then `ENTER`.
- Shows 裝置 (Xteink X3 / X4C), 韌體 (version, as in the Settings header), 記憶卡容量, 已使用 and
  可用空間.
- The figures come from `HalStorage::getSpace()`, which shows 載入中 first because the
  free-cluster count can take seconds. All three rows read 無法讀取 instead of a wrong number when
  the card reports no capacity, more free space than capacity, or no free-cluster count.
- Labels are translated. Upstream keeps them in English for support screenshots.
- `BACK` or `ENTER` returns.

## Checks

- `test/cp21_ux` (host) covers:
  - which families are offered and the heap limits;
  - default and absent UI-font cases;
  - every Controls key's group;
  - the side-button mapping in all four orientations, with the setting off and on;
  - keypad digits, the 0–100 limit, delete and focus wrapping;
  - SD figures, including unreadable or implausible values and large cards.
- `scripts/check_zh_tw_embedded_glyphs.py --asset <OrbitInkKai-*.oief>` (run by both Nightly CI
  build jobs on the pinned asset) checks that every
  code point of every CJK-containing zh-TW string has a glyph in the embedded font.
