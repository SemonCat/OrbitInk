#pragma once
// In-memory directory tree for SdCardFontRegistry discovery tests.
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct HostDirTree {
  // path -> child names (directories end with '/')
  std::map<std::string, std::vector<std::string>> dirs;
  void clear() { dirs.clear(); }
  void addFile(const std::string& dir, const std::string& name) { ensure(dir).push_back(name); }
  void addDir(const std::string& parent, const std::string& name) {
    ensure(parent).push_back(name + "/");
    ensure(parent + "/" + name);
  }
  std::vector<std::string>& ensure(const std::string& d) { return dirs[d]; }
};
inline HostDirTree hostTree;

class HalFile {
 public:
  HalFile() = default;
  HalFile(std::string path, std::string name, bool dir) : path_(std::move(path)), name_(std::move(name)), dir_(dir), open_(true) {}
  explicit operator bool() const { return open_; }
  bool isDirectory() const { return dir_; }
  void close() { open_ = false; }
  void getName(char* out, size_t n) const { snprintf(out, n, "%s", name_.c_str()); }
  HalFile openNextFile() {
    auto it = hostTree.dirs.find(path_);
    if (it == hostTree.dirs.end() || next_ >= it->second.size()) return {};
    std::string child = it->second[next_++];
    const bool isDir = !child.empty() && child.back() == '/';
    if (isDir) child.pop_back();
    return HalFile(path_ + "/" + child, child, isDir);
  }

 private:
  std::string path_, name_;
  bool dir_ = false, open_ = false;
  size_t next_ = 0;
};

struct HostStorage {
  HalFile open(const char* path) {
    if (hostTree.dirs.count(path) == 0) return {};
    const char* slash = strrchr(path, '/');
    return HalFile(path, slash ? slash + 1 : path, true);
  }
  bool exists(const char* path) { return hostTree.dirs.count(path) != 0; }
};
inline HostStorage Storage;
