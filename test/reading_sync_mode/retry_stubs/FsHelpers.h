#pragma once
#include <string>
namespace FsHelpers {
inline bool hasEpubExtension(const std::string& name) {
  return name.size() >= 5 && name.compare(name.size() - 5, 5, ".epub") == 0;
}
}  // namespace FsHelpers
