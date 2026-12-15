#pragma once
// Minimal Epub for EpubReaderUtils.h: only the cache directory matters to progress persistence.
#include <string>
class Epub {
 public:
  Epub(std::string path, const std::string& cacheDir) : path_(std::move(path)), cache_(cacheDir + "/epub_test") {}
  const std::string& getCachePath() const { return cache_; }
  bool load(bool, bool) { return true; }
  float calculateProgress(int, float) const { return 0.0f; }

 private:
  std::string path_;
  std::string cache_;
};
