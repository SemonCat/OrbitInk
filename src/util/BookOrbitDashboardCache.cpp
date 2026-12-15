#include "BookOrbitDashboardCache.h"

#include <HalStorage.h>
#include <Logging.h>

#include <cstring>

#include "AtomicFileReplace.h"
#include "BookOrbitLibraryStore.h"

namespace BookOrbitDashboard {

namespace {
constexpr char MODULE[] = "BODash";
constexpr char MAGIC[4] = {'B', 'O', 'D', 'C'};
constexpr uint8_t VERSION = 1;
constexpr size_t MAX_FILE_BYTES = 16384;
constexpr const char* ROW_TYPES[ROW_COUNT] = {nullptr, Client::SECTION_UP_NEXT, Client::SECTION_RECENTLY_ADDED,
                                              Client::SECTION_WANT_TO_READ};

void putU32(std::string& s, const uint32_t v) {
  for (int i = 0; i < 4; i++) s.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}
bool getU32(const std::string& s, size_t& at, uint32_t& v) {
  if (at + 4 > s.size()) return false;
  v = 0;
  for (int i = 0; i < 4; i++) v |= static_cast<uint32_t>(static_cast<uint8_t>(s[at + i])) << (8 * i);
  at += 4;
  return true;
}
void putStr(std::string& s, const std::string& v) {
  const size_t n = v.size() > 0xFFFF ? 0xFFFF : v.size();
  s.push_back(static_cast<char>(n & 0xFF));
  s.push_back(static_cast<char>(n >> 8));
  s.append(v, 0, n);
}
bool getStr(const std::string& s, size_t& at, std::string& v) {
  if (at + 2 > s.size()) return false;
  const size_t n = static_cast<uint8_t>(s[at]) | static_cast<size_t>(static_cast<uint8_t>(s[at + 1])) << 8;
  at += 2;
  if (at + n > s.size()) return false;
  v.assign(s, at, n);
  at += n;
  return true;
}
}  // namespace

std::string encode(const BookOrbitOwnerId& owner, const Data& d) {
  std::string s(MAGIC, 4);
  s.push_back(static_cast<char>(VERSION));
  s.append(reinterpret_cast<const char*>(owner.bytes), BookOrbitOwnerId::BYTES);
  putU32(s, d.savedAt);
  putU32(s, d.attemptAt);
  s.push_back(static_cast<char>(d.lastError));
  uint8_t flags = d.hasWidgets ? 1 : 0;
  for (int r = 0; r < ROW_COUNT; ++r) flags |= d.rowKnown[r] ? static_cast<uint8_t>(2u << r) : 0;
  s.push_back(static_cast<char>(flags));
  const auto& w = d.widgets;
  s.push_back(w.hasGoal ? 1 : 0);
  putU32(s, static_cast<uint32_t>(w.goalBooks));
  putU32(s, static_cast<uint32_t>(w.completedBooks));
  putU32(s, static_cast<uint32_t>(w.goalYear));
  s.push_back(w.hasStreak ? 1 : 0);
  putU32(s, static_cast<uint32_t>(w.currentStreak));
  putU32(s, static_cast<uint32_t>(w.longestStreak));
  s.push_back(static_cast<char>(w.lastSevenDays));
  putU32(s, w.totalBooks);
  for (const auto& row : d.rows) {
    const size_t n = row.size() < Client::MAX_DASHBOARD_BOOKS ? row.size() : Client::MAX_DASHBOARD_BOOKS;
    s.push_back(static_cast<char>(n));
    for (size_t i = 0; i < n; ++i) {
      const auto& b = row[i];
      for (const std::string* f : {&b.id, &b.title, &b.authors, &b.seriesName, &b.seriesIndex, &b.readStatus}) putStr(s, *f);
      putU32(s, b.progressPercent < 0 ? 0xFFFFFFFFu : static_cast<uint32_t>(b.progressPercent * 10.0f + 0.5f));
      s.push_back(b.hasCover ? 1 : 0);
    }
  }
  return s;
}

bool decode(const BookOrbitOwnerId& owner, const std::string& s, Data& out) {
  const size_t prefix = 5 + BookOrbitOwnerId::BYTES;
  if (s.size() < prefix || memcmp(s.data(), MAGIC, 4) != 0 || static_cast<uint8_t>(s[4]) != VERSION ||
      memcmp(s.data() + 5, owner.bytes, BookOrbitOwnerId::BYTES) != 0) {
    return false;
  }
  Data d;
  size_t at = prefix;
  uint32_t v = 0;
  if (!getU32(s, at, d.savedAt) || !getU32(s, at, d.attemptAt) || at + 2 > s.size()) return false;
  d.lastError = static_cast<uint8_t>(s[at++]);
  const uint8_t flags = static_cast<uint8_t>(s[at++]);
  d.hasWidgets = flags & 1;
  for (int r = 0; r < ROW_COUNT; ++r) d.rowKnown[r] = (flags & (2u << r)) != 0;
  auto& w = d.widgets;
  if (at >= s.size()) return false;
  w.hasGoal = s[at++] != 0;
  if (!getU32(s, at, v)) return false;
  w.goalBooks = static_cast<int32_t>(v);
  if (!getU32(s, at, v)) return false;
  w.completedBooks = static_cast<int32_t>(v);
  if (!getU32(s, at, v)) return false;
  w.goalYear = static_cast<int32_t>(v);
  if (at >= s.size()) return false;
  w.hasStreak = s[at++] != 0;
  if (!getU32(s, at, v)) return false;
  w.currentStreak = static_cast<int32_t>(v);
  if (!getU32(s, at, v)) return false;
  w.longestStreak = static_cast<int32_t>(v);
  if (at >= s.size()) return false;
  w.lastSevenDays = static_cast<uint8_t>(s[at++]);
  if (!getU32(s, at, w.totalBooks)) return false;
  for (auto& row : d.rows) {
    if (at >= s.size()) return false;
    const size_t n = static_cast<uint8_t>(s[at++]);
    if (n > Client::MAX_DASHBOARD_BOOKS) return false;
    for (size_t i = 0; i < n; ++i) {
      Client::DashboardBook b;
      for (std::string* f : {&b.id, &b.title, &b.authors, &b.seriesName, &b.seriesIndex, &b.readStatus}) {
        if (!getStr(s, at, *f)) return false;
      }
      if (!getU32(s, at, v) || at >= s.size()) return false;
      b.progressPercent = v == 0xFFFFFFFFu ? -1.0f : static_cast<float>(v) / 10.0f;
      b.hasCover = s[at++] != 0;
      if (b.id.empty()) return false;
      row.push_back(std::move(b));
    }
  }
  if (at != s.size()) return false;
  out = std::move(d);
  return true;
}

Cache::Cache(const BookOrbitOwnerId& owner, const BookOrbitSha256Fn sha256) : owner_(owner) {
  if (!owner_.isZero()) path_ = BookOrbitLibrary::ownerDirectory(owner_, sha256) + "/dashboard.bin";
}

bool Cache::load(Data& out) {
  out = Data{};
  if (!enabled() || !AtomicFileReplace::recover(MODULE, path_) || !Storage.exists(path_.c_str())) return false;
  HalFile f;
  if (!Storage.openFileForRead(MODULE, path_, f)) return false;
  const size_t size = f.fileSize();
  if (size == 0 || size > MAX_FILE_BYTES) return false;
  std::string bytes(size, '\0');
  if (f.read(&bytes[0], size) != static_cast<int>(size)) return false;
  return decode(owner_, bytes, out);
}

bool Cache::save(const Data& data) {
  if (!enabled() || !AtomicFileReplace::recover(MODULE, path_)) return false;
  const std::string bytes = encode(owner_, data);
  Storage.ensureDirectoryExists("/.crosspoint/bookorbit");
  Storage.ensureDirectoryExists(path_.substr(0, path_.rfind('/')).c_str());
  const std::string tmp = AtomicFileReplace::tmpPath(path_);
  Storage.remove(tmp.c_str());
  {
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, tmp, out)) return false;
    const bool ok = out.write(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()) == bytes.size();
    if (!out.close() || !ok) {
      Storage.remove(tmp.c_str());
      return false;
    }
  }
  return AtomicFileReplace::verifyTmp(MODULE, path_, bytes.size()) && AtomicFileReplace::promote(MODULE, path_);
}

