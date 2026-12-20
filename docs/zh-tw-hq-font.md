# zh-TW high-quality font (download once per board)

The embedded OrbitInk Kai keeps every zh-TW image readable offline (images that embed only its UI
subset read book text with the basic Chinese font on the card, see below). On top of it, each board
can download one fixed high-quality font package and read with it:

| Board | Family folder | Files | Release |
|---|---|---|---|
| X3 | `OrbitInkKaiHD` | `OrbitInkKaiHD_{14,18,20,22,24,26,28}.cpfont` (2-bit v4, public charset; 14 pt is the UI size only) + `OrbitInkKaiHD-OFL.txt`, about 52 MB | `orbitink-fonts-v1` |
| X4C (current) | `KaiPixel` | `KaiPixel_{10,12,14,16,18,20,22,24,26,28}.cpfont` (2-bit v4, 4 styles, 22,551 codepoints) + `KaiPixel-OFL.txt`, 345,092,986 bytes (about 329 MiB) | `orbitink-fonts-v2` |
| X4C (legacy, kept) | `KaiVector` | `GuanKiapTsingKhai.ttf` (original V1.20, vector path) + `KaiVector-OFL.txt`, about 14 MB | `orbitink-fonts-v1` |

- Source: `https://github.com/SemonCat/OrbitInk/releases/download/<release>/<basename>`. Both
  releases are immutable. The X3 and KaiVector keep `orbitink-fonts-v1`; only the X4C KaiPixel
  package uses `orbitink-fonts-v2`.
- No manifest is downloaded. Names, lengths and SHA-256 are compiled in
  (`lib/CustomZhTwProfile/ZhTwHqFont.h`). A new font release needs a new firmware.
- Downloads use the OTA's bounded GitHub fetch (`ota_fetch`): https on the GitHub hosts only, an
  exact Content-Length, no chunked bodies, a 20 s idle timeout, and the watchdog fed. Font caches are
  released before every TLS connection. TLS peers are not verified, as in every request this firmware
  makes; the compiled-in SHA-256 is what authenticates the bytes.

## Basic Chinese font (UI-subset images)

Nightly images embed only the UI subset of OrbitInk Kai (every fixed zh-TW UI string, fewer than
3,000 glyphs; see [zh-tw-embedded-font.md](zh-tw-embedded-font.md)). Book text needs the full
OrbitInk Kai, which these images read from the SD card. Legacy images that embed the full font,
and plain images without it, behave as before and never use this file.

| | |
|---|---|
| File on the card | `/fonts/OrbitInkKai/OrbitInkKai-a6dffac61a87.oief` (exactly this path) |
| Size / SHA-256 | 1,092,536 bytes, `a6dffac61a870c51dfb406906c16edd065da2e543a826bba7aff87213e140ea9` |
| Download | `https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-base-v1/OrbitInkKai-a6dffac61a87.oief` |

It is the exact asset of the earlier full images, so rendering, metrics, font ids and section caches
are those of the full embedded font. Name, size and SHA-256 are compiled in
(`lib/CustomZhTwProfile/ZhTwBaseFont.h`).

**How it gets onto the card** (the first that applies):

1. **Offline copy.** Copy the file to the path above with a computer. At the next boot it is checked
   (SHA-256, about a second, once) and used.
2. **Upgrade from a full image.** On the first boot after an OTA from a full image (such as Nightly
   4501), the previous app slot still holds the asset. While the card has no usable copy (missing or
   failing its check), the firmware looks for it at the 4501 offsets (X3 262688, X4C 288576), else by
   scanning the slot for its header. The slot is only read. The bytes must match the pinned SHA-256
   in flash before anything is written. They are then written to the staging folder, checked again
   from the card and moved into place like a download. Nothing is downloaded, and only the staging
   file and the pinned name are written. The card needs the file size plus 4 MiB free.
   `zhTwBaseFontRecoveryDone` is saved before each attempt, so a crash or power loss during one
   never repeats it. A slot without the asset is scanned once. When the asset was found but the card
   failed (full, a write or check error), the marker is cleared and the next boot tries again, as
   long as that slot still holds it.
