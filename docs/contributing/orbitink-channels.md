# OrbitInk update channels

OrbitInk is BookOrbit firmware for Xteink X3 and Xteink X4 Classic (X4C).
This tree derives from CrossFade,
a CrossPoint fork, and also contains the merged CrossInk v1.6.1 base:
`a9898b6c85acfa7e5dbda9ebe255d3f23571afeb` merges
`9914146eeae7b46b300f475a16c32426fc02ec1f`. CrossInk is another
CrossPoint fork. Preserve LICENSE, NOTICE and component notices; the root MIT
license does not replace wolfSSL's GPL obligations.

The combined binary is distributed under GPLv3, selecting the later-version
option in the actual wolfSSL LICENSING file, compatible with the linked
Apache-2.0 JPEGDEC/PNGdec code. LICENSES/COPYING.GPL3 contains the actual GNU
GPLv3 text. Individual source/component licenses and copyright notices remain
in place, including WebSockets LGPL-2.1 and built-in font licenses. Parent must
inspect the full guarded corresponding-source and license set before release.
Installing a locally modified image uses the existing manual SD/web .bin path
and physical confirmation; the release signing private key is not needed for
that path. Hardware bootloader/recovery limitations still require acceptance.

## Device contract

Settings / System / OTA channel persists `otaChannel`: 0 stable (default),
1 nightly (experimental). Missing, invalid, negative, nonnumeric and oversized
stored values select stable. The setting does not flash or fetch anything.
The user must still select Check for updates and confirm installation.
Books, settings and existing fonts stay on SD.

Stable keeps the signed identity `bookorbit-x3`, target `x3-zh-TW`, canonical
signature format `crossfade-ota-v1` and the existing P-256 public key.
Nightly uses `orbitink-x3-nightly`, the same target and key. X4C uses target
`x4c-zh-TW` with `orbitink-x4c` (stable) and `orbitink-x4c-nightly`, the same
key and payload format, plus its board tag (`docs/x4c-zh-tw-custom.md`). The signed
channel must exactly match the selected channel. Signing reads channel/build
from the binary; no command-line channel can relabel an image.

Same-channel updates require a strictly higher build. Explicitly selecting
the other channel allows its signed build even when older; the physical
confirmation then says it installs an older channel build and defaults to
Cancel. This exception uses the running image's compiled channel, never a
persistent maximum-nightly counter. After switching back to stable, ordinary
stable ordering applies again. No automatic updates or hardware antirollback
are claimed. A replayed valid older manifest on a selected different channel
can be offered until the user installs that channel; intentional downgrade
support necessarily permits this, with size/hash/signature and confirmation
still mandatory. Signed manifests authenticate downloads; existing TLS peer
verification remains disabled and is not claimed as authentication.

