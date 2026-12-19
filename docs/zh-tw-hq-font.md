# zh-TW high-quality font (download once per board)

The embedded OrbitInk Kai keeps every zh-TW image readable offline. On top of it, each board can
download one fixed high-quality font package and read with it:

| Board | Family folder | Files |
|---|---|---|
| X3 | `OrbitInkKaiHD` | `OrbitInkKaiHD_{14,18,20,22,24,26,28}.cpfont` (2-bit v4, public charset; 14 pt is the UI size only) + `OrbitInkKaiHD-OFL.txt`, about 52 MB |
| X4C | `KaiVector` | `GuanKiapTsingKhai.ttf` (original V1.20, vector path) + `KaiVector-OFL.txt`, about 14 MB |

- Source: `https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-v1/<basename>`.
- No manifest is downloaded. Names, lengths and SHA-256 are compiled in
  (`lib/CustomZhTwProfile/ZhTwHqFont.h`). A new font release needs a new firmware.
- Downloads use the OTA's bounded GitHub fetch (`ota_fetch`): https on the GitHub hosts only, an
  exact Content-Length, no chunked bodies, a 20 s idle timeout, and the watchdog fed. Font caches are
  released before every TLS connection. TLS peers are not verified, as in every request this firmware
  makes; the compiled-in SHA-256 is what authenticates the bytes.

## When it runs

- **Automatically, once:** on the first Home entry of a boot that shows the splash: a cold boot
  (every install or upgrade restarts this way) or a power-button wake from a sleep outside the
  reader. It never runs on a reader Quick Resume, a silent restart, Safe Home, recovery, a crash
  report, after a crashed reader, with Back held, or while the X3 battery guard warns. A boot
  that resumes a book does not start it, and the first-run BookOrbit guide comes first.
  - It runs only when the reader font is still the profile's **managed default**: the embedded
    OrbitInk Kai that the zh-TW profile chose and the user never changed.
  - `zhTwHqFontAutoDone` is saved before any network use, so it never repeats (not after a skip,
    a failure or a crash either).
  - With a saved Wi-Fi network, it connects and downloads by itself. A progress screen shows the
    file, bar and MB, and Back cancels. Without a saved network, it asks first: Confirm connects
    (network list), Back skips.
  - Back is read while files are checked and while data arrives. During a TLS connect or a
    stalled transfer (up to the 20 s idle timeout) it takes effect only once data flows again or
    the request ends, so hold Back until "正在停止..." appears.
- **From Settings, any time:** Settings → Reader → 高畫質中文字型 (zh-TW builds whose board
  has a package). This is the retry, and the way for every other user to install the font.

## What it changes

- Files go to the hidden staging folder `/.crosspoint/hqfont/` (`<name>.part` while downloading).
  Each file is read back from the card and checked for exact length and SHA-256. Only then is it
  renamed into the staging folder, and finally into `/.fonts/<Family>/` (or `/fonts/` when that is
  the card's only font root).
- Files already in the family folder that match are reused, so nothing is downloaded twice. A
  different file with a package name is never overwritten or deleted: the run stops with "已有不同的同名檔案".
  On the X4C, another vector font in `KaiVector/` stops it too. An existing manual `KaiVector` with
  the same TTF and an `OFL.txt` is reused as is. `KaiVector-OFL.txt` is added next to it.
- Before Wi-Fi starts, the card must have room for what is still to download (partial files
  count as already there) plus 4 MiB. Otherwise the run stops with "記憶卡空間不足" and the space
  needed; a card that reports no usable size stops with "記憶卡寫入失敗". Files already verified
  on the card install without this check.
- Verified files and partial downloads stay staged. Retry continues each partial file with an
  exact HTTP Range (206) request. The file starts over once only when the server refuses the
  range (a 200, a 206 of another range, or 416). Any other error, such as a dropped connection,
  403, 429 or 5xx, keeps the partial file for the next retry.
- **Activation** happens only for the managed default. The reader font becomes the package family,
  `zhTwHqFontAuto` is set, and text AA is turned on (the user can turn it off). Point size, line
  spacing, UI font and every other setting stay. A font the user picked (including OrbitInk Kai
  picked again, a legacy `GuanKiapTsingKhai` package, an existing `KaiVector` or any custom or
  built-in font) is kept. The done screen then says the font can be picked as the reader font.
- After a successful run, or any run that started Wi-Fi, leaving the screen restarts silently to
  Home. That frees the TLS heap and loads the font through the normal boot path.
- If the applied HQ family later disappears from the card or does not load, embedded images read
  with OrbitInk Kai again as the managed default (`SdCardFontSystem::begin`). Settings can apply
  the HQ font again.
- OTA channels, update URLs and the embedded font are unchanged.

## X3 memory notes

- The HQ family loads through the same `SdCardFontManager` path as `GuanKiapTsingKhai`. It has the
  same charset, so its interval tables are the same size (about 16.7 KB per resident style; reader
  and the shared 14 pt UI size).
- Glyph bitmaps are 2-bit, so each cached glyph takes twice the bytes. The page glyph arena already
  shrinks to the largest free block (`glyphArena::retryCapacity`) and spills into the overflow
  ring, so a tight heap means more SD reads, not a failed page. Measure reader page-turn latency and
  free heap on hardware before shipping.
- The download itself runs with Wi-Fi up and the reader font unloaded. Its working memory is the
  `ota_fetch` client (about 3 KB parser and a 4 KB buffer) plus a 4 KB hash buffer.

## Checks

- `zh_tw_custom_profile_tests` (`ZhTwHqFontTest.cpp`) covers the package contract, the managed and
  auto-run rules, file classification, the free-space and range-refusal rules and the source
  wiring. Set
  `ORBITINK_HQ_FONT_MANIFEST=<manifest.tsv>` to compare the compiled-in values with the release
  manifest (`basename size sha256` per line).
- Every zh-TW UI string, including the new ones, has glyphs in all seven `OrbitInkKaiHD` files and
  in the public charset (so also in the embedded font).
- Simulator: there is no network, so the download step reports a network error. Files placed in
  `/.crosspoint/hqfont/` or the family folder beforehand exercise inspect, commit and activation.
