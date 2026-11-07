#pragma once
namespace BoardConfig {
enum class Board { XteinkX3, XteinkX4 };
struct Config {
  Board board = Board::XteinkX4;
  int batteryAdc = -1;
  struct { int gaugeAddr = 0; } batteryGauge;
};
inline Config ACTIVE;
}
