#pragma once
#include <Epub.h>
#include <ProgressRecord.h>
namespace EpubReaderUtils {
inline bool haveProgress = false, saveWorks = true;
inline int spine = 0, page = 0, pages = 0, saves = 0;
inline uint64_t timestamp = 0;
inline bool legacy = false;
inline ProgressRecord::Owner owner;  // account recorded with the last save (ProgressRecord)
inline bool loadProgress(const std::string&, int& s, int& p, int& n, uint64_t& t, bool& l, ProgressRecord::Owner& o) {
  s = spine; p = page; n = pages; t = timestamp; l = legacy; o = owner; return haveProgress;
}
inline bool loadProgress(const std::string& c, int& s, int& p, int& n, uint64_t& t, bool& l) {
  ProgressRecord::Owner ignored;
  return loadProgress(c, s, p, n, t, l, ignored);
}
inline bool saveProgressAt(const std::string&, int s, int p, int n, uint64_t t, bool = false,
                           const ProgressRecord::Owner& o = {}) {
  ++saves;
  if (!saveWorks) return false;
  spine = s; page = p; pages = n; timestamp = t; owner = o; haveProgress = true;
  return true;
}
inline bool saveProgress(Epub& e, int s, int p, int n, uint64_t t, bool l = false, const ProgressRecord::Owner& o = {}) {
  return saveProgressAt(e.getCachePath(), s, p, n, t, l, o);
}
}