3. **Download.** On the first armed Home (`zhTwBaseFontAutoDone`, saved before any network use),
   a subset image without the font offers it before the optional HQ font. The screen shows the size
   and the offline copy path. Confirm connects and Back skips. It never connects or counts down by
   itself, even with a saved network, so a wake never brings up Wi-Fi uninvited. The HQ offer waits
   for a later boot. **Settings → Reader → 中文字型** is the retry; it also checks a copied file. Downloads
   use the HQ installer: staging, resume, free-space check and the TLS rules below.

**Without it** the UI stays fully readable from the embedded subset, and no setting is lost:

- The zh-TW profile still applies on a blank card. The reader font setting is OrbitInk Kai (or keeps
  `GuanKiapTsingKhai`, KaiPixel and every other choice), but OrbitInk Kai does not load for book
  text. The subset never stands in for book text. Books read with the built-in font this boot, and
  the selection stays for when the font is there.
- Opening an EPUB or TXT book shows the same offer as a prompt (download or offline copy), at most
  once per boot. Back at the offer declines it (`zhTwBaseFontPromptDeclined`) and opens the book
  with the built-in font; the book stays open. After Confirm, Back at the network list also records
  the decline, but leaving the Wi-Fi screen currently restarts the device to Home (the book is not
  reopened). After a decline, later opens and wakes into the book do not ask again. Settings → Reader → 中文字型 stays the retry. The decline is
  cleared once the font is attached, so a font that later goes missing is prompted for once more.
  A Home skip is not a decline: the first open of a book still asks. BMP and XTC need no font and
  are not prompted.
- A `GuanKiapTsingKhai` selection whose size has no file of its own (a partial package) or does not
  load is treated like OrbitInk Kai: family and size are kept, the book reads with the built-in font
  and the prompt explains why. The size list still shows the seven sizes, which the font serves once
  it is on the card.
- The font screens close on a key press (skip, cancel, done, or Back at the network list) but leave
  only on the frame of the release, so neither the release nor a held key's long-press reaches the
  book that opens next, the screen underneath or Home. The next key press belongs to the next screen.
  (After the network list, the Wi-Fi exit restarts the device to Home, as every Wi-Fi screen does.)
- Book titles and authors in the UI use the SD font when it is attached, else the subset (where
  characters outside the subset are not drawn).

**Runtime.** The file is read in place with bounded memory. The X3 never holds the 1 MB asset in RAM:

- the cmap, rank and advance tables stay resident (about 8.6 KB);
- the probability table is the embedded subset's (checked equal at boot);
- each glyph's 8-byte record and its code (at most a few hundred bytes) are read when first needed;
- the reader size keeps more glyph metrics than bitmap cells, about 33 bytes each, found through a
  256-bucket index. The slot count is the cells times the smallest factor that reaches 192, reduced
  by whole groups of cells to fit 255 (176 to 248 at the measured sizes). X3 28 pt: 46 cells and
  230 slots, about 7.6 KB plus the index. X4C 20 pt: 88 cells and 176 slots. A chapter's repeated
  characters are measured from RAM. A 144-character passage (126 distinct characters) repeated 30
  times costs 79 card reads instead of 2,400 (28 pt) and 2,370 (20 pt); 500 different characters
  still cost 462. Flash-backed fonts and UI sizes keep their old slot count.

Subset glyphs, which cover every UI string, come from flash first with no card access. The file
stays open, and reads are serialized. A failed read (card removed, damaged sector) leaves that
glyph missing and nothing else, and the fixed UI stays readable from flash. The file is attached
only at boot, so a card swapped while running is noticed at the next boot.

**Checks at boot.** A marker `/.crosspoint/basefont.ok` records the SHA-256 check, with the
file's size and FAT modification stamp. A boot whose marker describes the file only checks the
header (size, content hash, name), the resident tables and the probability table. Any other file
(a new copy, another card, a missing marker) is hashed once. A file that fails the check is not
used. The next install moves it to `/.crosspoint/hqfont/<name>.bad` (kept, never deleted) and
fetches it again. Only this content-addressed name is ever replaced. Every HQ package keeps its
"never overwritten" rule.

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

## X4C: KaiPixel replaces KaiVector

KaiPixel is the same GuanKiapTsingKhai V1.20 design, pre-rendered by the X4C's own TTF rasterizer
into one `.cpfont` per reader size (regular, bold, italic, bold italic, 2-bit). It reads like
KaiVector without FreeType work on the device: page glyphs come from the card, not from a
rasterizer. KaiVector is no longer offered for download, but its definition stays in the firmware,
its files are never deleted, and it can still be picked by hand.

