#include "PerfTrace.h"

#if defined(ORBITINK_PERF_TRACE) && ORBITINK_PERF_TRACE

#include <Arduino.h>

#include <atomic>
#include <cstring>

#include "Logging.h"

namespace perftrace {
namespace {
struct Entry {
  const char* name;
  uint32_t us;
  uint32_t a;
  uint32_t b;
  char detail[24];
  std::atomic<bool> ready;
};

// Bounded multi-producer (main and render tasks), single-consumer (main loop) queue. A producer
// claims a slot only while the queue has room, so a published entry is never overwritten before
// flush() has printed it.
constexpr uint32_t CAPACITY = 128;
Entry entries[CAPACITY];
std::atomic<uint32_t> writeIndex{0};
std::atomic<uint32_t> readIndex{0};
std::atomic<uint32_t> dropped{0};
// Last mark time, so flush() can wait until a burst of marks (one page turn) has gone quiet.
std::atomic<uint32_t> lastMarkUs{0};
constexpr uint32_t QUIET_US = 300 * 1000;
// Lines printed per flush() call, so one main-loop pass spends at most a few ms on serial output.
constexpr uint32_t LINES_PER_FLUSH = 12;
}  // namespace

void mark(const char* name, const uint32_t a, const uint32_t b, const char* detail) {
  const uint32_t us = static_cast<uint32_t>(micros());
  uint32_t slot = writeIndex.load(std::memory_order_relaxed);
  do {
    if (slot - readIndex.load(std::memory_order_acquire) >= CAPACITY) {
      dropped.fetch_add(1, std::memory_order_relaxed);
      return;
    }
  } while (!writeIndex.compare_exchange_weak(slot, slot + 1, std::memory_order_acq_rel));
  Entry& e = entries[slot % CAPACITY];
  e.name = name;
  e.us = us;
  e.a = a;
  e.b = b;
  if (detail) {
    std::strncpy(e.detail, detail, sizeof(e.detail) - 1);
    e.detail[sizeof(e.detail) - 1] = '\0';
  } else {
    e.detail[0] = '\0';
  }
  e.ready.store(true, std::memory_order_release);
  lastMarkUs.store(us, std::memory_order_relaxed);
}

void flush(bool (*busy)()) {
  uint32_t read = readIndex.load(std::memory_order_relaxed);
  if (read == writeIndex.load(std::memory_order_acquire)) return;
  const uint32_t quietSince = lastMarkUs.load(std::memory_order_relaxed);
  if (static_cast<uint32_t>(micros()) - quietSince < QUIET_US) return;
  // Pair the micros() clock with millis() so traces align with the [ms] log prefix.
  logPrintf("INF", "PERF", "clock ms=%lu us=%lu\n", static_cast<unsigned long>(millis()),
            static_cast<unsigned long>(micros()));
  for (uint32_t printed = 0; printed < LINES_PER_FLUSH && read != writeIndex.load(std::memory_order_acquire);
       ++printed) {
    // Stop as soon as new work starts: a new mark means a measured interval is open, and busy()
    // reports a render in flight. The rest prints on a later call.
    if (lastMarkUs.load(std::memory_order_relaxed) != quietSince || (busy && busy())) return;
    Entry& e = entries[read % CAPACITY];
    if (!e.ready.load(std::memory_order_acquire)) break;  // claimed but not yet published
    logPrintf("INF", "PERF", "%s us=%lu a=%lu b=%lu d=%s\n", e.name, static_cast<unsigned long>(e.us),
              static_cast<unsigned long>(e.a), static_cast<unsigned long>(e.b), e.detail);
    e.ready.store(false, std::memory_order_relaxed);
    readIndex.store(++read, std::memory_order_release);
  }
  if (read != writeIndex.load(std::memory_order_acquire)) return;  // report drops after the backlog
  const uint32_t lost = dropped.exchange(0, std::memory_order_relaxed);
  if (lost > 0) logPrintf("INF", "PERF", "dropped n=%lu\n", static_cast<unsigned long>(lost));
}
}  // namespace perftrace

#endif