X3 firmware from the next release onward reads stable from
`https://github.com/SemonCat/OrbitInk/releases/latest/download/manifest.json`;
installed 1.4.0 and older keep reading
`https://github.com/SemonCat/BookOrbit-X3/releases/latest/download/manifest.json`,
the same Latest release through the rename redirect (see "Shared Latest
release" below). The X3 nightly endpoint is
`https://github.com/SemonCat/OrbitInk/releases/download/nightly/manifest.json`;
the X4C nightly endpoints are in the table below.
All newly signed X3 firmware URLs intentionally retain
`https://github.com/SemonCat/BookOrbit-X3/releases/download/<tag>/firmware.bin`.
Installed build 1 accepts only that legacy URL prefix. A repository rename
redirect stays on the supported github.com/asset-host path; it does not
change signed payload bytes. Never reuse the old repository name for another
repository, which would break redirects. Parent must verify anonymous old-name
manifest/firmware downloads after rename, including signature, size, hash and
the device's four-redirect/1536-byte Location limit. No stock feed fallback.
New firmware can switch to the already published stable build 1; build 1 has
no channel setting and can subsequently update only via the stable endpoint.

## CI and release operations

One `orbitink.yml` workflow owns the build sequence of BOTH channels and,
for nightly, BOTH boards (each nightly gives X3 and X4C the same number):
`1000 + github.run_number * 100 + github.run_attempt` (attempts 1..99).
Builds must fit the supported bounded sequence; exhaustion fails closed.
Do not reset/rename/recreate this workflow or manually allocate overlapping
builds. An older rerun cannot publish behind any existing `orbitink-bN` or
`orbitink-x4c-bN` release. Unique immutable tags bind firmware URLs; no
published firmware is overwritten. GitHub jobs can finish out of order. Every
main push builds one unsigned nightly artifact per board (X3 and X4C);
publication is serialized and a superseded older
build fails closed. GitHub may replace pending concurrency jobs; it does not
guarantee publication of every intermediate push.

Pushes to protected main build nightly. No PR event receives signing secrets.
Stable requires SemonCat's explicit workflow_dispatch, channel stable, the
exact committed runtime version, and confirmation `RELEASE`. No tag-triggered
stable release exists. Stable environment approval is also required by
repository configuration. Owner release requests which change the runtime
version first commit that version normally; CI never silently edits it.
Nightly releases are prereleases and explicitly not latest. Only deliberate
stable releases advance latest, keeping build 1 available until then.
The shared Latest release needs a reviewed X3 + X4C stable pair, which this
workflow does not produce, so it has no stable path. `orbitink_ci.py configure` rejects a
stable request right after the owner/`RELEASE`/version checks pass, before it
allocates a build number or writes step outputs. The guarded build and signing
jobs therefore never run for it. `publish --channel stable` keeps the same
refusal before any GitHub call. Both errors name the `stage-latest` command
below. Stable releases use that paired manual staging. The separate
`dual-stable-140` job only signs the two reviewed 1.4.0 images and is unchanged.

## Shared Latest release (X3 and X4C)

Following CrossPoint 2.1 (`src/network/OtaUpdater.cpp` at tag `2.1.0`), both
boards read one Latest release and pick a board-specific file from it. There
is no universal binary and no fallback from one board's file to the other's.

| | X3 | X4C |
|---|---|---|
| Stable, next firmware onward | `…/OrbitInk/releases/latest/download/manifest.json` | `…/OrbitInk/releases/latest/download/manifest-x4c.json` |
| Nightly, next firmware onward | `…/OrbitInk/releases/download/nightly/manifest.json` | `…/OrbitInk/releases/download/nightly/manifest-x4c.json` |
| Nightly, installed 1.4.0 | `…/OrbitInk/releases/download/nightly/manifest.json` | `…/OrbitInk/releases/download/x4c-nightly/manifest.json` |
| Stable, installed 1.4.0 and older | `…/BookOrbit-X3/releases/latest/download/manifest.json` | `…/OrbitInk/releases/download/x4c-stable/manifest.json` |
| Signed firmware URL prefix (unchanged) | `…/BookOrbit-X3/releases/download/` | `…/OrbitInk/releases/download/` |

- The new routes start with the next firmware built from this source. The
  shared Latest release can hold both manifests now, but installed devices keep
  their compiled URLs until they install newer firmware. Keep both old stable
  URLs working with no planned end date.
- `firmware.bin` and `manifest.json` on the shared Latest release are X3 only.
  X4C images appear there only as `OrbitInk-<version>-x4c.bin`. Each X4C
  manifest keeps pointing at its own immutable `orbitink-x4c-b<N>` release,
  which must stay published.
- Signed channels, targets, key and payload format are unchanged. A device
  compares builds only within its own board and channel. Stable build numbers
  are separate per board (current stable builds: X3 3501, X4C 3); each nightly
  uses one CI number for both boards.
- Every nightly is published for both boards together; see "Paired nightly"
  below. Before the first paired run, X4C firmware gets a 404 for its nightly
  manifest and reports no update.

### Staging a stable release

Sign each board's stable image separately (`make_ota_manifest.py sign`; X3
with `--repo SemonCat/BookOrbit-X3`), then stage both offline:

