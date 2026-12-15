#pragma once

#include <cstddef>
#include <cstdint>

#include "BlePageTurner.h"

// The radio as the runtime sees it. One implementation is linked into each build: SdkRadio.cpp
// over the pinned SDK's BleKeyboardHost (two API generations: the X3 pin and the X4C pin),
// NoRadio.cpp for builds without BLE, and the host tests' fake.
namespace bleturner::port {

struct KeyPress {
  uint8_t keycode = 0;
  uint8_t mods = 0;
  bool pressed = true;
};

bool compiledIn();
bool begin();
// Stops the stack, waiting up to timeoutMs; false while it is still stopping.
bool end(uint32_t timeoutMs);
bool running();
bool stopping();
bool connected();
bool connecting();
bool scanning();
void poll();
bool popKey(KeyPress& out);
// The live link. linkedAddr is "" on an SDK that does not report it.
const char* linkedAddr();
const char* linkedName();
// Reconnect to this bonded remote only.
bool armReconnect(const char* addr);
// durationMs 0 stops a scan.
void scan(uint32_t durationMs);
bool connect(const char* addr);
void disconnect();
void forget(const char* addr);
bool takeConnectFailure(char* out, size_t outLen);
uint8_t bondCount();
Peer bond(uint8_t index);
uint8_t foundCount();
Peer found(uint8_t index);
uint32_t nowMs();

}  // namespace bleturner::port
