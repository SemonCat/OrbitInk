#pragma once
#include "../X4cStubLog.h"
using gpio_num_t = int;
inline int gpio_set_level(gpio_num_t pin, uint32_t level) {
  x4cEvents.push_back({"setLevel", pin, static_cast<int>(level)});
  return 0;
}
inline int gpio_hold_dis(gpio_num_t pin) {
  x4cEvents.push_back({"holdDis", pin, 0});
  return 0;
}
