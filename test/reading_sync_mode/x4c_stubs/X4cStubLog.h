#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
// Everything the X4C timer-wake code does to GPIO and I2C, in order.
struct X4cStubEvent {
  std::string what;
  int pin;
  int value;
};
inline std::vector<X4cStubEvent> x4cEvents;
