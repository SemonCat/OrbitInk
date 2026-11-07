#pragma once
class RenderLock {
 public:
  static inline bool busy = false;
  static inline bool held = false;
  explicit RenderLock(bool) { held = !busy; }
  bool locked() const { return held; }
  ~RenderLock() { held = false; }
};
