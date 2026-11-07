#pragma once
struct FakeGPIO {
  bool x3 = true;
  bool deviceIsX3() const { return x3; }
};
inline FakeGPIO gpio;
