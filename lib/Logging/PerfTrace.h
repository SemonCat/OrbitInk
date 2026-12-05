#pragma once

// Optional boot and page-turn timing trace for X3 latency work.
//
// Compiled out unless ORBITINK_PERF_TRACE is defined non-zero, so production builds carry no
// code, data or timing change. Enable it for a measurement build only, for example:
//
//   PLATFORMIO_BUILD_FLAGS="-DORBITINK_PERF_TRACE=1" pio run -e x3_zh_tw_custom
//
// mark() stores a timestamp into a fixed RAM queue and returns: no serial I/O, no heap. flush()
// prints the queued marks as "[PERF] <name> us=<micros> a=<a> b=<b> d=<detail>" lines. The main
// loop calls it only while no render is in flight, and it prints nothing until 300 ms have passed
// since the last mark, so the printing lands outside the intervals being measured. Marks taken
// while the queue is full are counted and reported, never silently lost. `name` must be a string
// literal; `detail` is copied.
#include <cstdint>

#if defined(ORBITINK_PERF_TRACE) && ORBITINK_PERF_TRACE

namespace perftrace {
void mark(const char* name, uint32_t a = 0, uint32_t b = 0, const char* detail = nullptr);
void flush();
}  // namespace perftrace

#define PERF_MARK(...) ::perftrace::mark(__VA_ARGS__)
#define PERF_FLUSH() ::perftrace::flush()

#else

#define PERF_MARK(...) \
  do {                 \
  } while (0)
#define PERF_FLUSH() \
  do {               \
  } while (0)

#endif
