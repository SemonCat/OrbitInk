#pragma once
struct HalPowerManager {
  struct Lock {
    inline static int held = 0;
    Lock() { ++held; }
    ~Lock() { --held; }
  };
};
