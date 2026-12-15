"""Match the C3 BLE controller archive to the rebuilt SDK's flash-only setting (X3 only).

Ported from CrossPoint 2.0.0 scripts/patch_arduino_ble_controller.py (MIT, Copyright (c) 2025
CrossPoint Reader organization).

With CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY=y in custom_sdkconfig the controller's link-layer code
(about 20 KB on the X3) stays in flash instead of IRAM; on the ESP32-C3 IRAM and DRAM share one
SRAM pool, so that is 20 KB of heap on every boot, page turner on or off. PioArduino keeps the
packaged -lbtdm_app in its linker list after the custom SDK rebuild, while ESP-IDF selects
libbtdm_app_flash.a for this configuration; mixing the flash-only header with the IRAM archive
makes controller init fail. This swaps the archive and drops the three BT ROM linker scripts the
flash-only IDF build omits. Any mismatch fails the build rather than linking a broken controller.
"""
from pathlib import Path


_FLASH_ONLY_BT_ROM_SCRIPTS = frozenset(
    {
        "esp32c3.rom.bt_funcs.ld",
        "esp32c3.rom.eco3_bt_funcs.ld",
        "esp32c3.rom.eco7_bt_funcs.ld",
    }
)


def filter_flash_only_bt_linkflags(linkflags):
    """Remove only the BT ROM `-T <script>` pairs the flash-only IDF build omits."""
    if linkflags is None:
        return []
    if isinstance(linkflags, str):
        flags = [linkflags]
    else:
        try:
            flags = list(linkflags)
        except TypeError:
            flags = [linkflags]
    filtered = []
    index = 0
    while index < len(flags):
        candidate = flags[index + 1] if index + 1 < len(flags) else None
        if flags[index] == "-T" and isinstance(candidate, str) and candidate in _FLASH_ONLY_BT_ROM_SCRIPTS:
            index += 2
            continue
        filtered.append(flags[index])
        index += 1
    return filtered


def configure_controller(env):
    if env.BoardConfig().get("build.mcu") != "esp32c3":
        return
    if env.get("ARDUINO_LIB_COMPILE_FLAG") == "Build":
        return
    requested = env.GetProjectOption("custom_sdkconfig", "")
    if "CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY=y" not in requested.split():
        return
    platform = env.PioPlatform()
    framework = Path(platform.get_package_dir("framework-arduinoespressif32-libs"))
    config = (framework / "esp32c3/sdkconfig").read_text().splitlines()
    if "CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY=y" not in config:
        raise RuntimeError("BLE controller configuration does not match the rebuilt C3 SDK")
    idf = platform.get_package_dir("framework-espidf")
    if not idf:
        raise RuntimeError("The matching ESP-IDF package is required for the flash-only BLE controller")
    archives = Path(idf) / "components/bt/controller/lib_esp32c3_family/esp32c3"
    if not (archives / "libbtdm_app_flash.a").is_file():
        raise RuntimeError("ESP-IDF flash-only BLE controller archive is missing")
    libs = list(env["LIBS"])
    if not any(str(lib) in ("btdm_app", "-lbtdm_app") for lib in libs):
        raise RuntimeError("Unsupported PioArduino BLE controller linker list")
    env.Replace(LIBS=["-lbtdm_app_flash" if str(lib) in ("btdm_app", "-lbtdm_app") else lib for lib in libs])
    env.Append(LIBPATH=[str(archives)])
    env.Replace(LINKFLAGS=filter_flash_only_bt_linkflags(env.get("LINKFLAGS", [])))


try:
    Import("env")  # noqa: F821
except NameError:
    pass
else:
    configure_controller(env)  # noqa: F821
