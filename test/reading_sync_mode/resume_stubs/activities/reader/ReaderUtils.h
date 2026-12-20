#pragma once
#include "MappedInputManager.h"
// The press the compare's poll consumed was a forward page turn (the side key in the scenario).
namespace ReaderUtils {
struct PageTurnResult {
  bool prev;
  bool next;
  bool fromTilt;
};
inline bool pressIsPageTurn = true;
inline PageTurnResult detectPageTurn(const MappedInputManager&) { return {false, pressIsPageTurn, false}; }
}  // namespace ReaderUtils
