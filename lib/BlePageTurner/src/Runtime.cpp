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
bool wifiOffClockRunning = false;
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
// Set when the radio came up and the chosen remote was not among the bonds: fail closed until the
// user pairs again (the reader never starts the radio for it meanwhile).
bool bondMissing = false;
// Address of the link the queued keys belong to ("" = none). A change of link drains the queue:
// keys a previous (or rejected) link left behind never act for the new one.
char keyOwnerAddr[sizeof(Config::peerAddr)] = "";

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
  in.hasBond = anyKnownRemote(*config);
  in.bondMissing = bondMissing;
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

bool isBonded(const char* addr) {
  if (addr == nullptr || addr[0] == '\0') return false;
  for (uint8_t i = 0; i < port::bondCount(); ++i) {
    if (sameAddr(port::bond(i).addr, addr)) return true;
  }
  return false;
}

void drainKeys() {
  port::KeyPress key;
  while (port::popKey(key)) {
  }
}

// Keys in the SDK's queue carry no peer: they belong to whatever link was up when they arrived.
// Whenever the link the runtime would read keys for changes (up, down, or another address), what
// is queued is dropped first.
void followKeyOwner(const char* addr) {
  const char* owner = addr != nullptr ? addr : "";
  if (strcmp(owner, keyOwnerAddr) == 0) return;
  drainKeys();
  snprintf(keyOwnerAddr, sizeof(keyOwnerAddr), "%s", owner);
}

// Known paired device only, failing closed: a link that is not provably the chosen, bonded remote
// is dropped before a single key is read.
// live: confirm the peer with the stack now (key dispatch, learning, pairing acceptance) instead
// of trusting a cached answer that a fast drop-and-reconnect could have outlived.
bool linkedToChosen(const bool live) {
  if (!port::connected()) {
    followKeyOwner("");
    return false;
  }
  const char* addr = live ? port::confirmLinkedAddr() : port::linkedAddr();
  if (peerAllowed(*config, addr, isBonded(addr))) {
    followKeyOwner(addr);
    return true;
  }
  followKeyOwner("");
  // A candidate being paired on the settings screen is service()'s to judge, not dropped here.
  if (pairingAddr[0] != '\0' && (addr[0] == '\0' || sameAddr(addr, pairingAddr))) return false;
  say(true, "Dropping link %s: not a remote paired here and bonded\n", addr[0] != '\0' ? addr : "(address unknown)");
  port::disconnect();
  return false;
}

// After the stack came up the bonds are known. Bonds of remotes not paired here (a cancelled
// candidate the stack kept, another device's card) are forgotten, since the SDK's own reconnect
// tries every bond. None of the known remotes bonded (NVS erased by a reflash, settings from
// another device's card) fails closed until the user pairs again.
bool checkBonds() {
  if (!anyKnownRemote(*config)) return true;
  for (uint8_t i = port::bondCount(); i > 0; --i) {
    const Peer other = port::bond(static_cast<uint8_t>(i - 1));
    if (other.addr != nullptr && !knownRemote(*config, other.addr) && !sameAddr(other.addr, pairingAddr)) {
      say(false, "Forgetting bond %s: not paired here\n", other.addr);
      port::forget(other.addr);
    }
  }
  if (port::bondCount() == 0) {
    bondMissing = true;
    lastWhy = Why::BondMissing;
    say(true, "No remote paired here is bonded; pair it again\n");
    return false;
  }
  bondMissing = false;
  return true;
}

