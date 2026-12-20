#pragma once
#include <functional>
#include <Arduino.h>
// Button edges as InputManager reports them: update() samples, the press edge is reported once.
struct HostResumeGpio {
  std::function<bool()> pressNow = [] { return false; };
  bool edge = false, reported = false;
  int updates = 0;
  void update() {
    ++updates;
    const bool down = pressNow();
    edge = down && !reported;
    if (edge) reported = true;
  }
  bool wasAnyPressed() const { return edge; }
};
inline HostResumeGpio gpio;
