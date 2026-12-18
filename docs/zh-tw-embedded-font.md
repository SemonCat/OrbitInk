# zh-TW images with an embedded font (opt-in)

The standard X3 and X4C zh-TW images read Chinese only with the seven
`GuanKiapTsingKhai_{14,18,20,22,24,26,28}.cpfont` files on the SD card (see
[x3-zh-tw-custom.md](x3-zh-tw-custom.md)). The **embedded variant** carries the font in
the image instead. A blank SD card boots straight into the Traditional Chinese UI and
reads Chinese EPUBs: no fonts folder, network, copy or download is needed.

## Who builds and signs it

- **Ordinary builders and CI never build or sign it.** The release scripts refuse the build
  variable, CI does not set it, and the ordinary nightly and stable jobs never sign a manifest
  for it. Standard X3 and X4C builds stay without the font.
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

## Shipping the notices

Every GitHub release that carries an embedded image, whether for SD installation or behind a
signed manifest, carries next to `firmware.bin` and its SHA-256:

- `OrbitInkKai-OFL.txt` (from `licenses/`): the SIL Open Font License 1.1 text with the copyright
  and Reserved Font Name notices of GuanKiapTsingKhai, and the statement that OrbitInk Kai is a
  modified, renamed version;
- a note that the font is OrbitInk Kai (not GuanKiapTsingKhai) and that the font may be used,
  modified and redistributed only under that licence, never sold by itself.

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
- What it contains:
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

Settings saved by an embedded image select `OrbitInkKai`. On a zh-TW image built from this
change or later without the asset (the standard `zh_tw_custom` image):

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