// Reconnect whichever remote paired here is advertising. With one bond, the bounded single-peer
// plan of the X4C SDK (X3: poll() reconnects it). With several, no plan is armed: both pinned
// SDKs' poll() then tries each bond in turn, and every bond left is a known remote (checkBonds()).
void armBondedReconnect() {
  if (port::bondCount() != 1) return;
  const Peer only = port::bond(0);
  if (only.addr != nullptr && knownRemote(*config, only.addr)) port::armReconnect(only.addr);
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
    wifiOffClockRunning = false;
  } else if (wifiHold) {
    // An explicit flag, not a zero sentinel: the clock may read 0 (first pass) and the unsigned
    // difference must stay wrap-safe; the old "stamp 0 as 1" made 0 - 1 release the hold at once.
    if (!wifiOffClockRunning) {
      wifiOffClockRunning = true;
      wifiOffSinceMs = now;
    }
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
    // Idle passes use the cached peer (no allocation); keys are only ever acted on after a live
    // identity check below.
    const bool linked = linkedToChosen(false);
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
    // Take what is queued first, then confirm the link that queued it is still the chosen remote:
    // a fast switch to another (same-named) remote inside the cache window drops these keys.
    constexpr size_t kBatch = 16;
    port::KeyPress batch[kBatch];
    size_t queued = 0;
    while (queued < kBatch && port::popKey(batch[queued])) ++queued;
    if (queued == 0) return false;
    if (!linked || s.where != Where::Reader || !linkedToChosen(true)) {
      drainKeys();
      return false;
    }
    bool acted = false;
    for (size_t i = 0; i < queued; ++i) {
      // Only the press acts: some remotes send a fixed release frame however long the button is
      // held. Only the book in front takes it; elsewhere the key is dropped, never queued.
      if (!batch[i].pressed) continue;
      const Action a = pageActionFor(*config, batch[i].keycode, batch[i].mods);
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
        if (checkBonds()) {
          armBondedReconnect();
        } else {
          stopRadio(0);
        }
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
  wifiOffClockRunning = false;
  drainKeys();
  const bool stopped = stopRadio(timeoutMs);
  if (!stopped) say(true, "Radio did not stop before Wi-Fi\n");
  return stopped;
}

void requestStopForWifi() {
  wifiHold = true;
  wifiOffSinceMs = 0;
  wifiOffClockRunning = false;
  drainKeys();
  if (port::running() || port::stopping()) {
    port::scan(0);
    port::end(0);  // X4C: returns at once, still stopping; X3: the SDK's end() is synchronous
  }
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
  if (!startRadio(in)) return false;
  checkBonds();  // missing bonds are reported; the screen is where they get paired again
  return true;
}

bool switchOff() {
  cancelPairing();
  pairingScreen = false;
  drainKeys();
  keyOwnerAddr[0] = '\0';
  return stopRadio(1000);
}

void cancelPairing() {
  if (pairingAddr[0] == '\0') return;
  // A candidate never becomes the chosen remote unless service() accepted it. Whatever the SDK
  // bonded or connected for it meanwhile goes, so it cannot come back on a later reconnect.
  if (!knownRemote(*config, pairingAddr)) {
    if (port::connected() && sameAddr(port::linkedAddr(), pairingAddr)) port::disconnect();
    if (port::running() && isBonded(pairingAddr)) port::forget(pairingAddr);
  }
  say(false, "Pairing with %s cancelled\n", pairingAddr);
  pairingAddr[0] = '\0';
  pairingName[0] = '\0';
  drainKeys();
}

void scan(const uint32_t durationMs) {
  if (port::running()) port::scan(durationMs);
}

bool pair(const char* addr, const char* name) {
  cancelPairing();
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
  // Only the candidate itself, identified by its actual address and bonded by the stack, becomes
  // the chosen remote. An unknown address (ambiguous link) or another remote that reconnected in
  // the meantime is never taken for it.
  const char* addr = port::confirmLinkedAddr();  // live: never accept a candidate from a stale answer
  if (!sameAddr(addr, pairingAddr) || !isBonded(pairingAddr)) return false;
  const char* name = port::linkedName();
  char evicted[sizeof(Config::peerAddr)] = "";
  rememberChosen(*config, pairingAddr, evicted);
  copyField(config->peerAddr, pairingAddr, sizeof(config->peerAddr));
  copyField(config->peerName, name != nullptr && name[0] != '\0' ? name : pairingName, sizeof(config->peerName));
  config->prevKeyUsage = kUsageNone;
  config->nextKeyUsage = kUsageNone;
  bondMissing = false;
  // Remotes paired here before stay bonded and may reconnect; only a remote that fell off the
  // list and bonds of remotes never paired here are forgotten (the SDK reconnects every bond).
  if (evicted[0] != '\0') port::forget(evicted);
  for (uint8_t i = port::bondCount(); i > 0; --i) {
    const Peer other = port::bond(static_cast<uint8_t>(i - 1));
    if (other.addr != nullptr && !knownRemote(*config, other.addr)) port::forget(other.addr);
  }
  // Learned keys belong to the remote they were learned on; a new remote starts from defaults
  // (unchanged behaviour: pairing has always reset them).
  pairingAddr[0] = '\0';
  pairingName[0] = '\0';
  drainKeys();
  snprintf(keyOwnerAddr, sizeof(keyOwnerAddr), "%s", config->peerAddr);
  say(false, "Paired remote %s\n", config->peerAddr);
  return true;
}

bool forgetAll() {
  for (uint8_t i = port::bondCount(); i > 0; --i) {
    const Peer b = port::bond(static_cast<uint8_t>(i - 1));
    if (b.addr != nullptr) port::forget(b.addr);
  }
  const bool changed = anyKnownRemote(*config) || config->prevKeyUsage != 0 || config->nextKeyUsage != 0;
  config->peerAddr[0] = '\0';
  config->peerName[0] = '\0';
  for (auto& known : config->knownAddr) known[0] = '\0';
  config->prevKeyUsage = kUsageNone;
  config->nextKeyUsage = kUsageNone;
  bondMissing = false;
  if (port::connected()) port::disconnect();
  drainKeys();
  keyOwnerAddr[0] = '\0';
  return changed;
}

uint8_t foundCount() { return port::foundCount(); }
Peer found(const uint8_t index) { return port::found(index); }
Peer linked() { return {port::linkedAddr(), port::linkedName()}; }

bool pollKey(uint8_t& usage, uint8_t& mods) {
  port::poll();
  // Cheap check every pass; a key is taken for learning only after a live identity check.
  if (!linkedToChosen(false)) {
    drainKeys();
    return false;
  }
  port::KeyPress key;
  bool found = false;
  while (!found && port::popKey(key)) found = key.pressed;
  if (!found) return false;
  if (!linkedToChosen(true)) {
    drainKeys();
    return false;
  }
  usage = key.keycode;
  mods = key.mods;
  return true;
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
  wifiOffClockRunning = false;
  sleeping = false;
  lastLinkMs = 0;
  radioUpMs = 0;
  elsewhereClockRunning = false;
  elsewhereSinceMs = 0;
  lastWhy = Why::Off;
  pairingAddr[0] = '\0';
  pairingName[0] = '\0';
  pairingScreen = false;
  bondMissing = false;
  keyOwnerAddr[0] = '\0';
}
}  // namespace detail
#endif

}  // namespace bleturner
