#pragma once
#include <vector>
struct MappedInputManager {
  std::vector<bool> injected;  // true = next page
  void injectRemotePageTurn(bool next) { injected.push_back(next); }
};
