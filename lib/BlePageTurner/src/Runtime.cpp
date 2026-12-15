// Bluetooth page turner runtime. The decision rules are BlePageTurnerPolicy.h; this file applies
// them once per main-loop pass and owns the radio's lifecycle. Structure adapted from CrossPoint
// 2.0.0 lib/BlePageTurner/src/Runtime.cpp (MIT, Copyright (c) 2025 CrossPoint Reader organization),
// rewritten for a synchronous main-loop start, a single known remote and no device restart.
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "BlePageTurner.h"
#include "RadioPort.h"

namespace bleturner {
namespace {

Heap noHeap() { return {0, 0}; }
bool noRelease() { return true; }
void noDeliver(Action) {}
void noLog(bool, const char*, va_list) {}
bool noWifi() { return false; }
constexpr Host kNoHost{noHeap, noRelease, noDeliver, noLog, noWifi};
Config noConfig;

const Host* host = &kNoHost;
Config* config = &noConfig;
bool memoryReserved = false;

// Visit state: each reader visit tries the radio once, so a refusal does not churn the heap.
uint32_t visitId = 0;
bool visitStarted = false;
bool heapHeld = false;
bool idleStopped = false;
std::atomic<bool> heapReleaseRequested{false};
// Wi-Fi arbitration: set by beforeWifi(), kept until Wi-Fi has been seen off for kWifiReleaseMs.
bool wifiHold = false;
uint32_t wifiOffSinceMs = 0;
constexpr uint32_t kWifiReleaseMs = 3000;
bool sleeping = false;
// Clocks.
uint32_t lastLinkMs = 0;
uint32_t radioUpMs = 0;
bool elsewhereClockRunning = false;
uint32_t elsewhereSinceMs = 0;
Why lastWhy = Why::Off;
// Pairing on the settings screen: a candidate becomes the chosen remote once it links.
char pairingAddr[sizeof(Config::peerAddr)] = "";
char pairingName[sizeof(Config::peerName)] = "";
bool pairingScreen = false;

void say(const bool error, const char* format, ...) {
  va_list args;
  va_start(args, format);
  host->log(error, format, args);
  va_end(args);
}

void copyField(char* dest, const char* src, const size_t size) {
  snprintf(dest, size, "%s", src != nullptr ? src : "");
}

Inputs inputsFor(const Scene& s) {
  Inputs in;
  in.enabled = config->enabled != 0;
  in.memoryReserved = memoryReserved;
  in.sleeping = sleeping;
  in.wifiOn = s.wifiOn || wifiHold || host->wifiOn();
  in.storageBusy = s.storageBusy;
  in.where = pairingScreen ? Where::PairingScreen : s.where;
  in.hasBond = config->peerAddr[0] != '\0';
  in.pageShown = s.pageShown;
  in.bookIndexing = s.bookIndexing;
  in.heapHeld = heapHeld;
  in.idleStopped = idleStopped;
  in.heap = host->heap();
  return in;
}

// Stops the stack, waiting up to timeoutMs. True once it is down.
bool stopRadio(const uint32_t timeoutMs) {
  if (!port::running() && !port::stopping()) return true;
  port::scan(0);
  const bool stopped = port::end(timeoutMs);
  if (stopped) say(false, "Radio stopped\n");
  return stopped;
}

// One synchronous start. The caches go first: font arenas are rebuildable and can hold the very
// block the stack needs. The heap is checked again after the stack came up; a stack that left the
// reader no large block is rolled back and the radio stays off for the visit.
bool startRadio(const Inputs& in) {
  if (port::running()) return true;
  if (port::stopping() && !port::end(0)) return false;
  if (!host->releaseCaches()) return false;
  Inputs after = in;
  after.heap = host->heap();
  const Why before = startVerdict(after);
  if (before != Why::Ok) {
    lastWhy = before;
    say(true, "Radio start refused (%u): free=%u largest=%u\n", static_cast<unsigned>(before),
        static_cast<unsigned>(after.heap.freeBytes), static_cast<unsigned>(after.heap.largestBlock));
    return false;
  }
  if (!port::begin()) {
    say(true, "Radio start failed in the stack\n");
    return false;
  }
  const Heap up = host->heap();
  if (up.largestBlock < activeProfile().minimumLargest) {
    say(true, "Radio rolled back: largest block %u after start\n", static_cast<unsigned>(up.largestBlock));
    port::end(0);
    heapHeld = true;
    lastWhy = Why::HeapLow;
    return false;
  }
  radioUpMs = port::nowMs();
  lastLinkMs = radioUpMs;
  say(false, "Radio up: free=%u largest=%u\n", static_cast<unsigned>(up.freeBytes),
      static_cast<unsigned>(up.largestBlock));
  return true;
}

// Known paired device only: a link to anything else is dropped before a single key is read.
bool linkedToChosen() {
  if (!port::connected()) return false;
  if (peerAllowed(*config, port::linkedAddr(), port::linkedName())) return true;
  if (pairingAddr[0] != '\0') return false;  // the settings screen decides about a candidate
  say(true, "Dropping link to a remote that is not the paired one\n");
  port::disconnect();
  return false;
}

void drainKeys() {
  port::KeyPress key;
  while (port::popKey(key)) {
  }
}

}  // namespace

void begin(const Host& h, Config& c, const bool reserved) {
  host = &h;
  config = &c;
  memoryReserved = reserved;
}

void requestHeapRelease() { heapReleaseRequested.store(true, std::memory_order_relaxed); }

bool holdsCpu() { return port::running() || port::stopping(); }

bool tick(const Scene& s) {
  const uint32_t now = s.nowMs;
  if (s.where == Where::Reader && s.visit != visitId) {
    visitId = s.visit;
    visitStarted = false;
    heapHeld = false;
    idleStopped = false;
  }
  if (heapReleaseRequested.exchange(false, std::memory_order_relaxed) && (port::running() || port::stopping())) {
    heapHeld = true;
  }
  // Wi-Fi seen off long enough: the hold set by beforeWifi() ends.
  if (s.wifiOn) {
    wifiOffSinceMs = 0;
  } else if (wifiHold) {
    if (wifiOffSinceMs == 0) wifiOffSinceMs = now == 0 ? 1 : now;
    if (now - wifiOffSinceMs >= kWifiReleaseMs) wifiHold = false;
  }
  if (s.where == Where::Reader || pairingScreen) {
    elsewhereClockRunning = false;
  } else if (!elsewhereClockRunning) {
    elsewhereClockRunning = true;
    elsewhereSinceMs = now;
  }

  Inputs in = inputsFor(s);

  if (port::stopping()) {
    port::end(0);
    return false;
  }

  if (port::running()) {
    if (heapHeld) {
      say(false, "Radio stopped for the reader's heap\n");
      stopRadio(0);
      lastWhy = Why::HeapHeld;
      return false;
    }
    port::poll();
    const bool linked = linkedToChosen();
    if (linked || port::connecting()) lastLinkMs = now;
    const Why keep = keepVerdict(in, linked, port::connecting(), now - lastLinkMs,
                                 elsewhereClockRunning ? now - elsewhereSinceMs : 0);
    if (keep != Why::Ok) {
      lastWhy = keep;
      if (keep == Why::IdleNoLink) idleStopped = true;
      if (keep == Why::HeapLow) heapHeld = true;
      say(false, "Radio stopping (%u)\n", static_cast<unsigned>(keep));
      drainKeys();
      stopRadio(0);
      return false;
    }
    if (pairingScreen) return false;  // the settings screen polls keys itself
    bool acted = false;
    port::KeyPress key;
    while (port::popKey(key)) {
      // Only the press acts: some remotes send a fixed release frame however long the button is
      // held. Only the book in front takes it; elsewhere the key is dropped, never queued.
      if (!key.pressed || !linked || s.where != Where::Reader) continue;
      const Action a = pageActionFor(*config, key.keycode, key.mods);
      if (a == Action::None) continue;
      host->deliver(a);
      acted = true;
    }
    return acted;
  }

  if (!visitStarted && s.where == Where::Reader) {
    const Why why = startVerdict(in);
    lastWhy = why;
    if (why == Why::Ok || why == Why::HeapLow) {
      // One attempt per visit, heap refusal included: retrying every pass would churn the heap.
      visitStarted = true;
      if (why == Why::Ok && startRadio(in)) {
        port::armReconnect(config->peerAddr);
      }
    }
  } else if (!port::running()) {
    lastWhy = startVerdict(in);
  }
  return false;
}

bool beforeWifi(const uint32_t timeoutMs) {
  wifiHold = true;
  wifiOffSinceMs = 0;
  drainKeys();
  const bool stopped = stopRadio(timeoutMs);
  if (!stopped) say(true, "Radio did not stop before Wi-Fi\n");
  return stopped;
}

bool beforeSleep(const uint32_t timeoutMs) {
  sleeping = true;
  drainKeys();
  return stopRadio(timeoutMs);
}

Status status() {
  Status st{};
  st.compiledIn = port::compiledIn();
  st.memoryReserved = memoryReserved;
  st.running = port::running();
  st.connected = port::connected();
  st.connecting = port::connecting();
  st.scanning = port::scanning();
  st.why = st.running ? Why::Ok : lastWhy;
  return st;
}

bool switchOn() {
  pairingScreen = true;
  Scene s;
  s.where = Where::PairingScreen;
  Inputs in = inputsFor(s);
  const Why why = startVerdict(in);
  lastWhy = why;
  if (why != Why::Ok) return false;
  return startRadio(in);
}

bool switchOff() {
  pairingScreen = false;
  pairingAddr[0] = '\0';
  pairingName[0] = '\0';
  drainKeys();
  return stopRadio(1000);
}

void scan(const uint32_t durationMs) {
  if (port::running()) port::scan(durationMs);
}

bool pair(const char* addr, const char* name) {
  pairingAddr[0] = '\0';
  if (addr == nullptr || addr[0] == '\0' || !port::running()) return false;
  port::scan(0);
  if (!port::connect(addr)) return false;
  copyField(pairingAddr, addr, sizeof(pairingAddr));
  copyField(pairingName, name, sizeof(pairingName));
  return true;
}

bool service() {
  port::poll();
  if (pairingAddr[0] == '\0' || !port::connected()) return false;
  const char* addr = port::linkedAddr();
  const char* name = port::linkedName();
  // The X3 SDK cannot report the linked address: the remote that linked right after connect() to
  // the candidate is the candidate.
  if (addr != nullptr && addr[0] != '\0' && strncasecmp(addr, pairingAddr, sizeof(pairingAddr)) != 0) return false;
  copyField(config->peerAddr, pairingAddr, sizeof(config->peerAddr));
  copyField(config->peerName, name != nullptr && name[0] != '\0' ? name : pairingName, sizeof(config->peerName));
  config->prevKeyUsage = kUsageNone;
  config->nextKeyUsage = kUsageNone;
  // One bond only: the SDK's own reconnect cycles through every bond, and only this remote may
  // ever come back.
  for (uint8_t i = port::bondCount(); i > 0; --i) {
    const Peer other = port::bond(static_cast<uint8_t>(i - 1));
    if (other.addr != nullptr && strncasecmp(other.addr, config->peerAddr, sizeof(config->peerAddr)) != 0) {
      port::forget(other.addr);
    }
  }
  pairingAddr[0] = '\0';
  pairingName[0] = '\0';
  say(false, "Paired remote %s\n", config->peerAddr);
  return true;
}

bool forgetAll() {
  for (uint8_t i = port::bondCount(); i > 0; --i) {
    const Peer b = port::bond(static_cast<uint8_t>(i - 1));
    if (b.addr != nullptr) port::forget(b.addr);
  }
  const bool changed = config->peerAddr[0] != '\0' || config->prevKeyUsage != 0 || config->nextKeyUsage != 0;
  config->peerAddr[0] = '\0';
  config->peerName[0] = '\0';
  config->prevKeyUsage = kUsageNone;
  config->nextKeyUsage = kUsageNone;
  if (port::connected()) port::disconnect();
  return changed;
}

uint8_t foundCount() { return port::foundCount(); }
Peer found(const uint8_t index) { return port::found(index); }
Peer linked() { return {port::linkedAddr(), port::linkedName()}; }

bool pollKey(uint8_t& usage, uint8_t& mods) {
  port::poll();
  port::KeyPress key;
  while (port::popKey(key)) {
    if (!key.pressed || !linkedToChosen()) continue;
    usage = key.keycode;
    mods = key.mods;
    return true;
  }
  return false;
}

bool takeConnectFailure(char* out, const size_t outLen) { return port::takeConnectFailure(out, outLen); }

#ifdef BLETURNER_TESTING
namespace detail {
void resetForTests() {
  host = &kNoHost;
  noConfig = Config{};
  config = &noConfig;
  memoryReserved = false;
  visitId = 0;
  visitStarted = false;
  heapHeld = false;
  idleStopped = false;
  heapReleaseRequested.store(false);
  wifiHold = false;
  wifiOffSinceMs = 0;
  sleeping = false;
  lastLinkMs = 0;
  radioUpMs = 0;
  elsewhereClockRunning = false;
  elsewhereSinceMs = 0;
  lastWhy = Why::Off;
  pairingAddr[0] = '\0';
  pairingName[0] = '\0';
  pairingScreen = false;
}
}  // namespace detail
#endif

}  // namespace bleturner
