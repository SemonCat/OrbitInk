#pragma once

#include <BookOrbitCatalogClient.h>
#include <BookOrbitOwnerId.h>

#include <string>

// Optional media only. One scratch download (96 KiB, 256 KiB on X3), one decoder, and at most
// 48 small 1-bit BMPs per owner. No full-library bitmaps or server-provided URLs enter this cache.
class BookOrbitCoverCache {
 public:
  explicit BookOrbitCoverCache(const BookOrbitOwnerId& owner);
  std::string pathFor(const std::string& bookId) const;
  bool available(const std::string& bookId) const;
  // Read-only lookup for surfaces that never fetch (Home): this owner's cached cover when it is a
  // complete BMP, else "". No directory scan, recovery, download or write.
  static std::string cachedPath(const BookOrbitOwnerId& owner, const std::string& bookId);
  bool fetch(BookOrbitCatalogClient::Session& session, const std::string& bookId,
             const BookOrbitCatalogClient::AbortCallback& abort, const std::vector<std::string>& visibleIds,
             bool x3Device = false);

 private:
  std::string directory;
  bool makeRoom(const std::vector<std::string>& visibleIds);
};
