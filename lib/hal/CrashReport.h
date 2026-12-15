#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

// Pure crash-report decoding (no ESP-IDF dependency, host-tested in test/crash_report).
//
// On ESP32-C3 / IDF 5.5 the RISC-V panic frame's mcause reaches panic_print_backtrace() as
// either a CPU exception code (0..15) or, for SoC-level panics routed through the interrupt
// vector, the interrupt number with the interrupt bit already stripped (24..27). Only the
// abort() family (assert, task WDT, stack canary, heap corruption) supplies a panic message;
// every other panic arrives with an empty one, so the trap registers are the only evidence.
namespace crash_report {

enum class Arch : uint8_t { RiscV = 0, Xtensa = 1 };

// RISC-V (ESP32-C3, X3): mepc/mcause/mtval/ra/sp as named.
// Xtensa (ESP32-S3, X4C): the same slots carry PC / EXCCAUSE / EXCVADDR / A0 (return address) / A1 (SP).
struct Trap {
  uint32_t mepc = 0;
  uint32_t mcause = 0;
  uint32_t mtval = 0;
  uint32_t ra = 0;
  uint32_t sp = 0;
  Arch arch = Arch::RiscV;
};

// Xtensa PC chain captured by the panic hook (esp_backtrace_get_next_frame, as the IDF panic
// printer walks it), printed in the "Backtrace: PC:SP ..." form idf.py monitor / addr2line decode.
constexpr size_t MAX_BACKTRACE = 16;
struct Backtrace {
  uint32_t pc[MAX_BACKTRACE] = {};
  uint32_t sp[MAX_BACKTRACE] = {};
  uint8_t depth = 0;
  bool corrupted = false;
};

inline const char* trapCause(const uint32_t mcause) {
  switch (mcause) {
    case 0: return "Instruction address misaligned";
    case 1: return "Instruction access fault";
    case 2: return "Illegal instruction";
    case 3: return "Breakpoint";
    case 4: return "Load address misaligned";
    case 5: return "Load access fault";
    case 6: return "Store address misaligned";
    case 7: return "Store access fault";
    case 11: return "Environment call from M-mode";
    case 24: return "Interrupt watchdog timeout";
    case 25: return "Cache error";
    case 26: return "Memory protection fault";
    case 27: return "Hardware stack guard fault";
    default: return "Unknown trap";
  }
}

// Xtensa EXCCAUSE (Xtensa ISA, as named by ESP-IDF xtensa panic_arch.c).
inline const char* xtensaCause(const uint32_t exccause) {
  switch (exccause) {
    case 0: return "IllegalInstruction";
    case 1: return "Syscall";
    case 2: return "InstructionFetchError";
    case 3: return "LoadStoreError";
    case 4: return "Level1Interrupt";
    case 5: return "Alloca";
    case 6: return "IntegerDivideByZero";
    case 8: return "Privileged";
    case 9: return "LoadStoreAlignment";
    case 12: return "InstrPIFDataError";
    case 13: return "LoadStorePIFDataError";
    case 14: return "InstrPIFAddrError";
    case 15: return "LoadStorePIFAddrError";
    case 16: return "InstTLBMiss";
    case 17: return "InstTLBMultiHit";
    case 18: return "InstFetchPrivilege";
    case 20: return "InstFetchProhibited";
    case 24: return "LoadStoreTLBMiss";
    case 25: return "LoadStoreTLBMultiHit";
    case 26: return "LoadStorePrivilege";
    case 28: return "LoadProhibited";
    case 29: return "StoreProhibited";
    default:
      return exccause >= 32 && exccause <= 39 ? "CoprocessorDisabled" : "Unknown exception";
  }
}

// IDF reuses EXCCAUSE 1..7 as a pseudo-cause for SoC-level panics (esp_private/panic_reason.h,
// PANIC_RSN_*). The panic hook cannot see which meaning applies, so reports name both.
inline const char* xtensaPseudoCause(const uint32_t exccause) {
  switch (exccause) {
    case 1: return "Debug exception";
    case 2: return "Double exception";
    case 3: return "Unhandled kernel exception";
    case 4: return "Coprocessor exception";
    case 5: return "Interrupt wdt timeout on CPU0";
    case 6: return "Interrupt wdt timeout on CPU1";
    case 7: return "Cache error";
    default: return nullptr;
  }
}

inline std::string xtensaCauseText(const uint32_t exccause) {
  const char* pseudo = xtensaPseudoCause(exccause);
  return pseudo ? std::string(xtensaCause(exccause)) + " or SoC panic: " + pseudo : xtensaCause(exccause);
}

// esp_reset_reason_t values (esp_system.h, IDF 5.5).
inline const char* resetReasonName(const int reason) {
  static const char* const names[] = {"UNKNOWN", "POWERON", "EXT",   "SW",    "PANIC",      "INT_WDT",
                                      "TASK_WDT", "WDT",    "DEEPSLEEP", "BROWNOUT", "SDIO", "USB",
                                      "JTAG",     "EFUSE",  "PWR_GLITCH", "CPU_LOCKUP"};
  return reason >= 0 && reason < static_cast<int>(sizeof(names) / sizeof(names[0])) ? names[reason] : "INVALID";
}

// One-line reason for the on-device crash screen: the abort message when there is one, otherwise
// the decoded trap with its PC, otherwise empty (caller shows its generic "no reason" text).
inline std::string summary(const char* panicMessage, const Trap* trap) {
  if (panicMessage && panicMessage[0] != '\0') return panicMessage;
  if (!trap) return "";
  if (trap->arch == Arch::Xtensa) {
    char buffer[128];
    snprintf(buffer, sizeof(buffer), "%s (EXCCAUSE=%u) at PC 0x%08X", xtensaCauseText(trap->mcause).c_str(),
             static_cast<unsigned>(trap->mcause), static_cast<unsigned>(trap->mepc));
    return buffer;
  }
  char buffer[96];
  snprintf(buffer, sizeof(buffer), "%s (mcause=%u) at PC 0x%08X", trapCause(trap->mcause),
           static_cast<unsigned>(trap->mcause), static_cast<unsigned>(trap->mepc));
  return buffer;
}

inline std::string trapLines(const Trap& trap) {
  if (trap.arch == Arch::Xtensa) {
    char buffer[224];
    snprintf(buffer, sizeof(buffer), "Trap: %s\nEXCCAUSE: %u\nPC: 0x%08X\nEXCVADDR: 0x%08X\nA0: 0x%08X\nSP: 0x%08X",
             xtensaCauseText(trap.mcause).c_str(), static_cast<unsigned>(trap.mcause),
             static_cast<unsigned>(trap.mepc), static_cast<unsigned>(trap.mtval), static_cast<unsigned>(trap.ra),
             static_cast<unsigned>(trap.sp));
    return buffer;
  }
  char buffer[160];
  snprintf(buffer, sizeof(buffer), "Trap: %s\nMCAUSE: %u\nMEPC: 0x%08X\nMTVAL: 0x%08X\nRA: 0x%08X\nSP: 0x%08X",
           trapCause(trap.mcause), static_cast<unsigned>(trap.mcause), static_cast<unsigned>(trap.mepc),
           static_cast<unsigned>(trap.mtval), static_cast<unsigned>(trap.ra), static_cast<unsigned>(trap.sp));
  return buffer;
}

// `withSp` = false for sources that record PCs only (the flash core-dump summary).
inline std::string backtraceLine(const Backtrace& bt, const bool withSp = true) {
  std::string line = "Backtrace:";
  const size_t depth = bt.depth < MAX_BACKTRACE ? bt.depth : MAX_BACKTRACE;
  char item[24];
  for (size_t i = 0; i < depth; i++) {
    if (withSp) {
      snprintf(item, sizeof(item), " 0x%08X:0x%08X", static_cast<unsigned>(bt.pc[i]), static_cast<unsigned>(bt.sp[i]));
    } else {
      snprintf(item, sizeof(item), " 0x%08X", static_cast<unsigned>(bt.pc[i]));
    }
    line += item;
  }
  if (bt.corrupted) line += " |<-CORRUPTED";
  return line;
}

}  // namespace crash_report
