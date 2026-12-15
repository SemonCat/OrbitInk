#pragma once

// Bluetooth page turner: the rules, pure and constexpr so host tests can run them with a pretend
// clock and a pretend heap. Adapted from CrossPoint 2.0.0 lib/BlePageTurner (RadioPolicy.h,
// BlePageTurner.h; MIT, Copyright (c) 2025 CrossPoint Reader organization) for OrbitInk:
//   - The radio and Wi-Fi never run together (Why::WifiActive): the ESP32-C3 shares one antenna
//     and one small heap between them, and the X4C follows the same rule.
//   - Only the one remote the user paired is ever reconnected or listened to (peerAllowed).
//   - No restart-into-book: a heap the radio cannot use leaves the radio off for the visit. The
//     module never saves reading progress or restarts the device.
//   - The controller memory is reserved at boot only while the page turner is enabled
//     (Why::MemoryNotReserved); a disabled page turner costs no heap at all.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <strings.h>

namespace bleturner {

struct Heap {
  size_t freeBytes;
  size_t largestBlock;
};

// Saved settings (ble-page-turner.json). pick is not stored: the chosen remote is the only one.
struct Config {
  uint8_t enabled = 0;
  char peerAddr[18] = "";
  char peerName[32] = "";
  // HID usage learned for each direction from the decoded key path; 0 = not learned.
  uint8_t prevKeyUsage = 0;
  uint8_t nextKeyUsage = 0;
};

enum class Action : uint8_t { None, NextPage, PrevPage };

// HID usages of the decoded key path. Keyboard page (0x07): Left 0x50, Right 0x4F, Page Up 0x4B,
// Page Down 0x4E, Up 0x52, Down 0x51, Space 0x2C, Enter 0x28, Backspace 0x2A. Volume Up/Down and
// Scan Next/Prev live on the Consumer page (0x0C) and arrive as the low byte of the usage.
inline constexpr uint8_t kUsageNone = 0;
inline constexpr uint8_t kUsageLeft = 0x50;
inline constexpr uint8_t kUsageRight = 0x4F;
inline constexpr uint8_t kUsagePageUp = 0x4B;
inline constexpr uint8_t kUsagePageDown = 0x4E;
inline constexpr uint8_t kUsageUp = 0x52;
inline constexpr uint8_t kUsageDown = 0x51;
inline constexpr uint8_t kUsageSpace = 0x2C;
inline constexpr uint8_t kUsageEnter = 0x28;
inline constexpr uint8_t kUsageBackspace = 0x2A;
inline constexpr uint8_t kUsageVolumeUp = 0xE9;
inline constexpr uint8_t kUsageVolumeDown = 0xEA;
inline constexpr uint8_t kUsageScanNext = 0xB5;
inline constexpr uint8_t kUsageScanPrev = 0xB6;

// What a decoded key turns. A learned key replaces the default keys of its direction, so a wrong
// mapping can always be undone; with nothing learned the wide default set applies, because cheap
// remotes send only arrows, Space, Enter or the volume keys. Plain typing and any key with a
// modifier turn nothing.
constexpr Action pageActionFor(const Config& c, const uint8_t usage, const uint8_t mods) {
  if (!c.enabled || usage == kUsageNone || mods != 0) return Action::None;
  if (c.prevKeyUsage != kUsageNone && usage == c.prevKeyUsage) return Action::PrevPage;
  if (c.nextKeyUsage != kUsageNone && usage == c.nextKeyUsage) return Action::NextPage;
  if (c.prevKeyUsage == kUsageNone &&
      (usage == kUsageLeft || usage == kUsagePageUp || usage == kUsageUp || usage == kUsageBackspace ||
       usage == kUsageVolumeDown || usage == kUsageScanPrev)) {
    return Action::PrevPage;
  }
  if (c.nextKeyUsage == kUsageNone &&
      (usage == kUsageRight || usage == kUsagePageDown || usage == kUsageDown || usage == kUsageSpace ||
       usage == kUsageEnter || usage == kUsageVolumeUp || usage == kUsageScanNext)) {
    return Action::NextPage;
  }
  return Action::None;
}

// Learning a key for one direction: the other direction loses that key, so one key never means
// both. Returns false for an unusable key (none).
constexpr bool learnKey(Config& c, const bool next, const uint8_t usage) {
  if (usage == kUsageNone) return false;
  if (next) {
    c.nextKeyUsage = usage;
    if (c.prevKeyUsage == usage) c.prevKeyUsage = kUsageNone;
  } else {
    c.prevKeyUsage = usage;
    if (c.nextKeyUsage == usage) c.nextKeyUsage = kUsageNone;
  }
  return true;
}

// Known paired device only, failing closed. The live link must report its actual peer address
// (SdkRadio.cpp resolves it from NimBLE's connected client on both SDK pins; "" when it cannot,
// e.g. no or more than one connected client), that address must be the chosen remote's, and the
// chosen remote must still be a bond in NVS. A matching device NAME never suffices: two remotes of
// one model share it.
inline bool sameAddr(const char* a, const char* b) {
  return a != nullptr && b != nullptr && a[0] != '\0' && strncasecmp(a, b, 17) == 0 && strlen(a) == strlen(b);
}
inline bool peerAllowed(const Config& c, const char* linkedAddr, const bool chosenIsBonded) {
  return c.peerAddr[0] != '\0' && chosenIsBonded && sameAddr(linkedAddr, c.peerAddr);
}

enum class Why : uint8_t {
  Ok,
  Off,                // the user turned the page turner off
  MemoryNotReserved,  // the controller memory was released at boot (enabled since: restart)
  Sleeping,           // on the way to sleep
  WifiActive,         // Wi-Fi is on or about to start
  StorageBusy,        // USB drive or file transfer owns the card
  NotReading,         // no book in front, and not the pairing screen
  NoBond,             // no remote chosen: nothing the radio could link to
  BondMissing,        // the chosen remote is not bonded in NVS (reflash, other card): pair again
  PageNotShown,       // the book has not painted its page yet
  Indexing,           // the book still builds a section and needs the heap
  HeapHeld,           // the radio was stopped for the heap in this visit
  IdleNoLink,         // nothing connected for kIdleOffMs
  HeapLow,            // not enough heap for the stack beside the reader
};

// X3 numbers measured by CrossPoint on the C3 with the stack pools cut down (50,644 to 51,188 B
// taken by the stack in every X3 log, plus the reader's 32 KiB inflate block). S3 numbers with
// NimBLE's host in PSRAM (46,508 B of internal RAM measured on an X4 Pro). Neither has been
// re-measured on OrbitInk hardware; see the handoff notes.
struct Profile {
  size_t stackBytes;
  size_t startFreeBytes;  // stackBytes plus the reader's room
  size_t minimumLargest;  // the largest block needed before and after the stack
};
inline constexpr Profile kX3Profile{49152, 49152 + 32768, 32768};
inline constexpr Profile kS3Profile{46508 + 4096, 46508 + 4096 + 24576, 24576};
#ifdef FREEINK_BLE_STACK_IN_PSRAM
inline constexpr const Profile& activeProfile() { return kS3Profile; }
#else
inline constexpr const Profile& activeProfile() { return kX3Profile; }
#endif

// A radio nobody connected to for this long stops: left on, it keeps the CPU at full speed.
inline constexpr uint32_t kIdleOffMs = 30u * 1000u;
// Leaving the book for a menu keeps a linked radio this long before it stops.
inline constexpr uint32_t kElsewhereGraceMs = 5000u;

enum class Where : uint8_t { Elsewhere, Reader, PairingScreen };

struct Inputs {
  bool enabled = false;
  bool memoryReserved = false;
  bool sleeping = false;
  bool wifiOn = false;
  bool storageBusy = false;
  Where where = Where::Elsewhere;
  bool hasBond = false;
  bool bondMissing = false;  // the chosen remote was not among the bonds when the radio last came up
  bool pageShown = false;
  bool bookIndexing = false;
  bool heapHeld = false;
  bool idleStopped = false;
  Heap heap{0, 0};
};

// Conditions every phase shares, in priority order. The first four stop a running radio at once.
constexpr Why hardStop(const Inputs& in) {
  if (!in.enabled) return Why::Off;
  if (!in.memoryReserved) return Why::MemoryNotReserved;
  if (in.sleeping) return Why::Sleeping;
  if (in.wifiOn) return Why::WifiActive;
  if (in.storageBusy) return Why::StorageBusy;
  return Why::Ok;
}

// May the radio start now?
constexpr Why startVerdict(const Inputs& in, const Profile& profile = activeProfile()) {
  const Why stop = hardStop(in);
  if (stop != Why::Ok) return stop;
  const bool heapFits = in.heap.freeBytes >= profile.startFreeBytes && in.heap.largestBlock >= profile.minimumLargest;
  // Pairing is the user asking for the radio now; only the heap rule applies.
  if (in.where == Where::PairingScreen) return heapFits ? Why::Ok : Why::HeapLow;
  if (in.where != Where::Reader) return Why::NotReading;
  if (!in.hasBond) return Why::NoBond;
  if (in.bondMissing) return Why::BondMissing;
  if (!in.pageShown) return Why::PageNotShown;
  if (in.heapHeld) return Why::HeapHeld;
  if (in.idleStopped) return Why::IdleNoLink;
  if (in.bookIndexing) return Why::Indexing;
  return heapFits ? Why::Ok : Why::HeapLow;
}

// May a running radio stay up? `linked` keeps it from idling; `elsewhereMs` is how long the book
// has been out of front.
constexpr Why keepVerdict(const Inputs& in, const bool linked, const bool connecting, const uint32_t idleMs,
                          const uint32_t elsewhereMs, const Profile& profile = activeProfile()) {
  const Why stop = hardStop(in);
  if (stop != Why::Ok) return stop;
  // Heap pressure while up: the reader must keep its large block. The stack frees it on stop.
  if (in.heap.largestBlock < profile.minimumLargest / 2) return Why::HeapLow;
  if (in.where == Where::PairingScreen) return Why::Ok;
  if (in.where != Where::Reader && elsewhereMs >= kElsewhereGraceMs) return Why::NotReading;
  if (!linked && !connecting && idleMs >= kIdleOffMs) return Why::IdleNoLink;
  return Why::Ok;
}

}  // namespace bleturner
