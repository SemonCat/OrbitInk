#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>

#include "BlePageTurnerPolicy.h"

// Bluetooth page turner: one paired BLE HID remote turns the pages of the book in front.
//
// Every call below runs on the firmware's main loop (the settings screen's loop() included): the
// module needs no locks of its own. The radio starts and stops synchronously inside those calls,
// bounded by the SDK's own timeouts, and never from the render task.
//
// What the module does with a press: Host::deliver hands NextPage/PrevPage to the firmware, which
// queues it as an ordinary page-turn button press for the next activity loop. The module saves no
// reading progress, writes no book state and never restarts the device; the page turn that follows
// is the reader's own, exactly as for a side key.
namespace bleturner {

struct Host {
  Heap (*heap)();
  // Frees rebuildable caches (SD font glyph arenas) before the stack comes up. May decline (busy
  // render): the start then waits for a later pass.
  bool (*releaseCaches)();
  // A press for the book in front. Queued on the firmware's ordinary input path.
  void (*deliver)(Action);
  // One log line; `format` ends with "\n".
  void (*log)(bool error, const char* format, va_list args);
  // Wi-Fi is on right now (any mode). Asked on every start decision, the pairing screen's included.
  bool (*wifiOn)();
};

struct Scene {
  Where where = Where::Elsewhere;
  uint32_t visit = 0;          // changes whenever the reader in front is (re)entered
  bool pageShown = false;      // the book in front has painted a page
  bool bookIndexing = false;   // the book still builds a section in the background
  bool storageBusy = false;    // USB drive or file transfer owns the card
  bool wifiOn = false;         // WiFi.getMode() != WIFI_MODE_NULL
  uint32_t nowMs = 0;
};

// memoryReserved: whether this boot kept the BT controller memory (see BlePageTurnerHost.cpp's
// btInUse()). Without it the radio cannot start until a restart.
void begin(const Host& host, Config& config, bool memoryReserved);
// Once per main-loop pass. True when a remote press was delivered this pass.
bool tick(const Scene& scene);

// Wi-Fi is about to start: stop the radio now (waiting up to timeoutMs) and keep it off until Wi-Fi
// has been off for a while. False when it did not stop in time; the caller must not start Wi-Fi.
bool beforeWifi(uint32_t timeoutMs);
// beforeWifi() without waiting: sets the same Wi-Fi hold and starts the stop; tick() finishes it.
void requestStopForWifi();
// The device is going to sleep: stop the radio (waiting up to timeoutMs). False when it did not.
bool beforeSleep(uint32_t timeoutMs);
// A section build or render found the heap short: the radio stops at the next tick and stays off
// for this book visit. Safe from any task.
void requestHeapRelease();
// True while the radio is up or changing state: keep the CPU at full speed.
bool holdsCpu();

struct Status {
  bool compiledIn;
  bool memoryReserved;
  bool running;
  bool connected;
  bool connecting;
  bool scanning;
  Why why;  // why the radio is off (or Ok)
};
Status status();

// --- Settings screen (Where::PairingScreen) ------------------------------------------------
struct Peer {
  const char* addr;
  const char* name;
};
// Start the radio for pairing now. False with status().why set when it may not.
bool switchOn();
// Stop the radio (waiting up to 1 s).
bool switchOff();
void scan(uint32_t durationMs);
// Pair (or connect) this remote. It becomes the chosen one only once it links with its own
// address and is bonded (service()). A previous candidate is cancelled first.
bool pair(const char* addr, const char* name);
// Abandon the candidate (timeout, failure, screen closed): its link is dropped and any bond the
// stack made for it is forgotten. The chosen remote is untouched.
void cancelPairing();
// Connection work while the settings screen is open. True when the Config changed (a remote being
// paired linked and became the chosen one; every other bond was forgotten): the host saves it.
bool service();
// Forget the chosen remote and every bond. True when the Config changed.
bool forgetAll();
uint8_t foundCount();
Peer found(uint8_t index);
Peer linked();
// Next decoded key of the linked remote, for key learning on the settings screen. Key events are
// never delivered as page turns while the settings screen polls them.
bool pollKey(uint8_t& usage, uint8_t& mods);
bool takeConnectFailure(char* out, size_t outLen);

#ifdef BLETURNER_TESTING
namespace detail {
void resetForTests();
}
#endif

}  // namespace bleturner
