"""PlatformIO pre-script: opt-in embedded zh-TW font ("OrbitInk Kai") for LOCAL test images.

    ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET=/private/dir/OrbitInkKai-<sha12>.oief \\
        pio run -e x3_zh_tw_custom -e x4c_zh_tw_custom
    (also honoured by simulator_x3_zh_tw; every other env ignores it)

The asset comes from lib/EpdFont/scripts/embedded_font/build_embedded_font.py and is never
committed. With the variable set, this script defines ORBITINK_EMBEDDED_ZH_TW_FONT=1 and the asset
path, which (see lib/EpdFont/EmbeddedFontAsset.h):
  * links the asset into read-only data (.incbin);
  * drops the built-in Noto Serif/Sans italic and bold-italic styles to make room (they resolve to
    regular/bold) under their own font ids, so no section cache crosses variants;
  * lets a blank SD card boot into the zh-TW profile with OrbitInk Kai.
Without the variable the image behaves exactly as before: no asset, no embedded family, all four
built-in styles and the same font ids (the shared registry/manager code that understands embedded
entries is compiled in but never sees one).

Guards: the asset must be a readable "OIEF" file outside the project whose name carries the first
12 hex digits of its own sha256 (so a new asset always changes the build flags and recompiles --
SCons does not track .incbin inputs); a release build (scripts/release_*.py sets
CROSSFADE_RELEASE_ROOT) refuses the variable outright -- these images are never releases.
"""
import hashlib
import os
import sys
from pathlib import Path

Import("env")  # noqa: F821  (PlatformIO SCons global)

VARIABLE = "ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET"
ENVS = {"x3_zh_tw_custom", "x4c_zh_tw_custom", "simulator_x3_zh_tw"}


def fail(message: str) -> None:
    sys.stderr.write(f"embedded_font_build: {message}\n")
    env.Exit(1)  # noqa: F821


asset = os.environ.get(VARIABLE, "").strip()
pioenv = env["PIOENV"]  # noqa: F821
if asset:
    if os.environ.get("CROSSFADE_RELEASE_ROOT"):
        fail(f"{VARIABLE} is set during a release build; embedded-font images are local test images only")
    if pioenv not in ENVS:
        print(f"embedded_font_build: {VARIABLE} ignored for env {pioenv} (only {', '.join(sorted(ENVS))})")
    else:
        path = Path(asset).resolve()
        project = Path(env["PROJECT_DIR"]).resolve()  # noqa: F821
        if not path.is_file():
            fail(f"{path} is not a file")
        if project == path or project in path.parents:
            fail("the asset must live outside the source tree (generated font binaries are never committed)")
        data = path.read_bytes()
        if data[:4] != b"OIEF":
            fail(f"{path} is not an embedded font asset")
        digest = hashlib.sha256(data).hexdigest()
        if digest[:12] not in path.name:
            fail(f"{path.name} does not carry its sha256 prefix {digest[:12]} (rebuild it with build_embedded_font.py)")
        if '"' in str(path) or "\\" in str(path):
            fail("asset path must not contain quotes or backslashes")
        env.Append(CPPDEFINES=[  # noqa: F821
            ("ORBITINK_EMBEDDED_ZH_TW_FONT", 1),
            ("ORBITINK_EMBEDDED_ZH_TW_FONT_PATH", env.StringifyMacro(str(path))),  # noqa: F821
        ])
        print(f"embedded_font_build: {pioenv} embeds {path.name} ({len(data)} B, sha256 {digest})")
