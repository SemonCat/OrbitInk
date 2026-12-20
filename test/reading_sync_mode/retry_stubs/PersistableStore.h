#pragma once
// Host stand-in for src PersistableStore: real JSON objects, no SD. saveToFile() counts writes and
// can be made to fail.
template <typename T>
class PersistableStore {
 public:
  static T& getInstance() {
    static T instance;
    return instance;
  }
  inline static int saves = 0;
  inline static bool saveWorks = true;
  bool saveToFile() {
    ++saves;
    return saveWorks;
  }
};
