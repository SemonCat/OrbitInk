#include "FakeRadio.h"

FakeRadio radio;

namespace bleturner::port {
bool compiledIn() { return true; }
bool begin() {
  ++radio.begins;
  radio.running = radio.beginOk;
  return radio.beginOk;
}
bool end(uint32_t) {
  ++radio.ends;
  radio.running = false;
  radio.connected = false;
  radio.scanning = false;
  if (radio.stopCallsLeft > 0) {
    --radio.stopCallsLeft;
    radio.stoppingNow = true;
    return false;
  }
  radio.stoppingNow = false;
  return true;
}
bool running() { return radio.running; }
bool stopping() { return radio.stoppingNow; }
bool connected() {
  if (!radio.connected) radio.cacheValid = false;
  return radio.connected;
}
bool connecting() { return radio.connecting; }
bool scanning() { return radio.scanning; }
void poll() {}
bool popKey(KeyPress& out) {
  if (radio.keys.empty()) return false;
  out = radio.keys.front();
  radio.keys.pop_front();
  return true;
}
const char* liveAddr() { return radio.connected && radio.reportsAddr ? radio.linkedAddr.c_str() : ""; }
const char* linkedAddr() {
  if (!radio.connected) {
    radio.cacheValid = false;
    return "";
  }
  if (!radio.cacheValid) {
    radio.cachedAddr = liveAddr();
    radio.cacheValid = !radio.cachedAddr.empty();
  }
  return radio.cachedAddr.c_str();
}
const char* confirmLinkedAddr() {
  ++radio.liveResolves;
  radio.cachedAddr = liveAddr();
  radio.cacheValid = !radio.cachedAddr.empty();
  return radio.cachedAddr.c_str();
}
const char* linkedName() { return radio.connected ? radio.linkedName.c_str() : ""; }
bool armReconnect(const char* addr) {
  radio.armed = addr;
  return true;
}
void scan(uint32_t ms) { radio.scanning = ms != 0; }
bool connect(const char* addr) {
  radio.cacheValid = false;
  radio.connectTarget = addr;
  return radio.running;
}
void disconnect() {
  radio.cacheValid = false;
  ++radio.disconnects;
  radio.connected = false;
}
void forget(const char* addr) {
  radio.forgotten.push_back(addr);
  for (auto it = radio.bonds.begin(); it != radio.bonds.end(); ++it) {
    if (it->first == addr) {
      radio.bonds.erase(it);
      break;
    }
  }
}
bool takeConnectFailure(char*, size_t) { return false; }
uint8_t bondCount() { return static_cast<uint8_t>(radio.bonds.size()); }
Peer bond(uint8_t i) { return {radio.bonds[i].first.c_str(), radio.bonds[i].second.c_str()}; }
uint8_t foundCount() { return static_cast<uint8_t>(radio.found.size()); }
Peer found(uint8_t i) { return {radio.found[i].first.c_str(), radio.found[i].second.c_str()}; }
uint32_t nowMs() { return radio.now; }
}  // namespace bleturner::port
