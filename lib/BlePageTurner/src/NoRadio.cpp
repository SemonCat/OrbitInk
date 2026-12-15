// RadioPort for builds without BLE (and the simulator): nothing ever runs, every start is refused.
#if !(defined(FREEINK_CAP_BLE_HID_HOST) && FREEINK_CAP_BLE_HID_HOST) && !defined(BLETURNER_TESTING)

#include "RadioPort.h"

namespace bleturner::port {

bool compiledIn() { return false; }
bool begin() { return false; }
bool end(uint32_t) { return true; }
bool running() { return false; }
bool stopping() { return false; }
bool connected() { return false; }
bool connecting() { return false; }
bool scanning() { return false; }
void poll() {}
bool popKey(KeyPress&) { return false; }
const char* linkedAddr() { return ""; }
const char* confirmLinkedAddr() { return ""; }
const char* linkedName() { return ""; }
bool armReconnect(const char*) { return false; }
void scan(uint32_t) {}
bool connect(const char*) { return false; }
void disconnect() {}
void forget(const char*) {}
bool takeConnectFailure(char*, size_t) { return false; }
uint8_t bondCount() { return 0; }
Peer bond(uint8_t) { return {"", ""}; }
uint8_t foundCount() { return 0; }
Peer found(uint8_t) { return {"", ""}; }
uint32_t nowMs() { return 0; }

}  // namespace bleturner::port

#endif
