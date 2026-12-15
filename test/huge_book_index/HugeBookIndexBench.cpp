// Usage: HugeBookIndexBench <chapters> <heapCapBytes or 0> <order: reversed|spine>
// One line: built verified aborted refused peak_bytes allocations zip_bytes_read ms
#include <cstdio>
#include <cstdlib>
#include <string>

#include "HugeBookFixture.h"

int main(int argc, char** argv) {
  const int count = argc > 1 ? std::atoi(argv[1]) : 5000;
  const size_t cap = argc > 2 ? static_cast<size_t>(std::atol(argv[2])) : 0;
  const bool reversed = !(argc > 3 && std::string(argv[3]) == "spine");
  const auto r = hugebook::runIndex(count, cap, reversed);
  std::printf("order=%s chapters=%d cap=%zu built=%d verified=%d aborted=%d refused=%zu peak=%zu allocs=%zu zipread=%zu readcalls=%zu ms=%.1f\n",
              reversed ? "reversed" : "spine", count, cap, r.built, r.verified, r.aborted, r.refused, r.peakBytes, r.allocations, r.zipBytesRead, r.readCalls, r.ms);
  return r.verified ? 0 : 1;
}