```sh
python3 scripts/orbitink_ci.py stage-latest --version <version> \
  --x3-firmware <x3 firmware.bin> --x3-manifest <x3 manifest.json> \
  --x4c-firmware <x4c firmware.bin> --x4c-manifest <x4c manifest.json> \
  --directory dist/latest-<version>
```

The command reads each input once and verifies those bytes with
`verify_manifest` against the committed `OtaPublicKey.h`. It requires the
stable channel and target of each board, the same `--version` in both
manifests, the board's signed repository prefix, and different release tags
for the two firmware URLs. All of these checks run on both inputs before the
output directory is created, so a rejected pair creates no directory and
writes no file. An existing output directory is refused rather than reused.
A filesystem error while writing can still leave a partial directory; delete
it and stage again. It never signs, downloads or publishes. Output, all copies
of verified bytes:

- `firmware.bin`, `manifest.json`, `OrbitInk-<version>-x3.bin` (X3)
- `OrbitInk-<version>-x4c.bin`, `manifest-x4c.json` (X4C)
- `OrbitInk-<version>-SHA256SUMS` for the five files above
- `x4c-stable/manifest.json`, identical to `manifest-x4c.json`

Promote a release to Latest only with all five files attached. A Latest
release without `manifest-x4c.json` leaves newer X4C firmware with no update
feed. The X3 manifest's URL must name a release whose `firmware.bin` holds the
staged X3 bytes; verify both anonymous downloads (signature, size, hash) after
upload.

Order of operations, because GitHub moves Latest to the newest release unless
told otherwise:

1. Publish the separate X4C firmware release (`orbitink-x4c-b<N>`) with
   `--latest=false`. It must never own Latest; if it does, every
   `releases/latest/download/` feed resolves to a release without the X3 files
   or `manifest-x4c.json`.
2. Publish and promote the paired release, with all five staged files, to Latest.
3. Verify the old and new feeds anonymously (signature, size, hash):
   `BookOrbit-X3/releases/latest/download/manifest.json`, `x4c-stable/manifest.json`,
   and `OrbitInk/releases/latest/download/` `manifest.json` and `manifest-x4c.json`.

### x4c-stable compatibility mirror

X4C firmware 1.4.0 and older reads only `x4c-stable/manifest.json`. For every
X4C stable release, upload the staged `x4c-stable/manifest.json` to the
`x4c-stable` release as `manifest.json`, so both X4C manifests carry the same
signed bytes. Never delete that release or mark it Latest, never upload an X3
manifest to it, and never replace it with a lower build (devices would reject
it, but updates would stall).

Linux runner bootstrap uses pinned PlatformIO 6.1.18 and the pinned
pioarduino 55.03.37 platform from platformio.ini. `pio pkg install` seeds the
tools before the guarded cold build. The SDK cache physically copies packages
on Linux; macOS sandbox-exec is used only on macOS. The guarded script seals
actual SDK artifacts and corresponding build inputs. CI does not claim Linux
success until a real ubuntu-24.04 job finishes. A macOS development build and
host tests alone are insufficient evidence.

