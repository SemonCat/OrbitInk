#pragma once

#include <cstdint>

#include "ProgressTimestamp.h"

namespace ReadingPositionPolicy {

// A reading event (new origin time and owner) is recorded only for a deliberate navigation: a page
// turn, TOC/percent/link jump or an explicit return to the start. `positionEstablished` is false
// while this book has no saved position on this device; then a deliberate navigation counts even
// when it lands on the page already shown (e.g. "go to start" on a first open), because it is the
// first position the user chose.
constexpr bool shouldStamp(bool logicalPositionChanged, bool navigationRequested, bool inFootnote,
                           bool positionEstablished = true) {
  if (!navigationRequested || inFootnote) return false;
  return logicalPositionChanged || !positionEstablished;
}

// progress.bin is written only once this book has a position: loaded at open, applied from a
// remote, or chosen by a deliberate navigation. The first render of a book without one (the text
// reference or page 0 the reader picks on its own) is not a reading position: saving it would
// create a local event that a later sync could push over another device's real progress, or a
// timestamp-less record that holds a later pull. Exit, sleep, reflow, cache-clear and footnote
// saves all go through this.
constexpr bool mayPersist(bool positionEstablished) { return positionEstablished; }

// Seconds precision can legitimately give consecutive page turns the same value. Only a clock
// that is invalid or moved backwards destroys chronology; equal seconds remain a valid tie that
// the sync policy resolves deterministically from the fetched server record.
constexpr uint64_t timestampAfterChange(uint64_t previous, uint64_t current) {
  if (!ProgressTimestamp::valid(current)) return 0;
  if (ProgressTimestamp::valid(previous) && current < previous) return 0;
  return current;
}

}  // namespace ReadingPositionPolicy
