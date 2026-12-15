# zh-TW images with an embedded font (opt-in, local test images)

The standard X3 and X4C zh-TW images read Chinese only with the seven
`GuanKiapTsingKhai_{14,18,20,22,24,26,28}.cpfont` files on the SD card (see
[x3-zh-tw-custom.md](x3-zh-tw-custom.md)). The **embedded variant** carries the font in
the image instead. A blank SD card boots straight into the Traditional Chinese UI and
reads Chinese EPUBs: no fonts folder, network, copy or download is needed.

This variant is for local owner test images. It is never a release: the release scripts
refuse the build variable, and CI does not set it.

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
  RAM. It is freed with the other font caches before TLS, and it shrinks to a single glyph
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

- Host tests: `EmbeddedFontTest` covers the format, codec, scaler and cache. Set
  `ORBITINK_EMBEDDED_FONT_ASSET` (and `ORBITINK_EMBEDDED_FONT_CORPUS`) to also check every
  glyph at every size and to run the benchmark. `VectorFontPolicyTest` and
  `zh_tw_custom_profile_tests` cover the registry and profile rules.
- Simulator: `CROSSFADE_SIM_ZH_TW_FONTS=<fonts dir> python3 scripts/sim_embedded_font_smoke.py --no-build`
  runs blank card, reader, legacy setting, partial, complete package, upgrade, user choice
  and the corrupt-file cases. With `--plain`, against `simulator_x3_zh_tw` built without the
  asset, it runs the rollback cases above.