Unsigned X3 build job (`build`): Python/host tests, package installation,
guarded build, source capture, relocatable guarded artifact receipt. Unsigned
X4C build job (`build-x4c`): its own fresh checkout and runner, `configure
--board x4c`, `pio pkg install -e x4c_zh_tw_custom`, `release_x4c_zh_tw.py
--nightly-kai`, then `stage-x4c` (X4C source capture, see below). Both build
jobs first fetch the pinned OrbitInk Kai input (see "OrbitInk Kai in every
nightly" below). Release job (`needs` both):
checks out the same commit without persisted credentials, verifies both
artifacts' HEAD/image and the same allocation, signs both with the existing
key, verifies that key against the compiled public key, assembles each
board's firmware/source/actual licenses, publishes both immutable releases,
then advances the nightly pointers. Signing key exists only in the isolated
signing step's environment and a temporary 0600 file; it is not in build
inputs, source, firmware, artifacts or command argv.

## Paired nightly (X3 and X4C)

Every push or manual nightly builds both boards from the same commit. Both
jobs compute the same build number from `run_number`/`run_attempt` and write
only their own board's keys to `platformio.local.ini`
(`x3_ota_build`/`x3_ota_channel` or `x4c_ota_build`/`x4c_ota_channel`). The
release job refuses to sign or publish unless both halves exist, carry the
same build and channel, were built from `GITHUB_SHA`, and both images carry
exactly the runtime version committed in `platformio.ini` at `GITHUB_SHA`
(read with `git show`, checked before the key is written and again before
publication).
There is no X3-only nightly path: `package` and `publish` require
`--x4c-build` equal to `--build`.

### OrbitInk Kai in every nightly

Nightlies after build 4002 embed OrbitInk Kai on both boards (build 4002 and
earlier nightlies are plain): up to build 4501 the full asset of the reviewed
1.4.0 stable images, after 4501 only its UI subset pinned in
`scripts/orbitink_kai_ui.json` (see
[zh-tw-embedded-font.md](../zh-tw-embedded-font.md#nightly-after-4501-the-ui-subset)).
Each build job runs `python scripts/orbitink_kai.py fetch --out-dir
"$RUNNER_TEMP/orbitink-kai"`: it downloads the immutable
`orbitink-b3501/OrbitInk-1.4.0-x3.bin`, verifies its size and SHA-256, cuts the
pinned 1,092,536-byte asset out, verifies its SHA-256 and writes it outside the
checkout. `orbitink_kai.py subset --base <asset> --out-dir
"$RUNNER_TEMP/orbitink-kai-ui"` then derives the UI code points from the
checkout, cuts them out and fails the job unless the set and the digest are
exactly the pinned ones (a translation change needs `subset --refresh`,
committed; CI never refreshes). `check_zh_tw_embedded_glyphs.py --asset` then
fails the job if any CJK zh-TW UI string has a code point the subset lacks.
The release scripts then take `--nightly-kai <subset>`, which refuses any other
bytes (the full asset included), a stale pin, a path in the checkout or a
non-nightly channel before the build, and an image without exactly one copy of
the subset, or with the full asset, after it. Without the option they still
refuse the font variable and any image that contains either asset.
`stage`/`stage-x4c` and `package` (before the key is written) also require the
private build record to name the subset pin at the image's offset. `package`
and `publish` (before any GitHub call) check, on the public release files
alone, that the image contains the subset exactly once and no full asset, that
`SOURCE-PROVENANCE.json` is for that image and names the subset pin at that
offset, that the source archive carries the extraction script, the subset pin
and notes, and that `OrbitInkKai-OFL.txt`
(staged, in the ZIP and in the source archive) is the reviewed text; `publish`
never reads `record.json`. The release body is the notes bullets followed
by a fixed font attribution that points to each board's build release
(`orbitink-bN`, `orbitink-x4c-bN`) for the licence and corresponding source,
since the `nightly` and `x4c-nightly` pointer releases hold only manifests. CI
never builds, stages or publishes a stable image; its only stable signing is the
reviewed one-shot `dual-stable-140` manifest job. Details and reproduction:
`docs/zh-tw-embedded-font.md`.

Each nightly creates, for build N:

| Release | Assets | Read by |
|---|---|---|
| `orbitink-x4c-bN` (immutable) | `firmware.bin`, `manifest.json`, `corresponding-source.tar.gz`, `lucide-icons.tar.gz`, `orbitink-x4c.zip`, `README-zh-TW.md`, `OrbitInkKai-OFL.txt`, `SHA256SUMS` | signed X4C URL `…/OrbitInk/releases/download/orbitink-x4c-bN/firmware.bin` |
| `orbitink-bN` (immutable) | `firmware.bin`, `manifest.json`, `corresponding-source.tar.gz`, `lucide-icons.tar.gz`, `orbitink.zip`, `README-zh-TW.md`, `OrbitInkKai-OFL.txt`, `SHA256SUMS` | signed X3 URL `…/BookOrbit-X3/releases/download/orbitink-bN/firmware.bin` |
| `nightly` (pointer) | `manifest.json` (X3), `manifest-x4c.json` (X4C) | X3 all versions; X4C after 1.4.0 |
| `x4c-nightly` (pointer) | `manifest.json`, byte-identical to `nightly/manifest-x4c.json` | X4C 1.4.0 |

All four are prereleases created with `--latest=false`; stable Latest and
`x4c-stable` are never touched. `publish` runs in this order and stops at the
first failure:

1. Re-verify both staged sets: `SHA256SUMS`, manifest size, signature against
   the committed `OtaPublicKey.h`, exact target/channel/build/tag URL (chip and
   X4C board tag through `verify_manifest`), the HEAD literal, the committed
   runtime version, `lucide-icons.tar.gz` against the SDK gitlink (see below),
   the OrbitInk Kai asset in the image and its licence and provenance (above),
   and the ZIP copies of the firmware, manifest, Lucide archive and notices.
2. Refuse a stale or repeated run: any `orbitink-bM` or `orbitink-x4c-bM`
   release or draft with M ≥ N, or any existing pointer manifest whose build is
   ≥ N or unreadable. Nothing is written in that case.
3. Create both immutable releases as drafts (X4C first), check their asset
   names and sizes, then publish X4C and then X3, reading back each
   `firmware.bin` and `manifest.json`. A failure before publication deletes
   the drafts. A published release is never deleted.
4. Upload `nightly/manifest-x4c.json`, `x4c-nightly/manifest.json`, then
   `nightly/manifest.json` (X3 last), each with a byte read-back. On failure,
   every pointer already touched is restored to its previous bytes (or removed
   if it did not exist) and read back. The error then ends in either
   `previous nightly pointers restored and verified` or `RESTORE FAILED:`
   followed by one entry per pointer that could not be restored.

Recovery: a failed run never publishes the same build twice. Re-run all jobs
(never only the failed one, which allocates a different build and is refused),
or push again; the next build is higher.

After `RESTORE FAILED`, fix each listed pointer by hand before the next run;
pointers not listed are already correct. Each entry names its exact previous
state:

- `<release>/<asset> must be a copy of <tag>/manifest.json (sha256 <hex>)`:
  download `manifest.json` from release `<tag>`, check its SHA-256 equals
  `<hex>`, upload it to `<release>` under the name `<asset>` with `--clobber`,
  then download it again and compare the SHA-256. For example
  `nightly/manifest-x4c.json must be a copy of orbitink-x4c-b5201/manifest.json`.
- `<release>/<asset> must be absent (delete the asset; keep the release)`:
  `gh release delete-asset <release> <asset>`.
- `<release>/<asset> must be the previous bytes with sha256 <hex>`: the old
  pointer did not name a release; restore those bytes from your own record.

A pointer left in an unreadable state blocks every later run with `not a
readable manifest` until it is fixed this way.

GitHub limits that this cannot remove:

- Assets and releases cannot be replaced atomically. `gh release upload
  --clobber` may briefly serve a 404 for a pointer while it is replaced; the
  device then reports no update and can check again. Between the X4C and X3
  pointer uploads the two boards briefly point at different builds.
- If publishing X3 fails after X4C was published, `orbitink-x4c-bN` stays
  public with no pointer referencing it.
- Concurrency groups may replace pending runs, so not every push publishes.
- Pointer and immutable checks use the API; a CDN may serve older pointer bytes
  for a short time after an update.
- The release inventory is read with a 10000-entry bound; the job refuses at
  the bound.

### X4C corresponding source

`stage-x4c` (`scripts/prepare_x4c_ota_source.py`) runs in the X4C build job
right after the guarded build. It re-verifies `dist/x4c/last-release.json`,
its tar and image against the unchanged checkout (both SDK pointers, the X4C
pin `f588436`), then archives the committed project paths plus
`partitions_x4c.csv`, `docs/x4c-zh-tw-custom.md` and the X4C README, the
committed `freeink-sdk-x4c` tree, `.pio/libdeps/x4c_zh_tw_custom` (after the
build's dependency patches), `managed_components` if present,
`framework-arduinoespressif32`, the top-level files and `esp32s3` part of
`framework-arduinoespressif32-libs` (no binaries), and the effective
`platformio.ini`, `platformio.local.ini` and `partitions_x4c.csv`. Inputs are
hashed before and after archiving; any change deletes the archive. The record
binds the archive to the image as for X3. The assembler requires the X3
notice set with `freeink-sdk-x4c/LICENSE` and `NOTICE` in place of the X3 SDK's,
plus `dependencies/SdFat/LICENSE.md` and FreeType's
`freeink-sdk-x4c/libs/font/FreeInkFont/third_party/freetype/LICENSE.TXT` and
`FTL.TXT`. Required notices are copied into the ZIP's `licenses/` even when
their file name is not a generic notice name (as with `FTL.TXT`). The parent
must still accept the X4C license set.

Unlike X3, which rebuilds its ESP-IDF libraries in the guarded SDK cache, the
X4C build links Espressif's prebuilt ESP32-S3 libraries from the
`framework-arduinoespressif32-libs` package of the pinned pioarduino 55.03.37
platform. The archive carries that package's `versions.txt`, `esp32s3/`
headers, sdkconfig and linker scripts, but not the `.a` libraries. That
package's `versions.txt` (checked by the parent) reports ESP-IDF `87912cd291`
and esp32-arduino-lib-builder `8cabf2c`. Those are the source references for
the prebuilt S3 libraries:

- ESP-IDF: `https://github.com/espressif/esp-idf`, commit `87912cd291`
- esp32-arduino-lib-builder: `https://github.com/espressif/esp32-arduino-lib-builder`, commit `8cabf2c`

The archive does not contain those trees. Anyone who needs the library
sources rebuilds them from these revisions with the archived `esp32s3`
sdkconfig. Recheck both revisions in the archived `versions.txt` whenever the
platform pin changes.

### Lucide icons (both boards)

Both SDKs (X3 `freeink-sdk` `566fce3`, X4C `freeink-sdk-x4c` `f588436`) pin
the Lucide icon set as a nested submodule, `libs/assets/Icons/lucide` at
`c81680e066f45b640743ca78ae36cdedda3f0318`. The firmware's icon headers are
generated from those SVGs. `git archive` omits nested submodules, so neither
`corresponding-source.tar.gz` contains them, and the X3 guarded source seal is
left as is. Instead `stage` and `stage-x4c` add `lucide-icons.tar.gz`
(`scripts/lucide_assets.py`). It holds Lucide's `LICENSE` (ISC, with the MIT
notice for Feather-derived icons) and its `icons/` tree, copied from the
pinned Git objects (not the working tree), plus `LUCIDE-PROVENANCE.json` with
the SDK commit object and the Git commit/tree objects from it down to the
Lucide gitlink and the Lucide files.

The release job has no submodules. It takes the SDK commit from its own
checkout (`git rev-parse $GITHUB_SHA:freeink-sdk` or `:freeink-sdk-x4c`),
rehashes every recorded Git object and every file, and follows
SDK commit → trees → Lucide gitlink → Lucide commit → trees → blobs. Any other
SDK, Lucide revision, extra, missing or edited file is refused. The verified
archive and `licenses/<sdk>/libs/assets/Icons/lucide/LICENSE` go into each
ZIP. The archive is also a release asset listed in `SHA256SUMS`, and
`publish` repeats the check. The binding uses Git's SHA-1 object IDs, the
same strength as the gitlink itself.

### On the device

X3: Settings → System → OTA channel → Nightly, then Settings → System → Check
for updates, and confirm on the device. X4C: the same menu path; X4C 1.4.0
reads `x4c-nightly/manifest.json`, later firmware reads
`nightly/manifest-x4c.json`. Switching back to stable offers the older stable
build with a downgrade confirmation that defaults to Cancel.

Parent prerequisites before enabling Actions:

1. Inspect the clean source snapshot and all applicable dependency/source
   notices. Keep private Git history and local ignored state private.
2. Rename BookOrbit-X3 to OrbitInk, preserving releases, and install inspected
   source as a new snapshot commit on its main. Keep upstream source notices.
3. Protect main against untrusted pushes and workflow edits. Configure
   `orbitink-nightly` and `orbitink-stable` environments restricted to main;
   stable additionally requires owner approval. Provision the SAME existing
   `OTA_SIGNING_KEY_PEM` in both environments by the parent's permitted secret
   input path. Never paste it into commands/chat/logs, generate a replacement,
   or expose it to pull requests.
4. Enable Actions with release-job contents write and artifact permissions.
   Require independent P2 review and parent acceptance before source activation.
5. First run a deliberate nightly dispatch on main and inspect Linux build,
   source licenses and anonymous signature/size/hash. No new stable release is
   authorized by the channel implementation request.

## Public source migration

Use a clean source snapshot on top of the existing public README commit;
do not push the private branch or its history. `scripts/export_orbitink_source.py`
exports an explicit tracked source allowlist at a frozen clean HEAD and records
every member hash and the freeink-sdk gitlink. Agent instructions, private
history, local device/settings files, platformio.local.ini, build outputs and
optional SD fonts are excluded. The export is preparation, not a secret scanner
or publication approval. Parent must inspect the exact archive before pushing.

After extracting the inspected snapshot into the clean public checkout, stage
its regular files and explicitly recreate the SDK gitlink before committing:

```sh
git add -- .gitmodules .gitignore src lib scripts sim test platformio.ini partitions.csv requirements.txt LICENSE LICENSES licenses NOTICE README.md docs .github/workflows PUBLIC-SOURCE-PROVENANCE.json
python3 - <<'PY'
import json, re, subprocess
from pathlib import Path
receipt = json.loads(Path("PUBLIC-SOURCE-PROVENANCE.json").read_text())
sdk = receipt["freeink_sdk_gitlink"]
if not re.fullmatch(r"[0-9a-f]{40}", sdk):
    raise SystemExit("invalid SDK commit")
subprocess.run(["git", "update-index", "--add", "--cacheinfo",
                f"160000,{sdk},freeink-sdk"], check=True, shell=False)
entry = subprocess.check_output(["git", "ls-files", "--stage", "--", "freeink-sdk"], text=True)
if entry != f"160000 {sdk} 0\tfreeink-sdk\n":
    raise SystemExit("SDK gitlink was not staged correctly")
PY
git submodule update --init --recursive
# Inspect staged files, then make the parent's deliberate snapshot commit.
# After committing, verify:
git rev-parse HEAD:freeink-sdk
git submodule status --recursive
```

The committed SDK entry must exactly equal `freeink_sdk_gitlink` from the
inspected receipt. `.gitmodules` alone and copying SDK files as ordinary
files are insufficient. The exporter also emits the exact required index
command in its provenance and console output; the import regression test
reconstructs a fresh repository and verifies its committed mode-160000 entry.
The snapshot also includes the tracked `.gitignore`: CI's local allocation
override, `.pio` and `.release-sdk` state must stay ignored for the guarded
build to accept a fresh checkout. The import test exercises the actual
cleanliness guard with those files and confirms unexpected source is rejected.

The public source repository contains build scripts and the public SDK gitlink.
Each binary release additionally includes its exact product/SDK/dependency/
framework/managed-component/effective-config corresponding-source archive and
actual license notices, verified against that guarded binary. These archives
are still required: the public application tree alone omits patched generated
dependencies and is insufficient corresponding source for the linked firmware.
No optional GuanKiapTsingKhai SD font files are distributed. Paired nightlies
after 4002, like the reviewed 1.4.0 stable images, embed OrbitInk Kai and need
no SD fonts; ordinary images (manual local builds, nightlies up to and including
4002) still need the seven installed SD sizes for the Traditional Chinese
profile.
