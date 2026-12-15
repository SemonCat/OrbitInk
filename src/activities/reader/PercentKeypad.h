#pragma once

#include <cstdint>

// Numeric keypad for "Go to %" (CrossPoint 2.1.0 EpubReaderPercentSelectionActivity keypad,
// adapted to OrbitInk's physical buttons). Pure state machine, host-tested in test/cp21_ux.
//
//   1 2 3
//   4 5 6
//   7 8 9
//   Del 0 OK
//
// The first digit replaces the starting percent; later digits append. A digit that would pass 100
// is refused (the value stays as it is), so the result is always 0..100. Del drops the last digit.
class PercentKeypad {
 public:
  static constexpr int COLUMNS = 3;
  static constexpr int ROWS = 4;
  static constexpr int8_t KEY_DELETE = -1;
  static constexpr int8_t KEY_OK = -2;
  static constexpr int8_t KEYS[ROWS * COLUMNS] = {1, 2, 3, 4, 5, 6, 7, 8, 9, KEY_DELETE, 0, KEY_OK};

  enum class Outcome : uint8_t { Changed, Refused, Confirmed };

  explicit PercentKeypad(const int initialPercent)
      : value_(initialPercent < 0 ? 0 : initialPercent > 100 ? 100 : initialPercent) {}

  int value() const { return value_; }
  int focus() const { return focus_; }
  bool typed() const { return typed_; }

  // Acts on one key (a KEYS value).
  Outcome press(const int8_t key) {
    if (key == KEY_OK) return Outcome::Confirmed;
    int next = 0;
    if (key == KEY_DELETE) {
      next = value_ / 10;
    } else if (key >= 0 && key <= 9) {
      next = typed_ ? value_ * 10 + key : key;
    } else {
      return Outcome::Refused;
    }
    if (next > 100) return Outcome::Refused;
    value_ = next;
    typed_ = true;
    return Outcome::Changed;
  }

  // Acts on the focused key (the Select button).
  Outcome pressFocused() { return press(KEYS[focus_]); }

  // Moves the focus, wrapping at the edges.
  void move(const int rows, const int columns) {
    const int row = ((focus_ / COLUMNS + rows) % ROWS + ROWS) % ROWS;
    const int column = ((focus_ % COLUMNS + columns) % COLUMNS + COLUMNS) % COLUMNS;
    focus_ = static_cast<int8_t>(row * COLUMNS + column);
  }
  void setFocus(const int index) {
    if (index >= 0 && index < ROWS * COLUMNS) focus_ = static_cast<int8_t>(index);
  }

 private:
  int value_ = 0;
  bool typed_ = false;
  int8_t focus_ = 0;
};
