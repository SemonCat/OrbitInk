#pragma once

#include <cstdint>

// Next-page glyph preload on the render task while a reader page is idle
// (EpubReaderActivity::renderIdle()). The zh-TW builds keep the older main-loop preload off
// (CustomZhTwProfile::IDLE_PAGE_PREWARM_ENABLED); this one runs instead, so button polling never
// waits for it. Pure decisions, unit-tested in test/idle_prewarm.
namespace idle_prewarm {

// Wait after the page is shown and after the last input before any work.
inline constexpr uint32_t SETTLE_MS = 400;
// Section still building, turns queued, framebuffer lent out, lock taken: look again later.
inline constexpr uint32_t BUSY_RETRY_MS = 250;
// Below the heap floor: look again less often.
inline constexpr uint32_t HEAP_RETRY_MS = 1000;
// Busy or heap retries per shown page; then the page is left alone until the next render.
inline constexpr uint8_t MAX_RETRIES = 12;
// One vector rasterization slice under the render lock, then the lock is released for at least
// one main-loop pass (10 ms awake, 50 ms in the X3 reader idle poll).
inline constexpr uint32_t VECTOR_SLICE_MS = 15;
inline constexpr uint32_t SLICE_GAP_MS = 20;

// Scan: scan-mode pass over the next page, then the SD .cpfont prewarm of what it recorded (one
// step, the scan state never outlives the lock). Input stops it at the next 16-codepoint check,
// except inside a font style whose arena rebuild has begun: that style finishes first (at most
// SdCardFont::MAX_PAGE_GLYPHS records and bitmaps), so the reused glyphs are never thrown away.
// Vector: rasterize the next page's glyphs into an X4C TTF/OTF face's PSRAM cache, a slice per
// step -- the scan records text but never rasterizes. Input stops it after the current word.
enum class Stage : uint8_t { None, Scan, Vector, Done };

struct Inputs {
  Stage stage = Stage::None;
  bool samePosition = false;    // chapter, page and reader font are those the job was armed for
  bool nextPageLaidOut = false;  // the next page is readable now (nextPageLaidOut() below)
  bool held = false;            // turns queued, automatic turns or a remote position pending
  bool frameBuffer = false;     // not lent to a parser
  bool heapOk = false;          // heapOk() below
  uint32_t sinceShownMs = 0;
  uint32_t sinceInputMs = 0;
  uint8_t retries = 0;
};

// A chapter still being laid out (the build runs a few pages ahead of the reader) already serves
// every page below pageCount, from the build or from a partial file, so its next page can be
// preloaded as soon as it exists; one not yet laid out waits.
constexpr bool nextPageLaidOut(const bool haveSection, const int currentPage, const int pageCount) {
  return haveSection && currentPage >= 0 && currentPage + 1 < pageCount;
}

// While the chapter builds, the preload must not take the heap the build itself is gated on.
constexpr bool heapOk(const bool building, const uint32_t freeHeap, const uint32_t maxAlloc,
                      const uint32_t renderFloor, const uint32_t buildFloor, const uint32_t maxAllocFloor) {
  return freeHeap > (building && buildFloor > renderFloor ? buildFloor : renderFloor) && maxAlloc > maxAllocFloor;
}

// Milliseconds from `then` to `now` on the wrapping millis() clock; 0 when `then` is not before
// `now` (an input the main loop noted after `now` was sampled), never a wrapped-around huge value.
constexpr uint32_t elapsedMs(const uint32_t now, const uint32_t then) {
  const auto delta = static_cast<int32_t>(now - then);
  return delta > 0 ? static_cast<uint32_t>(delta) : 0;
}

enum class Action : uint8_t { Drop, Wait, Run };

struct Decision {
  Action action;
  uint32_t delayMs;
  bool countsRetry;
};

constexpr uint32_t remainingSettle(const uint32_t sinceMs) { return sinceMs >= SETTLE_MS ? 0 : SETTLE_MS - sinceMs; }

constexpr Decision decide(const Inputs& in) {
  if (in.stage == Stage::None || in.stage == Stage::Done || !in.samePosition) return {Action::Drop, 0, false};
  const uint32_t shown = remainingSettle(in.sinceShownMs);
  const uint32_t input = remainingSettle(in.sinceInputMs);
  const uint32_t settle = shown > input ? shown : input;
  if (settle > 0) return {Action::Wait, settle, false};
  const bool busy = !in.nextPageLaidOut || in.held || !in.frameBuffer;
  if (busy || !in.heapOk) {
    if (in.retries >= MAX_RETRIES) return {Action::Drop, 0, false};
    return {Action::Wait, busy ? BUSY_RETRY_MS : HEAP_RETRY_MS, true};
  }
  return {Action::Run, 0, false};
}

// Stage after a step that was not cancelled. `vectorFace`: the reader font is a prefetchable vector
// face. `vectorFinished`: the last vector slice reached the end of the page.
constexpr Stage nextStage(const Stage stage, const bool vectorFace, const bool vectorFinished) {
  if (stage == Stage::Scan) return vectorFace ? Stage::Vector : Stage::Done;
  if (stage == Stage::Vector) return vectorFinished ? Stage::Done : Stage::Vector;
  return Stage::Done;
}

// A cancelled step keeps its stage and counts a retry: input or a render request stopped it. A
// render re-arms the job; otherwise it resumes once input has settled again.
constexpr uint32_t delayAfterStep(const Stage next, const bool cancelled) {
  if (cancelled) return BUSY_RETRY_MS;
  return next == Stage::Done ? 0 : SLICE_GAP_MS;
}

}  // namespace idle_prewarm
