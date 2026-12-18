#pragma once

#include <cstdint>
#include <initializer_list>

// Row model of the Bluetooth page-turner settings screen (BleSettingsActivity), pure so the host
// tests pin it (test/ble_page_turner/BleSettingsRowsTest.cpp).
//
// Unpairing erases the bond, the chosen remote and its learned keys, so it is its own row and
// takes two presses: the first arms it (the row then reads 再按一次確認取消配對), a second press on
// the same row within ARM_MS erases. Moving the focus, Back, leaving the screen or the timeout
// disarms it. The paired remote's own row only shows its name and link state; Confirm on it does
// nothing, so the focus a finished pairing lands on (that row) can never erase anything.
namespace blesettings {

enum class Row : uint8_t { Enabled, Pair, Paired, LearnNext, LearnPrev, ResetKeys, Unpair, Restart };

constexpr int MAX_FIXED_ROWS = 7;

// The fixed rows, in screen order. Returns their count.
inline int fixedRows(const bool enabled, const bool memoryReserved, const bool paired, Row (&out)[MAX_FIXED_ROWS]) {
  int n = 0;
  out[n++] = Row::Enabled;
  if (!enabled) return n;
  if (!memoryReserved) {
    out[n++] = Row::Restart;
    return n;
  }
  if (!paired) {
    out[n++] = Row::Pair;
    return n;
  }
  for (const Row r : {Row::Paired, Row::LearnNext, Row::LearnPrev, Row::ResetKeys, Row::Unpair, Row::Pair}) out[n++] = r;
  return n;
}

// The row a finished pairing focuses: the new remote's own (harmless) row.
inline int focusAfterPairing() { return 1; }

class UnpairGuard {
 public:
  static constexpr unsigned long ARM_MS = 5000;

  // A Confirm on the Unpair row at `now`: true only for the second press of an armed guard.
  bool press(const unsigned long now) {
    if (armed_ && now - armedAt_ <= ARM_MS) {
      armed_ = false;
      return true;
    }
    armed_ = true;
    armedAt_ = now;
    return false;
  }
  // Focus moved, Back, screen left, or any other row activated.
  void cancel() { armed_ = false; }
  // True while armed; expires after ARM_MS.
  bool armed(const unsigned long now) {
    if (armed_ && now - armedAt_ > ARM_MS) armed_ = false;
    return armed_;
  }

 private:
  bool armed_ = false;
  unsigned long armedAt_ = 0;
};

}  // namespace blesettings
