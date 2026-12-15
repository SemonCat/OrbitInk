#pragma once
#include <deque>
#include <string>
#include <vector>

#include "RadioPort.h"

// A scripted BleKeyboardHost: what the runtime asked of it, and what it reports back.
struct FakeRadio {
  bool beginOk = true;
  bool running = false;
  bool connected = false;
  bool connecting = false;
  bool scanning = false;
  bool reportsAddr = true;  // false: the X3 SDK generation (name only)
  std::string linkedAddr;
  std::string linkedName;
  std::deque<bleturner::port::KeyPress> keys;
  std::vector<std::pair<std::string, std::string>> bonds;
  std::vector<std::pair<std::string, std::string>> found;
  std::vector<std::string> forgotten;
  std::string armed;
  std::string connectTarget;
  int begins = 0;
  int ends = 0;
  int disconnects = 0;
  uint32_t now = 0;
  void link(const std::string& addr, const std::string& name) {
    connected = true;
    linkedAddr = addr;
    linkedName = name;
  }
};
extern FakeRadio radio;
