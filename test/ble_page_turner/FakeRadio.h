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
  // X4C SDK: end(timeout) may return before the stack is down. This many more end() calls are
  // needed after the first; meanwhile stopping() is true.
  int stopCallsLeft = 0;
  bool stoppingNow = false;
  bool reportsAddr = true;  // false: the X3 SDK generation (name only)
  std::string linkedAddr;  // the ACTUAL peer of the current link
  std::string linkedName;
  // SdkRadio's cached answer: survives until a link-down is observed, connect()/disconnect(),
  // or a live confirmation. Lets a test reproduce a stale peer after a fast switch.
  std::string cachedAddr;
  bool cacheValid = false;
  int liveResolves = 0;  // confirmLinkedAddr() calls (the allocating NimBLE query on device)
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
  // The link dropped and another remote linked between two polls: connected never read false,
  // so a cached answer would still name the previous peer.
  void switchPeerWithoutObservedDrop(const std::string& addr, const std::string& name) {
    linkedAddr = addr;
    linkedName = name;
  }
};
extern FakeRadio radio;
