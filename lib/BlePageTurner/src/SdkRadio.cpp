// RadioPort over the pinned SDK's BleKeyboardHost. Two API generations are supported:
//   - freeink-sdk-x4c @f588436 (X4C, CrossPoint 2.1.0's pin; same API as the earlier 5e94fe7):
//     end(timeout) -> bool, isStopping(), connectedAddr(), armSelectedPeerReconnect(). Detected
//     by its BleRemoteProfiles.h header.
//   - freeink-sdk @566fce3 (X3): end() is void and blocks until the stack is down, and the SDK
//     does not report the linked address.
// Both keep several bonds. With no reconnect plan armed, poll() tries the bonds round-robin (one
// connect attempt per back-off period); the X4C SDK tries only the selected peer while
// armSelectedPeerReconnect() is in effect. Whichever bond comes up, its identity is read from
// NimBLE's connected client (resolveLinkedAddr()), never assumed from what was asked for.
// Neither SDK checkout is modified.
#if defined(FREEINK_CAP_BLE_HID_HOST) && FREEINK_CAP_BLE_HID_HOST

#include <BleKeyboardHost.h>
#include <NimBLEDevice.h>
#include <esp_timer.h>

#include <cstdio>
#include <cstring>

#include "RadioPort.h"

#if __has_include(<BleRemoteProfiles.h>)
#define BLETURNER_SDK_HAS_STOPPING 1
#else
#define BLETURNER_SDK_HAS_STOPPING 0
#endif

namespace bleturner::port {
namespace {
freeink::BleKeyboardHost& hid() { return freeink::BleKeyboardHost::getInstance(); }

// The actual peer of the live link, read from NimBLE itself (the SDK's own client is one of
// NimBLEDevice's clients) rather than from what the SDK was asked to connect to. "" whenever it is
// not exactly one connected client with a non-null address, or when the X4C SDK's own report
// disagrees: the runtime then fails closed. Resolved once per link; a dropped link clears it.
char resolvedAddr[18] = "";
bool resolved = false;
int64_t resolvedAtUs = 0;
// A definite answer is re-checked this often while the link stays up, so a drop and reconnect to
// another remote between two polls is still seen (getConnectedClients() allocates; not per call).
constexpr int64_t RECHECK_US = 500 * 1000;

void invalidate() {
  resolved = false;
  resolvedAddr[0] = '\0';
}

// live=true always asks NimBLE (one small allocation); false may serve the cached answer, which
// is only used to decide whether a link needs dropping, never to act on a key or a pairing.
const char* resolveLinkedAddr(const bool live) {
  if (!hid().isRunning() || !hid().isConnected()) {
    invalidate();
    return resolvedAddr;
  }
  const int64_t now = esp_timer_get_time();
  if (!live && resolved && now - resolvedAtUs < RECHECK_US) return resolvedAddr;
  resolvedAtUs = now;
  resolvedAddr[0] = '\0';
  const std::vector<NimBLEClient*> clients = NimBLEDevice::getConnectedClients();
  if (clients.size() == 1 && clients[0] != nullptr) {
    const NimBLEAddress peer = clients[0]->getPeerAddress();
    if (!peer.isNull()) snprintf(resolvedAddr, sizeof(resolvedAddr), "%s", peer.toString().c_str());
  }
#if BLETURNER_SDK_HAS_STOPPING
  const char* sdk = hid().connectedAddr();
  if (resolvedAddr[0] != '\0' && sdk != nullptr && sdk[0] != '\0' && strcasecmp(sdk, resolvedAddr) != 0) {
    resolvedAddr[0] = '\0';  // two answers for one link: ambiguous
  }
#endif
  // Only a definite answer is kept; an empty one is retried on the next call.
  resolved = resolvedAddr[0] != '\0';
  return resolvedAddr;
}
}  // namespace

bool compiledIn() { return true; }
bool begin() { return hid().begin("OrbitInk"); }
bool end(const uint32_t timeoutMs) {
  invalidate();
#if BLETURNER_SDK_HAS_STOPPING
  return hid().end(timeoutMs);
#else
  (void)timeoutMs;
  hid().end();
  return true;
#endif
}
bool running() { return hid().isRunning(); }
bool stopping() {
#if BLETURNER_SDK_HAS_STOPPING
  return hid().isStopping();
#else
  return false;
#endif
}
bool connected() {
  // A link seen down drops the cached peer at once: the next link, however fast it comes back,
  // is resolved afresh.
  const bool up = hid().isConnected();
  if (!up) invalidate();
  return up;
}
bool connecting() { return hid().isConnecting(); }
bool scanning() { return hid().isScanning(); }
void poll() { hid().poll(); }

bool popKey(KeyPress& out) {
  freeink::KeyEvent ev;
  if (!hid().popKey(ev)) return false;
  out.keycode = ev.keycode;
  out.mods = ev.mods;
  out.pressed = ev.pressed;
  return true;
}

const char* linkedAddr() { return resolveLinkedAddr(false); }
const char* confirmLinkedAddr() { return resolveLinkedAddr(true); }
const char* linkedName() { return hid().isConnected() ? hid().connectedName() : ""; }

bool armReconnect(const char* addr) {
  if (addr == nullptr || addr[0] == '\0') return false;
#if BLETURNER_SDK_HAS_STOPPING
  return hid().armSelectedPeerReconnect(addr);
#else
  // poll() reconnects the (single) bond by itself.
  return true;
#endif
}

void scan(const uint32_t durationMs) {
  if (durationMs == 0) {
    hid().stopScan();
  } else {
    hid().startScan(durationMs);
  }
}
bool connect(const char* addr) {
  invalidate();
  return hid().connect(addr);
}
void disconnect() {
  invalidate();
  hid().disconnect();
}
void forget(const char* addr) { hid().forget(addr); }
bool takeConnectFailure(char* out, const size_t outLen) { return hid().takeConnectFailure(out, outLen); }
uint8_t bondCount() { return hid().pairedCount(); }
Peer bond(const uint8_t index) { return {hid().paired(index).addr, hid().paired(index).name}; }
uint8_t foundCount() { return hid().deviceCount(); }
Peer found(const uint8_t index) { return {hid().device(index).addr, hid().device(index).name}; }
uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL); }

}  // namespace bleturner::port

#endif
