#pragma once
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <map>
#include <string>
#include "activities/RenderLock.h"

constexpr int O_WRONLY = 1, O_CREAT = 2, O_APPEND = 4;
struct FakeDisk {
  std::map<std::string, std::string> files;
  bool ready = true, readOnly = false, failRename = false, failClose = false;
  size_t writeLimit = SIZE_MAX;
  unsigned opens = 0, writes = 0;
};
inline FakeDisk disk;

class HalFile {
  std::string path;
 public:
  HalFile() = default;
  explicit HalFile(const char* p) : path(p) {}
  explicit operator bool() const { return !path.empty(); }
  size_t fileSize() const { return disk.files.at(path).size(); }
  bool close() {
    assert(!RenderLock::held);
    path.clear();
    return !disk.failClose;
  }
  size_t write(const char* bytes, size_t length) {
    assert(!RenderLock::held);
    ++disk.writes;
    const size_t written = std::min(length, disk.writeLimit);
    disk.files[path].append(bytes, written);
    return written;
  }
  uint8_t getError() const { return disk.writeLimit == SIZE_MAX ? 0 : 1; }
};
class HalStorage {
 public:
  enum class PathStatus { Present, Absent, Error };
  bool ready() const { return disk.ready; }
  bool ensureDirectoryExists(const char*) { return disk.ready && !disk.readOnly; }
  HalFile open(const char* path, int) {
    assert(!RenderLock::held);
    ++disk.opens;
    if (!disk.ready || disk.readOnly) return {};
    disk.files.try_emplace(path);
    return HalFile(path);
  }
  PathStatus probePath(const char* path) const {
    return disk.files.count(path) ? PathStatus::Present : PathStatus::Absent;
  }
  bool remove(const char* path) {
    if (disk.readOnly) return false;
    return disk.files.erase(path) != 0;
  }
  bool rename(const char* from, const char* to) {
    if (disk.failRename || disk.readOnly) return false;
    disk.files[to] = disk.files.at(from);
    disk.files.erase(from);
    return true;
  }
};
inline HalStorage Storage;