- **Who gets it automatically, once** (`zhTwHqFontPixelAutoDone`, its own marker): a device whose
  reader font is still the untouched embedded default and whose v1 automatic run never started,
  and a device whose reader font is the KaiVector the v1 run applied (`zhTwHqFontAuto`; its
  `zhTwHqFontAutoDone` may already be 1). The same first-Home rules apply: a normal cold boot to
  Home only, never on a reader wake. A device that skipped or failed the v1 offer, and every user
  choice (KaiVector picked by hand, any other family, OrbitInk Kai picked again), is left alone;
  Settings → Reader → 高畫質中文字型 installs it for them and is the retry.
- **It shows its size, then starts by itself.** Packages above 64 MiB
  (`ZhTwHqFont::AUTO_ASK_ABOVE_BYTES`) first show the offer screen with the size still to
  download. With a saved Wi-Fi network (and the battery allowing unattended work) the screen also
  says, once, that the download starts by itself in 10 s (`AUTO_START_DELAY_MS`); with no Back
  press by then it connects and downloads as the v1 run did. Confirm starts it at once; Back
  (pressed or held) skips, and the offer does not come back by itself. Without a saved network it
  waits for Confirm and never scans on its own. The Settings entry never shows the offer. The v1
  packages keep downloading on their own as before.
- **Size and conditions.** About 329 MiB, plus a 4 MiB reserve, must be free on the card before
  Wi-Fi starts. The transfer and the read-back check of every file take many minutes on a good
  network (not measured on hardware yet); keep the device charged and on the screen. Back stops
  the run; downloaded parts are kept and the next run resumes them with HTTP Range requests.
  Nothing is downloaded twice, and nothing is checked at boot: files are hashed only during a run
  (a later run re-reads the installed files once to confirm them, which takes a while for 329 MiB).
- **Only with PSRAM.** Each style has 6,125 intervals including codepoints beyond the BMP, more
  than the 4,096 an internal-RAM table allows. The X4C installs a PSRAM allocator at boot
  (`SdFontPsram.h`) and loads such tables (up to 8,192 intervals) from PSRAM only, one table shared
  by every style and size of the family (73.5 KB). Without working PSRAM the package is not
  offered and an installed KaiPixel does not load; there is no internal-RAM fallback.
- **Sizes.** KaiPixel has exactly ten sizes, 10, 12, ... 28 pt, and never more
  (`KAI_PIXEL_MAX_POINT_SIZE`): the size menu offers those even if a vector file is copied into its
  folder. Vector families picked by hand keep every vector size (10 to 36 pt).
- **Activation.** The embedded default becomes KaiPixel with text AA on, as before. A managed
  KaiVector becomes KaiPixel with text AA, size, spacing and every other setting as they were.
  `zhTwHqFontReplacedLegacy` records the switch. Activation never writes the size: a stored 30, 32
  or 36 pt is changed to 28 pt only when KaiPixel actually loads at the next boot. A failed
  install, or a KaiPixel that does not load, leaves the stored size as it was.
- **Fallback.** If the applied KaiPixel is gone or does not load at boot, a device that came from
  KaiVector reads with KaiVector again (still managed, so a later run can apply KaiPixel again),
  and otherwise, or when KaiVector fails too, with the embedded font.
- **A KaiPixel picked by hand is kept.** When it does not load (no PSRAM this boot, a refused
  PSRAM allocation, a damaged file), this boot reads with the embedded OrbitInk Kai (the built-in
  font on an image without it) while the setting keeps KaiPixel and its size; the next boot or
  font change tries KaiPixel again. Only missing files clear it, as for every family.
- **Recognised by name.** The boot fallback and the selection rules identify KaiPixel and
  KaiVector by their family names (`KAI_PIXEL_FAMILY`, `KAI_VECTOR_FAMILY`). The X4C installer
  uses only the KaiPixel package; the v1 KaiVector descriptors and URL stay defined for reference
  but the X4C code never refers to them, and the X3 code never refers to KaiPixel's.
