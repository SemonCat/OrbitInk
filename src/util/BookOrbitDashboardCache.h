#pragma once

#include <BookOrbitCatalogClient.h>
#include <BookOrbitOwnerId.h>

#include <cstdint>
#include <string>
#include <vector>

// Owner-scoped cache of the BookOrbit dashboard for the Journal Home (plan.md phase 2,
// "能快速進書"). Home reads only this file -- never the network -- so it paints at once from local
// data; the library refreshes the cache after it is already online, one bounded request at a time.
//
// Contents: the goal/streak/total widgets, the server's continue-reading row, and the
// "系列下一本" (up-next-in-series), "最近新增" (recently-added) and "想讀" (want-to-read) rows,
// at most Client::MAX_DASHBOARD_BOOKS each. Highlights are out of scope and never stored.
//
// File: /.crosspoint/bookorbit/lib_<key>/dashboard.bin, owner in its header, replaced atomically.
// A refresh that fails keeps the previous rows; an authentication failure is recorded so Home can
// say so instead of presenting stale data as current.
namespace BookOrbitDashboard {

using Client = BookOrbitCatalogClient;

enum Row : uint8_t { CONTINUE = 0, UP_NEXT = 1, RECENTLY_ADDED = 2, WANT_TO_READ = 3, ROW_COUNT = 4 };

struct Data {
  uint32_t savedAt = 0;     // last successful refresh (Unix seconds; 0 = clock unknown or never)
  uint32_t attemptAt = 0;   // last refresh attempt
  uint8_t lastError = 0;    // Client::Error of the last attempt (OK when it succeeded)
  bool hasWidgets = false;  // goal/streak/total came from the server at least once
  bool rowKnown[ROW_COUNT] = {};  // the server answered for this row (an empty row is still known)
  Client::DashboardWidgets widgets;  // continueReading is held in rows[CONTINUE] instead
  std::vector<Client::DashboardBook> rows[ROW_COUNT];

  bool authFailed() const {
    return lastError == Client::AUTH_FAILED || lastError == Client::NO_CREDENTIALS;
  }
};

std::string encode(const BookOrbitOwnerId& owner, const Data& data);
bool decode(const BookOrbitOwnerId& owner, const std::string& bytes, Data& out);

class Cache {
 public:
  Cache(const BookOrbitOwnerId& owner, BookOrbitSha256Fn sha256);
  bool enabled() const { return !owner_.isZero(); }
  bool load(Data& out);
  bool save(const Data& data);
  const std::string& path() const { return path_; }

 private:
  BookOrbitOwnerId owner_;
  std::string path_;
};

class Source {
 public:
  virtual ~Source() = default;
  virtual Client::Error widgets(Client::DashboardWidgets& out) = 0;
  virtual Client::Error section(const char* type, std::vector<Client::DashboardBook>& out) = 0;
  virtual bool shouldStop() { return false; }  // a button press hands the screen back at once
};

// Fetches the widgets and each row in turn into `data` (rows that fail keep their old books),
// records the attempt and saves. Returns the first error that ended the refresh, OK otherwise.
// UNSUPPORTED rows (an older server) are simply not shown; AUTH/permission stop the refresh.
Client::Error refresh(Cache& cache, Source& source, uint32_t now, Data& data);

// True when the cache is older than `maxAgeSeconds` (or never refreshed, or the clock is unknown).
bool stale(const Data& data, uint32_t now, uint32_t maxAgeSeconds);

}  // namespace BookOrbitDashboard
