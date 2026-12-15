#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "util/BookOrbitDashboardCache.h"

// Which cached dashboard books fill the Journal Home after the local ones (plan.md phase 2,
// "首頁先畫本機最近閱讀和封面"). Pure selection, host-tested in test/dashboard_home_model.
//
// Local recent books always come first and keep their order. Remaining slots take, in order: the
// server's continue-reading row (books read on another device), 系列下一本, 想讀, then 最近新增.
// A book already shown -- locally or by an earlier row -- is never shown twice.
namespace bookorbit_home {

struct RemotePick {
  BookOrbitDashboard::Row row;
  size_t index;  // into data.rows[row]
};

inline std::vector<RemotePick> pickRemote(const std::vector<std::string>& localBookIds,
                                          const BookOrbitDashboard::Data& data, const size_t freeSlots) {
  using namespace BookOrbitDashboard;
  std::vector<RemotePick> picks;
  if (freeSlots == 0) return picks;
  std::vector<std::string> shown = localBookIds;
  static constexpr Row ORDER[] = {CONTINUE, UP_NEXT, WANT_TO_READ, RECENTLY_ADDED};
  for (const Row row : ORDER) {
    const auto& books = data.rows[row];
    for (size_t i = 0; i < books.size() && picks.size() < freeSlots; ++i) {
      const std::string& id = books[i].id;
      bool dup = id.empty();
      for (const auto& s : shown) dup = dup || s == id;
      if (dup) continue;
      shown.push_back(id);
      picks.push_back({row, i});
    }
    if (picks.size() >= freeSlots) break;
  }
  return picks;
}

// Numbers for the Journal strip's one-line summary; -1 means "not shown".
struct Summary {
  int goalDone = -1;
  int goalTarget = -1;
  int streakDays = -1;
  int readingHours = -1;  // local, all books (GlobalReadingStats)
  int readingMinutes = -1;  // shown instead of hours below one hour
};

inline Summary summarize(const BookOrbitDashboard::Data* data, const uint32_t localReadingSeconds) {
  Summary s;
  if (data != nullptr && data->hasWidgets) {
    if (data->widgets.hasGoal && data->widgets.goalBooks > 0) {
      s.goalDone = data->widgets.completedBooks;
      s.goalTarget = data->widgets.goalBooks;
    }
    if (data->widgets.hasStreak && data->widgets.currentStreak > 0) s.streakDays = data->widgets.currentStreak;
  }
  if (localReadingSeconds >= 3600) {
    s.readingHours = static_cast<int>(localReadingSeconds / 3600);
  } else if (localReadingSeconds >= 60) {
    s.readingMinutes = static_cast<int>(localReadingSeconds / 60);
  }
  return s;
}

}  // namespace bookorbit_home
