"""PlatformIO pre-script: opt-in embedded zh-TW font ("OrbitInk Kai") for LOCAL test images
(and, through the release scripts' --nightly-kai only, the pinned paired Nightly images).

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
CROSSFADE_RELEASE_ROOT) refuses the variable, with one deliberate exception: the paired Nightly
path (`release_*_zh_tw.py --nightly-kai`, see scripts/orbitink_kai.py) also sets
ORBITINK_NIGHTLY_KAI_SHA256 to the digest of the pinned UI subset (asset_sha256 of
scripts/orbitink_kai_ui.json in the project), and then only that exact asset, outside the release
root too, is accepted. Any other asset (the full OrbitInk Kai included), a missing or unreadable pin
or a missing marker still fails the release build.
"""
import hashlib
import json
import os
import re
import sys
from pathlib import Path

Import("env")  # noqa: F821  (PlatformIO SCons global)

VARIABLE = "ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET"
ENVS = {"x3_zh_tw_custom", "x4c_zh_tw_custom", "simulator_x3_zh_tw"}
NIGHTLY_MARKER = "ORBITINK_NIGHTLY_KAI_SHA256"
# Same file as scripts/orbitink_kai.py UI_PIN_PATH (enforced by scripts/test_orbitink_kai.py).
NIGHTLY_PIN = "scripts/orbitink_kai_ui.json"
RELEASE_ENVS = {"x3_zh_tw_custom", "x4c_zh_tw_custom"}


def fail(message: str) -> None:
    sys.stderr.write(f"embedded_font_build: {message}\n")
    env.Exit(1)  # noqa: F821


def nightly_sha256() -> str:
    """The pinned Nightly UI subset digest of this project, or "" (then no release build embeds)."""
    try:
        pin = json.loads((Path(env["PROJECT_DIR"]) / NIGHTLY_PIN).read_text(encoding="utf-8"))  # noqa: F821
        digest = pin["asset_sha256"]
    except (OSError, ValueError, KeyError, TypeError):
        return ""
    return digest if isinstance(digest, str) and re.fullmatch(r"[0-9a-f]{64}", digest) else ""


asset = os.environ.get(VARIABLE, "").strip()
pioenv = env["PIOENV"]  # noqa: F821
release_root = os.environ.get("CROSSFADE_RELEASE_ROOT")
if asset:
    NIGHTLY_KAI_SHA256 = nightly_sha256() if release_root else ""
    if release_root and (not NIGHTLY_KAI_SHA256 or os.environ.get(NIGHTLY_MARKER) != NIGHTLY_KAI_SHA256
                         or pioenv not in RELEASE_ENVS):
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
        if release_root:
            root = Path(release_root).resolve()
            if digest != NIGHTLY_KAI_SHA256:
                fail(f"a release build embeds only the pinned Nightly UI subset sha256 {NIGHTLY_KAI_SHA256}")
            if root == path or root in path.parents:
                fail("the asset must live outside the release checkout")
        if '"' in str(path) or "\\" in str(path):
            fail("asset path must not contain quotes or backslashes")
        env.Append(CPPDEFINES=[  # noqa: F821
            ("ORBITINK_EMBEDDED_ZH_TW_FONT", 1),
            ("ORBITINK_EMBEDDED_ZH_TW_FONT_PATH", env.StringifyMacro(str(path))),  # noqa: F821
        ])
        print(f"embedded_font_build: {pioenv} embeds {path.name} ({len(data)} B, sha256 {digest})")
