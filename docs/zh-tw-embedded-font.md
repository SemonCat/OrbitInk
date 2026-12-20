# zh-TW images with an embedded font

The standard X3 and X4C zh-TW images read Chinese only with the seven
`GuanKiapTsingKhai_{14,18,20,22,24,26,28}.cpfont` files on the SD card (see
[x3-zh-tw-custom.md](x3-zh-tw-custom.md)). The **embedded variant** carries the font in
the image instead. A blank SD card boots straight into the Traditional Chinese UI and
reads Chinese EPUBs: no fonts folder, network, copy or download is needed.
Each board can additionally download a higher-quality font once, see [zh-tw-hq-font.md](zh-tw-hq-font.md);
the embedded font stays the offline fallback.

Nightlies after build 4501 embed only the **UI subset** of OrbitInk Kai (899 glyphs, 58,020 bytes
instead of 1,092,536): enough for every fixed zh-TW UI string, not for book text. See
[Nightly after 4501: the UI subset](#nightly-after-4501-the-ui-subset).

## Who builds and signs it

- **Paired Nightly: embedded by default.** Nightlies after build 4002 up to build 4501 embed the
  exact OrbitInk Kai asset of the reviewed 1.4.0 stable images, taken from a pinned public input (see
  [Nightly: the pinned public input](#nightly-the-pinned-public-input)). Every X3 and X4C Nightly
  that CI builds after 4501 embeds only the pinned UI subset cut from that same asset, never the
  full asset (see [Nightly after 4501: the UI subset](#nightly-after-4501-the-ui-subset)).
  Nightly build 4002 and every earlier Nightly are ordinary images without the font.
- **Everything else stays plain.** A plain `pio run`, and the release scripts without
  `--nightly-kai`, build exactly the ordinary images. The release scripts refuse the build
  variable unless `--nightly-kai` names the pinned asset and the configured channel is the
  board's Nightly; without the option, an image that contains the asset is refused too. CI never
  builds, stages or publishes a stable image; its only stable signing is the reviewed one-shot
  manifest job below.
- **SD-card releases.** The owner may publish an embedded image built locally from a tagged
  commit as an independent GitHub release for SD-card installation (Settings → SD card firmware
  update, or the X4C recovery screen), as was done for the embedded build of `9f4f4c3`.
- **Reviewed stable exceptions.** An embedded image gets a signed OTA manifest only from a
  one-shot job in `.github/workflows/orbitink.yml` written for that exact image after review.
  The job pins each image's SHA-256 and runs only when SemonCat dispatches it on main with the
  exact version and `RELEASE`, in the protected `orbitink-stable` environment with read-only
  access. It checks every digest before the signing key is available and uploads only the
  signed manifests as an Actions artifact. It never publishes a release or moves a channel;
  the owner does that afterwards. The exceptions are:
  - X4C b2: `firmware.bin` of release `orbitink-x4c-b2` (the earlier `x4c-stable-b2` job);
  - the proposed dual 1.4.0 stable (`dual-stable-140`): X3 `orbitink-b3501` and X4C
    `orbitink-x4c-b3`.

  Any other image, including a rebuild with a different digest, needs its own review and job.

## Nightly: the pinned public input

The Nightly asset is not built or committed. It is cut out of a public, immutable release image
that already embeds it: the reviewed X3 1.4.0 stable image (the X4C image `orbitink-x4c-b3`
carries the same bytes). Nothing reads a mutable "latest" URL.

| | |
|---|---|
| Source | `https://github.com/SemonCat/OrbitInk/releases/download/orbitink-b3501/OrbitInk-1.4.0-x3.bin` |
| Source size / SHA-256 | 6,392,896 bytes, `aa367b5ec95bf2e541dbb1ed7472a19f110bc568f409a62e061456394b0f3513` |
| Asset | `OrbitInkKai-a6dffac61a87.oief`, bytes 259432 to 1351967 of the source |
| Asset size / SHA-256 | 1,092,536 bytes, `a6dffac61a870c51dfb406906c16edd065da2e543a826bba7aff87213e140ea9` |
| Licence | `licenses/OrbitInkKai-OFL.txt`, SHA-256 `7b837ae8c5b2068e163f90b89396d1ee5b2db550fd1fd3d87993abaf57074538` |

Reproduce it (the source must be verified whole before anything is read from it):

```sh
python3 scripts/orbitink_kai.py fetch --out-dir <dir outside the checkout>
# or offline, from a copy of the same file downloaded by hand:
python3 scripts/orbitink_kai.py extract --source OrbitInk-1.4.0-x3.bin --out-dir <dir>
# or by hand:
sha256sum OrbitInk-1.4.0-x3.bin          # aa367b5e...0f3513
dd if=OrbitInk-1.4.0-x3.bin of=OrbitInkKai-a6dffac61a87.oief bs=1 skip=259432 count=1092536
sha256sum OrbitInkKai-a6dffac61a87.oief  # a6dffac6...3e140ea9
```

The same bytes are published by themselves as
`https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-base-v1/OrbitInkKai-a6dffac61a87.oief`,
and a device keeps its copy at `/fonts/OrbitInkKai/OrbitInkKai-a6dffac61a87.oief` on the SD card
(how the firmware obtains and uses it: [zh-tw-hq-font.md](zh-tw-hq-font.md)). That copy is the
same pinned size and SHA-256; the Nightly build never downloads it from there.

## Nightly after 4501: the UI subset

Nightly images after build 4501 link a subset of the asset above, pinned in
`scripts/orbitink_kai_ui.json` (generated, never edited by hand):

| | |
|---|---|
| Asset | `OrbitInkKai-2c1c55edd400.oief`, 58,020 bytes (5.3% of 1,092,536) |
| SHA-256 | `2c1c55edd400cd270a229104bac5d50f0dc7ffb4a6ff1515cef0998eb26ed0eb` |
| Glyphs | 899 of 16,313 (the limit is fewer than 3,000) |
| Cut from | `OrbitInkKai-a6dffac61a87.oief` above, after its whole-source and asset digests verify |

It is the same font, not a new rendering: same family name (`OrbitInkKai`), master size, line
metrics and probability table, and each kept glyph's box, advance and coded bits are copied
verbatim, so every kept glyph decodes and renders bit for bit as in the full asset (including the
X4C 2-bit reader path). Only the code point map, records and stream offsets are rebuilt, in exactly
the packer's layout: from all 16,313 glyphs the same writer reproduces the full asset byte for byte.
Its font ids differ from the full asset's (they hash the content), so section caches never mix them.

The code point set is derived from the checkout, then kept where the full asset has a glyph:

- every code point of every string in `lib/I18n/translations/chinese-traditional.yaml` (including
  `_language_name`) and `lib/I18n/translations/english.yaml` (gen_i18n.py's fallback for any key
  zh-TW lacks);
- every code point of every C/C++ string literal in the tracked files under `src/` and `lib/`,
  except `lib/Epub/` (EPUB entity and text decoding: book content) and the translation files;
- the whole blocks ASCII (U+0020 to U+007E), General Punctuation (U+2000 to U+206F), CJK Symbols
  and Punctuation (U+3000 to U+303F) and Halfwidth and Fullwidth Forms (U+FF00 to U+FFEF).

A string with a CJK code point (`utf8IsCjkCodepoint`, or the test of
`check_zh_tw_embedded_glyphs.py`) is drawn by the embedded font as a whole, so every one of its code
points must be in the full asset; a missing one stops the derivation. Dynamic text (titles, authors,
book content) is outside the set; [zh-tw-hq-font.md](zh-tw-hq-font.md) describes how the firmware
draws it.

Reproduce, generate or check it (all directories outside the checkout):

```sh
python3 scripts/orbitink_kai.py fetch --out-dir <dir>
python3 scripts/orbitink_kai.py subset --base <dir>/OrbitInkKai-a6dffac61a87.oief --out-dir <dir2>
#   prints <dir2>/OrbitInkKai-2c1c55edd400.oief; refuses unless it is exactly the pinned subset
python3 scripts/orbitink_kai.py check-subset --asset <dir2>/OrbitInkKai-2c1c55edd400.oief \
    --base <dir>/OrbitInkKai-a6dffac61a87.oief   # pin, checkout coverage and a byte-exact rebuild
python3 scripts/orbitink_kai.py check-firmware --nightly --firmware firmware.bin
```

**When translations or fixed UI strings change.** If a change adds or drops a code point,
`subset` (CI's step), `--nightly-kai` and the offline test `CommittedUiPin` in
`scripts/test_orbitink_kai.py` fail and name the code points. Refresh the pin and commit it with the
change:

```sh
python3 scripts/orbitink_kai.py subset --base <dir>/OrbitInkKai-a6dffac61a87.oief --out-dir <dir2> --refresh
git add scripts/orbitink_kai_ui.json   # new name, digest, size and code points; review the diff
```

Rewording with characters already in the set needs no refresh. CI never refreshes the pin.

Then build a Nightly image as CI does: with `platformio.local.ini` naming the board's Nightly
channel (`x3_ota_channel = orbitink-x3-nightly`, `x4c_ota_channel = orbitink-x4c-nightly`), run
`python3 scripts/release_x3_zh_tw.py --cold --nightly-kai <dir2>/OrbitInkKai-2c1c55edd400.oief` or
`python3 scripts/release_x4c_zh_tw.py --nightly-kai <same path>`. Each corresponding-source archive
records this input under `embedded_font` in `SOURCE-PROVENANCE.json` (the subset pin and the full
asset with its public source) and contains this page, `scripts/orbitink_kai.py`,
`scripts/orbitink_kai_ui.json`, the translations and sources it is derived from, and the licence.
Neither asset is in the source archive; both come from the pinned release above.

Checks, all fail closed (`scripts/orbitink_kai.py`, `scripts/orbitink_ci.py`):

- before the build: the full asset has the pinned name, size and SHA-256 (after the whole source
  image); `subset` rederives the set from the checkout and requires exactly the pinned code points
  and digest; `scripts/check_zh_tw_embedded_glyphs.py --asset` confirms on the subset that every
  code point of every CJK zh-TW UI string has a glyph; `--nightly-kai` requires the subset file's
  pinned name, size and SHA-256, a valid OIEF of exactly the pinned code points, a pin still current
  for the checkout, a path outside the checkout, and the board's Nightly channel; the PlatformIO
  script accepts the variable in a release build only with the marker naming the digest of
  `scripts/orbitink_kai_ui.json`, and only that exact asset (the full asset is refused);
- after the build: the subset is in the image exactly once and the full asset not at all, under the
  Nightly identity;
- staging and again before the signing key is written: the same image check, and the private build
  record names the subset pin at exactly that image offset;
- before signing and again before anything is uploaded, on the public release files only
  (`publish` never reads the private staging record): the image contains the subset exactly once
  and no full asset, `SOURCE-PROVENANCE.json` is for this image and names the subset pin at that
  offset, the source archive carries the licence, `scripts/orbitink_kai.py`,
  `scripts/orbitink_kai_ui.json` and this page, and the licence (staged, at the top of the ZIP and
  under `licenses/project/licenses/` in it) is the reviewed text; the ZIP's copy of the source
  archive must equal the published one.

The size, target, board, build, version and SDK checks, the paired publication and every
legacy URL are unchanged. Plain builds contain neither asset; stable images keep their own
reviewed path (above), unchanged.

## Shipping the notices

Every GitHub release that carries an embedded image, whether for SD installation or behind a
signed manifest, carries next to `firmware.bin` and its SHA-256:

- `OrbitInkKai-OFL.txt` (from `licenses/`): the SIL Open Font License 1.1 text with the copyright
  and Reserved Font Name notices of GuanKiapTsingKhai, and the statement that OrbitInk Kai is a
  modified, renamed version;
- a note that the font is OrbitInk Kai (not GuanKiapTsingKhai) and that the font may be used,
  modified and redistributed only under that licence, never sold by itself.

Each paired Nightly release does this automatically: `OrbitInkKai-OFL.txt` is a release asset
listed in `SHA256SUMS`, it is at the top of `orbitink.zip` / `orbitink-x4c.zip` and under
`licenses/project/licenses/`, and the release body ends with the fixed note. The `nightly` and
`x4c-nightly` pointer releases carry only manifests, so that note points to each board's build
release (`orbitink-bN`, `orbitink-x4c-bN`) for the licence and the corresponding source.

An OTA install downloads only the manifest and `firmware.bin`, so these files must be on the
release before any channel points at it.

## Where a signed manifest takes effect

Signing changes nothing on devices. Publishing does. Both boards' stable manifests now sit on
one shared release that GitHub marks **Latest**, staged as a verified pair by
`scripts/orbitink_ci.py stage-latest` (see
[orbitink-channels.md](contributing/orbitink-channels.md#shared-latest-release-x3-and-x4c)):
`manifest.json` for the X3, `manifest-x4c.json` for the X4C. Marking a release Latest offers
it to both boards, so promote only a release that carries both manifests. Never mark an
X4C-only release Latest: X3 devices would find no X3 manifest and get no stable update.

- **X3 stable** reads `manifest.json` from Latest. Firmware from the next release onward uses
  `…/OrbitInk/releases/latest/download/manifest.json`; installed 1.4.0 and older keep using
  `…/BookOrbit-X3/releases/latest/download/manifest.json`, redirected to the same release.
- **X4C stable**, firmware from the next release onward, reads `manifest-x4c.json` from Latest.
  Installed X4C 1.4.0 and older keep reading only the fixed `x4c-stable` release
  (`…/OrbitInk/releases/download/x4c-stable/manifest.json`), where Latest has no effect.
  Upload the same signed X4C manifest there as well; the staged `x4c-stable/manifest.json` is
  that copy.

## The font

- **OrbitInk Kai** (family id `OrbitInkKai`) is a modified version of GuanKiapTsingKhai
  v1.20 by Tony Huang, under the SIL Open Font License 1.1.
- It is renamed because the original reserves the names "原俠" and "GuanKiap". Licence and
  attribution are in [licenses/OrbitInkKai-OFL.txt](../licenses/OrbitInkKai-OFL.txt);
  ship that file with every image built this way.
- What it contains (the full asset; Nightlies after 4501 carry the UI subset above):
  - every code point of the seven `.cpfont` files (16,313 glyphs) plus the zh-TW UI strings;
  - one 1-bit master at 44 px per em, compressed to about 1.09 MB;
  - a per-glyph scaler on the device for all seven sizes, with no SD or PSRAM needed.
- The bitmap cache is about 24 KB for the reader size and 8 KB for the UI size, in internal
  RAM (on the X4C reader size: 48 KB of 2-bit glyphs, which malloc places in PSRAM when present,
  see below). It is freed with the other font caches before TLS, and it shrinks to a single glyph
  under memory pressure.
- To make room, the built-in Noto Serif and Noto Sans lose their italic and bold-italic
  styles. Italic text uses the upright styles; every family and size stays.

## Building

```sh
# 1. Build the asset privately, outside the source tree (never commit it):
python3 scripts/embedded_font/build_embedded_font.py \
    --ttf <GuanKiapTsingKhai.ttf> --expect-sha256 <sha256 of that file> \
    --corpus <dir with GuanKiapTsingKhai_*.cpfont> --out-dir <private dir>
#    It writes OrbitInkKai-<sha12>.oief, manifest.json and OrbitInkKai-OFL.txt.
#    The same inputs always give the same bytes.

# 2. Build the images with it:
ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET=<private dir>/OrbitInkKai-<sha12>.oief \
    pio run -e x3_zh_tw_custom -e x4c_zh_tw_custom
ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET=... PLATFORMIO_BUILD_FLAGS='-Wno-narrowing -lssl -lcrypto' \
    pio run -e simulator_x3_zh_tw
```

- Only `x3_zh_tw_custom`, `x4c_zh_tw_custom` and `simulator_x3_zh_tw` honour the variable.
- Without the variable, the images behave exactly as before.
- Partitions, the size cap, the OTA board identity and the SDK pins are unchanged.

## X4C reader: 2-bit glyphs, 20 pt, line spacing

The X3 profile's reader settings (28 pt, text AA off, the font's own line advance) were made for
the X3 and the SD package. On the X4C they enlarge the 44 px master 1.33x to 58 px, about 7.5
characters on a portrait line, thresholded to one bit: ragged strokes on cramped lines (the Kai's
line advance is exactly 1.0 em). The X4C embedded image now reads like this instead:

- **Real coverage.** The X4C reader size keeps the scaler's coverage as 2-bit levels (the `.cpfont`
  converter's 25/50/75% quarters for the area downscale; 0.30/0.55/0.80 for the bilinear upscale)
  and reports `is2Bit`, so the reader's text AA -- the X4C one-pass base + gray refresh ported from
  CrossPoint 2.1.0, the same pipeline CrossPoint uses for its 2-bit fonts -- draws gray along every
  stroke edge. Level 1 is exactly the old 1-bit ink test, so the B/W pass, and every page with text
  AA off, is pixel-identical to the 1-bit font: a crisp fallback, never bolder or thinner. Over the
  real asset, every glyph at every reader size matches bit for bit, and about 38% of its inked
  pixels become gray. The UI sizes, the X3 and the simulator stay 1-bit; metrics, font ids and
  section caches do not depend on the depth.
- **Near-native size.** 20 pt is 41.7 px, a slight area downscale of the 44 px master, about 10.5
  characters per line. All sizes 18-28 stay selectable.
- **Leading.** Line spacing 1.35x (the "very wide" step), since the Kai has no built-in leading.
- **Memory.** The reader cache holds the same glyph count at twice the bits (48 KB). Above the S3's
  4 KiB malloc threshold, `CONFIG_SPIRAM_USE_MALLOC` puts it in PSRAM when present and falls back to
  internal RAM, then to the existing halving down to one glyph.
- **Existing devices.** Once, on the first X4C embedded boot after this change (and on a fresh
  install, after the latency profile): only when every value is still the old profile default --
  the profile chose OrbitInk Kai and it is still the reader font, 28 pt, text AA off, Normal
  spacing -- it moves to 20 pt, AA on and 1.35x and reloads the reader font. Any other value is a
  user choice and nothing changes; the step is recorded (`zhTwX4cReaderProfileApplied`) and never
  reapplied, also if the user later goes back to 28 pt. X3 images and images without the font never
  run or record it. The SD package's defaults are unchanged.

## SD fonts still win

| On the card / in settings | What is drawn |
|---|---|
| Nothing (blank card) | The profile applies once with OrbitInk Kai. |
| All seven `GuanKiapTsingKhai` files, loading | The profile uses them, as in the standard image. |
| Some of the files | Real files at their sizes; OrbitInk Kai at the missing sizes. |
| Seven names, but a file does not load (corrupt) | OrbitInk Kai for that size. The files are never changed or deleted. |
| Settings name `GuanKiapTsingKhai`, files gone | Read at the stored size with OrbitInk Kai; the setting is kept. |
| Complete package added after the profile chose OrbitInk Kai | The package replaces it once, after its reader and UI sizes load. |
| OrbitInk Kai picked by the user (settings list, reader text settings or web settings, including picking it again) | Kept, even with the package present. A size change alone does not count as picking. |
| Any other SD, vector or built-in font | Unchanged. The UI's Chinese falls back to OrbitInk Kai when that font has none. |

Section caches never cross variants: the embedded font ids hash the asset, and the
built-in font ids in this variant hash only the styles it links.

## Going back to an image without the font

Settings saved by an embedded image select `OrbitInkKai`. Moving between the 1.4.0 stable
images and the Nightlies built from this change keeps the font. Nightly 4002 and earlier
Nightlies, and local builds without the asset, do not have it. On such a zh-TW image (built from
this change or later without the asset, the standard `zh_tw_custom` image):

- Chinese UI: switches to English, clears the selection and marks the zh-TW profile as not
  applied. When the complete `GuanKiapTsingKhai` package is on the card and its reader and UI
  sizes load, the profile applies from it on the same boot (also when OrbitInk Kai was picked by
  hand). Otherwise the UI stays English, the profile is retried every boot, and an embedded image
  flashed later applies OrbitInk Kai again.
- Any other language: kept, as is the applied profile; only the selection is cleared and the
  built-in font is used.
- Theme, Home, Journal, performance and every other setting are left as they are. A real SD
  family named `OrbitInkKai` is loaded as usual.

Older images, such as `430d57c` and earlier, do not know about this. With Chinese selected they
clear the font but keep the Chinese UI, which then has no glyphs on every boot, even after the
package is restored. Before flashing one of them, either choose English under Settings, or put
back the `.crosspoint/crossfade-settings.json` from before the embedded image and copy the
complete package to `/fonts/GuanKiapTsingKhai/`.

## Checks

- Host tests: `EmbeddedFontTest` covers the format, codec, scaler and cache, and the 2-bit glyphs
  (B/W identity, edge gray, renderer packing; with the asset, every glyph at every reader size).
  `zh_tw_custom_profile_tests` covers the X4C reader step. Set
  `ORBITINK_EMBEDDED_FONT_ASSET` (and `ORBITINK_EMBEDDED_FONT_CORPUS`) to also check every
  glyph at every size and to run the benchmark. `VectorFontPolicyTest` and
  `zh_tw_custom_profile_tests` cover the registry and profile rules.
- Simulator: `CROSSFADE_SIM_ZH_TW_FONTS=<fonts dir> python3 scripts/sim_embedded_font_smoke.py --no-build`
  runs blank card, reader, legacy setting, partial, complete package, upgrade, user choice
  and the corrupt-file cases. With `--plain`, against `simulator_x3_zh_tw` built without the
  asset, it runs the rollback cases above.
