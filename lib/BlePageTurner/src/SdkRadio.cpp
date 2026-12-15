// RadioPort over the pinned SDK's BleKeyboardHost. Two API generations are supported:
//   - freeink-sdk-x4c @5e94fe7 (X4C): end(timeout) -> bool, isStopping(), connectedAddr(),
//     armSelectedPeerReconnect(). Detected by its BleRemoteProfiles.h header.
//   - freeink-sdk @566fce3 (X3): end() is void and blocks until the stack is down, the linked
//     address is not reported and poll() reconnects every bond (the runtime keeps one bond only).
// Neither SDK checkout is modified.
#if defined(FREEINK_CAP_BLE_HID_HOST) && FREEINK_CAP_BLE_HID_HOST

#include <BleKeyboardHost.h>
#include <esp_timer.h>

#include "RadioPort.h"

#if __has_include(<BleRemoteProfiles.h>)
#define BLETURNER_SDK_HAS_STOPPING 1
#else
#define BLETURNER_SDK_HAS_STOPPING 0
#endif

namespace bleturner::port {
namespace {
freeink::BleKeyboardHost& hid() { return freeink::BleKeyboardHost::getInstance(); }
}  // namespace

bool compiledIn() { return true; }
bool begin() { return hid().begin("OrbitInk"); }
bool end(const uint32_t timeoutMs) {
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
bool connected() { return hid().isConnected(); }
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

const char* linkedAddr() {
#if BLETURNER_SDK_HAS_STOPPING
  return hid().isConnected() ? hid().connectedAddr() : "";
#else
  return "";
#endif
}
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
bool connect(const char* addr) { return hid().connect(addr); }
void disconnect() { hid().disconnect(); }
void forget(const char* addr) { hid().forget(addr); }
bool takeConnectFailure(char* out, const size_t outLen) { return hid().takeConnectFailure(out, outLen); }
uint8_t bondCount() { return hid().pairedCount(); }
Peer bond(const uint8_t index) { return {hid().paired(index).addr, hid().paired(index).name}; }
uint8_t foundCount() { return hid().deviceCount(); }
Peer found(const uint8_t index) { return {hid().device(index).addr, hid().device(index).name}; }
uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL); }

}  // namespace bleturner::port

#endif
