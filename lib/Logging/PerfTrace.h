#pragma once

// Optional boot and page-turn timing trace for X3 latency work.
//
// Compiled out unless ORBITINK_PERF_TRACE is defined non-zero, so production builds carry no
// code, data or timing change. Enable it for a measurement build only, for example:
//
//   PLATFORMIO_BUILD_FLAGS="-DORBITINK_PERF_TRACE=1" pio run -e x3_zh_tw_custom
//
// mark() stores a timestamp into a fixed RAM queue and returns: no serial I/O, no heap. flush()
// prints the queued marks as "[PERF] <name> us=<micros> a=<a> b=<b> d=<detail>" lines. It prints
// nothing until 300 ms have passed since the last mark, prints at most 12 lines per call, and stops
// early when a new mark arrives or the optional busy() callback reports work in flight (the main
// loop passes "a render is running"). Printing therefore stays outside the intervals being measured.
// Marks taken while the queue is full are counted and reported, never silently lost. `name` must
// be a string literal; `detail` is copied.
//
// Limits: timestamps come from micros() on the task that marks. The main loop marks input.press
// after its gpio.update() poll, so a press is stamped when the firmware sees it, not when the
// button closed: the reader-idle poll period (up to 50 ms) and the 5 ms debounce come before it.
// Panel BUSY waits are marked in HalPowerManager. Wall-clock press-to-panel timing needs an
// external probe; this trace does not provide an end-to-end device number by itself.
//
// Footprint: the queue is 128 entries of 44 bytes, about 5.6 KiB of .bss plus a few counters, so a
// trace build starts with that much less heap than the production build it characterizes. SD font
// caching is heap-gated (retention floor, union, resident and reuse gates, arena retries), so a
// trace build can take a different prewarm path near those limits. The reader marks
// render.prewarm_heap (a = free heap, b = largest free block) just before each page's prewarm, so
// every trace shows the heap those gates saw. Reading the largest free block walks the heap, and
// that cost falls between render.page and render.prewarm in trace builds only. The queue is sized
// to hold a whole boot plus the first render without drops.
#include <cstdint>

#if defined(ORBITINK_PERF_TRACE) && ORBITINK_PERF_TRACE

namespace perftrace {
void mark(const char* name, uint32_t a = 0, uint32_t b = 0, const char* detail = nullptr);
void flush(bool (*busy)() = nullptr);
}  // namespace perftrace

#define PERF_MARK(...) ::perftrace::mark(__VA_ARGS__)
#define PERF_FLUSH(...) ::perftrace::flush(__VA_ARGS__)

#else

#define PERF_MARK(...) \
  do {                 \
  } while (0)
#define PERF_FLUSH(...) \
  do {                  \
  } while (0)

#endif
