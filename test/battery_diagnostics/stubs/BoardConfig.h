#pragma once
#define FREEINK_MCU_C3 1
namespace BoardConfig {
enum class Board { XteinkX3, XteinkX4 };
struct Config {
  Board board = Board::XteinkX3;
  struct {
    int i2cSda = 20, i2cScl = 0;
    unsigned i2cHz = 400000;
    unsigned char gaugeAddr = 0x55;
  } batteryGauge;
};
inline Config ACTIVE;
}