- **Card conflicts.** On the X4C any vector file in `KaiPixel/` that is not part of the package
  stops the run (it would render instead of the `.cpfont` files), as does a different file with a
  package name.

## X4C: cross-page glyph cache (PSRAM)

Each loaded `.cpfont` keeps the glyphs it read from the card (record and bitmap) in one PSRAM block
(`SdGlyphCache.h`): 1 MiB of bitmaps and 4,096 entries for the reader size (about 2,900 glyphs at
20 pt, 1,500 at 28 pt), 192 KiB and 1,024 entries for a UI size. A page, the page after it, a page
turned back to, and on-demand misses copy cached glyphs from PSRAM instead of seeking on the card,
also when consecutive pages share no glyphs. The page arena and next-page preload work as before;
the cache only replaces SD reads.

- Bounded: all caches together hold at most 2 MiB (`GLYPH_CACHE_TOTAL_MAX_BYTES`), and a cache is
  only allocated while at least 2 MiB of the largest free PSRAM block stays free for TTF faces and
  gray planes. When either bound refuses, or the allocation fails, the font reads from SD as
  without the cache and does not retry until the next release.
- Oldest glyphs leave first when it is full (FIFO); a hit does not refresh a glyph.
- Released with the other transient font caches: before every Wi-Fi/TLS session (sync, OTA,
  this installer), for sleep images and dictionaries, on a new load and on unload. The next glyph
  read from SD allocates it again, so the first pages after a wake read from the card.
- Keyed by style and codepoint within one loaded file: another size, another family or a reloaded
  file starts empty. Interval tables, advance tables and the X3 are unaffected; without a PSRAM
  allocator (X3, simulator, X4C without PSRAM) nothing is allocated.
- Trace builds report `render.prewarm_cache` (glyphs, bytes copied from the cache).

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

- `zh_tw_hq_font_pixel_tests` covers the KaiPixel package contract, its auto-run, activation and
  fallback rules, byte accounting and wiring; set `ORBITINK_HQ_FONT_V2_MANIFEST=<manifest.tsv>` to
  compare it with the v2 release. `KaiPixelRegistryTest` discovers the package on an X4C zh-TW
  registry. `SdGlyphCacheTest` covers the PSRAM interval allowance and the glyph cache on the real
  `SdCardFont.cpp`; set `ORBITINK_KAIPIXEL_DIR` to a folder with `KaiPixel_10.cpfont` and
  `KaiPixel_14.cpfont` to load the released files.
  `ZhTwHqFontPixelFixesTest.cpp` (same executable) covers the timed start of the offer, the
  family-name identification, the 28 pt ceiling and the kept hand-picked KaiPixel;
  `KaiPixelSizesTest.cpp` checks the size menu on the real registry; `PsramHeadersTest{SdFirst,
  SdkFirst}` compiles the SDK's `FontPsram.h` with `SdFontPsram.h` in both include orders.
- `zh_tw_custom_profile_tests` (`ZhTwHqFontTest.cpp`) covers the package contract, the managed and
  auto-run rules, file classification, the free-space and range-refusal rules and the source
  wiring. Set
  `ORBITINK_HQ_FONT_MANIFEST=<manifest.tsv>` to compare the compiled-in values with the release
  manifest (`basename size sha256` per line).
- Basic Chinese font: `zh_tw_custom_profile_tests` (`ZhTwBaseFontTest.cpp`) covers the pinned
  file, the recovery, offer, prompt and selection rules, the verified marker, the header scan and
  their wiring. `EmbeddedFontSdTest` covers the external asset on the real `EmbeddedEpdFont.cpp`:
  the same records, codes, bitmaps and font ids as the in-memory font, subset glyphs without card
  reads, failed reads, and missing, truncated, foreign and damaged files. Set
  `ORBITINK_EMBEDDED_FONT_ASSET` to the pinned `.oief` to compare every glyph at every size.
- Every zh-TW UI string, including the new ones, has glyphs in all seven `OrbitInkKaiHD` files and
  in the public charset (so also in the embedded font).
- Simulator: there is no network, so the download step reports a network error. Files placed in
  `/.crosspoint/hqfont/` or the family folder beforehand exercise inspect, commit and activation.
  The basic Chinese font works the same way from `/fonts/OrbitInkKai/`; the simulator has no app
  slots, so it never recovers one.