bool stale(const Data& data, const uint32_t now, const uint32_t maxAgeSeconds) {
  if (data.savedAt == 0 || now == 0 || now < data.savedAt) return true;
  return now - data.savedAt >= maxAgeSeconds;
}

Client::Error refresh(Cache& cache, Source& source, const uint32_t now, Data& data) {
  cache.load(data);  // keep whatever the last refresh left
  data.attemptAt = now;
  Client::Error result = Client::OK;
  const auto fatal = [](const Client::Error e) {
    return e == Client::AUTH_FAILED || e == Client::NO_CREDENTIALS || e == Client::FORBIDDEN ||
           e == Client::NETWORK_ERROR || e == Client::LOW_MEMORY || e == Client::ABORTED;
  };
  bool anyOk = false;
  Client::DashboardWidgets widgets;
  Client::Error e = source.shouldStop() ? Client::ABORTED : source.widgets(widgets);
  if (e == Client::OK) {
    data.rows[CONTINUE] = std::move(widgets.continueReading);
    widgets.continueReading.clear();
    data.widgets = std::move(widgets);
    data.hasWidgets = true;
    data.rowKnown[CONTINUE] = true;
    anyOk = true;
  } else if (e != Client::UNSUPPORTED) {
    result = e;
  }
  for (int r = UP_NEXT; r < ROW_COUNT && !fatal(result); ++r) {
    if (source.shouldStop()) {
      result = Client::ABORTED;
      break;
    }
    std::vector<Client::DashboardBook> books;
    e = source.section(ROW_TYPES[r], books);
    if (e == Client::OK) {
      data.rows[r] = std::move(books);
      data.rowKnown[r] = true;
      anyOk = true;
    } else if (e == Client::UNSUPPORTED) {
      data.rows[r].clear();  // this server has no such row: show nothing rather than stale books
      data.rowKnown[r] = false;
    } else if (result == Client::OK) {
      result = e;
    }
  }
  data.lastError = static_cast<uint8_t>(result);
  if (result == Client::OK && anyOk) data.savedAt = now;
  if (!cache.save(data)) LOG_ERR(MODULE, "Could not save the dashboard cache");
  return result;
}

}  // namespace BookOrbitDashboard
