"""PlatformIO pre-script for [env:x4c_zh_tw_custom]: refuse USB/serial flashing targets.

`pio run -e x4c_zh_tw_custom -t upload` (and erase / erase_upload / uploadfs / uploadfsota, plus
`pio test` and `pio debug`, which request `upload` internally) would write the Arduino bootloader,
the partitions_x4c.csv partition table, boot_app0 and the app over USB. OrbitInk X4C is delivered
APP-ONLY (SD / web / signed OTA into the device's own next OTA slot): a full USB flash replaces the
vendor bootloader and partition table, and on a generic-layout or USB-locked unit it may not be
recoverable. So these targets abort before anything is built or any port is opened.

A developer who has deliberately chosen a full USB flash on an UNLOCKED unit they can recover may
set ORBITINK_X4C_ALLOW_USB_FLASH to the exact value below. Nothing in this repository sets it.
See docs/x4c-zh-tw-custom.md section 2.

ORBITINK_X4C_UPLOAD_GUARD_SELFTEST=1 makes a plain build take the refusal path, so tooling can
prove the guard is wired into this env without requesting a flashing target.
"""

import os
import sys

GUARDED_TARGETS = frozenset({"upload", "uploadfs", "uploadfsota", "erase", "erase_upload", "program", "uploadota"})
OVERRIDE_ENV = "ORBITINK_X4C_ALLOW_USB_FLASH"
OVERRIDE_VALUE = "i-accept-replacing-bootloader-and-partition-table"
SELFTEST_ENV = "ORBITINK_X4C_UPLOAD_GUARD_SELFTEST"
GUARDED_ENVS = frozenset({"x4c_zh_tw_custom"})


def blocked_targets(pioenv, targets, environ):
    """Requested flashing targets that must be refused (empty = allowed). Pure; unit-tested."""
    if pioenv not in GUARDED_ENVS:
        return []
    if environ.get(OVERRIDE_ENV, "") == OVERRIDE_VALUE:
        return []
    hits = sorted({t for t in targets if t in GUARDED_TARGETS})
    if not hits and environ.get(SELFTEST_ENV) == "1":
        hits = ["<selftest>"]
    return hits


def message(pioenv, hits):
    return (
        f"[x4c-upload-guard] REFUSED: {', '.join(hits)} for [env:{pioenv}].\n"
        "  OrbitInk X4C is app-only: install firmware.bin through the SD card / web updater or a\n"
        "  signed OTA. A USB flash would overwrite the bootloader and partition table, which may\n"
        "  not be recoverable on generic-layout or USB-locked units. See docs/x4c-zh-tw-custom.md.\n"
    )


def _install():
    Import("env")  # noqa: F821  # pylint: disable=undefined-variable
    from SCons.Script import COMMAND_LINE_TARGETS  # pylint: disable=import-error

    pioenv = env["PIOENV"]  # noqa: F821
    hits = blocked_targets(pioenv, list(COMMAND_LINE_TARGETS), os.environ)
    if hits:
        sys.stderr.write(message(pioenv, hits))
        env.Exit(1)  # noqa: F821


if "Import" in globals():
    _install()
