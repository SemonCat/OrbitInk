#pragma once

// Bluetooth page turner: the rules, pure and constexpr so host tests can run them with a pretend
// clock and a pretend heap. Adapted from CrossPoint 2.0.0 lib/BlePageTurner (RadioPolicy.h,
// BlePageTurner.h; MIT, Copyright (c) 2025 CrossPoint Reader organization) for OrbitInk:
//   - The radio and Wi-Fi never run together (Why::WifiActive): the ESP32-C3 shares one antenna
//     and one small heap between them, and the X4C follows the same rule.
//   - Only remotes the user paired on this device are ever reconnected or listened to
//     (peerAllowed): the chosen one plus up to kMaxKnownRemotes - 1 paired before it. Whichever of
//     them is bonded and advertising reconnects (CrossPoint 2.1.0 "reconnect to whichever bonded
//     remote is advertising"); any other bond in NVS is forgotten when the radio comes up.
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

inline constexpr size_t kMaxKnownRemotes = 4;

// Saved settings (ble-page-turner.json). peerAddr is the chosen (most recently paired) remote;
// knownAddr holds the others the user paired here, most recent first. Strangers are never added:
// only a pairing completed on the settings screen (service()) puts an address here.
struct Config {
  uint8_t enabled = 0;
  char peerAddr[18] = "";
  char peerName[32] = "";
  char knownAddr[kMaxKnownRemotes - 1][18] = {};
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
// "AA:BB:CC:DD:EE:FF" (either case), the only form a saved address may take.
inline bool wellFormedAddr(const char* a) {
  if (a == nullptr || strlen(a) != 17) return false;
  for (size_t i = 0; i < 17; ++i) {
    const char c = a[i];
    if (i % 3 == 2) {
      if (c != ':') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

// A remote the user paired on this device (the chosen one or a remembered one).
inline bool knownRemote(const Config& c, const char* addr) {
  if (sameAddr(addr, c.peerAddr)) return true;
  for (const auto& known : c.knownAddr) {
    if (sameAddr(addr, known)) return true;
  }
  return false;
}
inline bool anyKnownRemote(const Config& c) {
  if (c.peerAddr[0] != '\0') return true;
  for (const auto& known : c.knownAddr) {
    if (known[0] != '\0') return true;
  }
  return false;
}
// linkedIsBonded: the LINKED address is a bond in NVS right now.
inline bool peerAllowed(const Config& c, const char* linkedAddr, const bool linkedIsBonded) {
  return linkedIsBonded && knownRemote(c, linkedAddr);
}
// A newly paired remote becomes the chosen one; the previous choice is remembered (most recent
// first), duplicates collapse, and the oldest falls off a full list. Returns the address that fell
// off (its bond should be forgotten), or "" when none did.
inline void rememberChosen(Config& c, const char* newAddr, char (&evicted)[18]) {
  evicted[0] = '\0';
  char previous[18] = "";
  if (c.peerAddr[0] != '\0' && !sameAddr(c.peerAddr, newAddr)) memcpy(previous, c.peerAddr, sizeof(previous));
  // Drop newAddr (it becomes the choice) and any duplicate of the previous choice from the list.
  char kept[kMaxKnownRemotes - 1][18] = {};
  size_t n = 0;
  if (previous[0] != '\0') memcpy(kept[n++], previous, sizeof(previous));
  for (const auto& known : c.knownAddr) {
    if (known[0] == '\0' || sameAddr(known, newAddr) || sameAddr(known, previous)) continue;
    if (n < kMaxKnownRemotes - 1) {
      memcpy(kept[n++], known, sizeof(kept[0]));
    } else if (evicted[0] == '\0') {
      memcpy(evicted, known, sizeof(evicted));
    }
  }
  memcpy(c.knownAddr, kept, sizeof(kept));
}
// Forgets one remote from the choice and the list (forget-one or a bond the user removed).
inline void forgetKnown(Config& c, const char* addr) {
  for (auto& known : c.knownAddr) {
    if (sameAddr(known, addr)) known[0] = '\0';
  }
}

enum class Why : uint8_t {
  Ok,
  Off,                // the user turned the page turner off
  MemoryNotReserved,  // the controller memory was released at boot (enabled since: restart)
  Sleeping,           // on the way to sleep
  WifiActive,         // Wi-Fi is on or about to start
  StorageBusy,        // USB drive or file transfer owns the card
  NotReading,         // no book in front, and not the pairing screen
  NoBond,             // no remote paired here: nothing the radio could link to
  BondMissing,        // none of the remotes paired here is bonded in NVS (reflash, other card): pair again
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
  bool hasBond = false;      // at least one remote was paired here (anyKnownRemote)
  bool bondMissing = false;  // none of the known remotes was among the bonds when the radio last came up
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
