// Bluetooth page turner: NimBLE host sizing for a single HID remote, included on the command line
// (-include) of the x3_zh_tw_custom and x4c_zh_tw_custom builds so it lands after the framework's
// sdkconfig.h and before NimBLE-Arduino's nimconfig.h. NimBLE-Arduino compiles its host from
// source, so these take effect without rebuilding the Arduino core (the X3's custom_sdkconfig and
// its cached core stay as they were). Values follow CrossPoint 2.0.0's [ble_page_turner]
// custom_sdkconfig (MIT, Copyright (c) 2025 CrossPoint Reader organization): one connection, no
// peripheral or broadcaster role, the smallest MTU, cut-down pools. The controller archive itself
// is prebuilt; only its runtime configuration struct (BT_CONTROLLER_INIT_CONFIG_DEFAULT, expanded
// in NimBLE-Arduino's source) sees CONFIG_BT_CTRL_BLE_MAX_ACT.
#pragma once
#include <sdkconfig.h>

// Central + observer only. Set to 0 rather than left undefined, and drop the prebuilt sdkconfig's
// legacy CONFIG_NIMBLE_ROLE_* aliases: NimBLE-Arduino's nimconfig_rename.h otherwise re-creates
// the BT_ names as EMPTY macros (`#if CONFIG_BT_ENABLED && CONFIG_BT_NIMBLE_ROLE_PERIPHERAL` then
// fails to preprocess).
#undef CONFIG_BT_NIMBLE_ROLE_PERIPHERAL
#define CONFIG_BT_NIMBLE_ROLE_PERIPHERAL 0
#undef CONFIG_BT_NIMBLE_ROLE_BROADCASTER
#define CONFIG_BT_NIMBLE_ROLE_BROADCASTER 0
#undef CONFIG_NIMBLE_ROLE_PERIPHERAL
#undef CONFIG_NIMBLE_ROLE_BROADCASTER
#undef CONFIG_BT_NIMBLE_MAX_CONNECTIONS
#define CONFIG_BT_NIMBLE_MAX_CONNECTIONS 1
#undef CONFIG_BT_NIMBLE_MAX_BONDS
#define CONFIG_BT_NIMBLE_MAX_BONDS 2
#undef CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU
#define CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU 23
#undef CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE
#define CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE 4096
#undef CONFIG_BT_NIMBLE_MSYS_1_BLOCK_COUNT
#define CONFIG_BT_NIMBLE_MSYS_1_BLOCK_COUNT 12
#undef CONFIG_BT_NIMBLE_MSYS_2_BLOCK_COUNT
#define CONFIG_BT_NIMBLE_MSYS_2_BLOCK_COUNT 12
#undef CONFIG_BT_NIMBLE_TRANSPORT_ACL_FROM_LL_COUNT
#define CONFIG_BT_NIMBLE_TRANSPORT_ACL_FROM_LL_COUNT 8
// Prepared (long) writes only ever reach our own GATT server, which no remote writes to: one entry
// instead of 64 (756 B of static RAM on the X3).
#define MYNEWT_VAL_BLE_ATT_SVR_MAX_PREP_ENTRIES (1)
#undef CONFIG_BT_CTRL_BLE_MAX_ACT
#define CONFIG_BT_CTRL_BLE_MAX_ACT 4
#undef CONFIG_BT_CTRL_BLE_MAX_ACT_EFF
#define CONFIG_BT_CTRL_BLE_MAX_ACT_EFF 4

// Boards with PSRAM: NimBLE's host (mbuf and HCI pools, connection and GATT structures) comes from
// PSRAM instead of internal RAM. The controller and the task stacks stay internal regardless.
#ifdef BOARD_HAS_PSRAM
#undef CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_INTERNAL
#define CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL 1
#define FREEINK_BLE_STACK_IN_PSRAM 1
#endif
