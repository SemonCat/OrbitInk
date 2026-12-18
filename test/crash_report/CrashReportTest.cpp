#include <gtest/gtest.h>

#include "CrashReport.h"

using crash_report::Trap;

// The reported X3 crash: empty panic reason, stack inside the IDLE task. Such a report must
// still carry a decoded cause and PC instead of an empty reason line.
TEST(CrashReport, BlankReasonFallsBackToDecodedTrap) {
  Trap trap;
  trap.mcause = 24;
  trap.mepc = 0x40389514;
  EXPECT_EQ(crash_report::summary("", &trap), "Interrupt watchdog timeout (mcause=24) at PC 0x40389514");
  EXPECT_EQ(crash_report::summary(nullptr, &trap), "Interrupt watchdog timeout (mcause=24) at PC 0x40389514");
}

TEST(CrashReport, AbortMessageWinsAndNoEvidenceStaysEmpty) {
  Trap trap;
  trap.mcause = 7;
  EXPECT_EQ(crash_report::summary("assert failed: heap", &trap), "assert failed: heap");
  EXPECT_EQ(crash_report::summary("", nullptr), "");
}

TEST(CrashReport, DecodesExceptionsAndSocPanicsFromPinnedIdf) {
  EXPECT_STREQ(crash_report::trapCause(2), "Illegal instruction");
  EXPECT_STREQ(crash_report::trapCause(5), "Load access fault");
  EXPECT_STREQ(crash_report::trapCause(7), "Store access fault");
  EXPECT_STREQ(crash_report::trapCause(25), "Cache error");
  EXPECT_STREQ(crash_report::trapCause(26), "Memory protection fault");
  EXPECT_STREQ(crash_report::trapCause(27), "Hardware stack guard fault");
  EXPECT_STREQ(crash_report::trapCause(10), "Unknown trap");
  EXPECT_STREQ(crash_report::trapCause(0x80000018u), "Unknown trap");
}

TEST(CrashReport, ResetReasonNamesMatchIdfEnumAndRejectGarbage) {
  EXPECT_STREQ(crash_report::resetReasonName(4), "PANIC");
  EXPECT_STREQ(crash_report::resetReasonName(5), "INT_WDT");
  EXPECT_STREQ(crash_report::resetReasonName(9), "BROWNOUT");
  EXPECT_STREQ(crash_report::resetReasonName(15), "CPU_LOCKUP");
  EXPECT_STREQ(crash_report::resetReasonName(16), "INVALID");
  EXPECT_STREQ(crash_report::resetReasonName(-1), "INVALID");
}

TEST(CrashReport, TrapLinesCarryAllRegisters) {
  Trap trap{0x4215287E, 5, 0xDEADBEEF, 0x4038870E, 0x3FCA1420};
  const std::string lines = crash_report::trapLines(trap);
  EXPECT_NE(lines.find("Trap: Load access fault"), std::string::npos);
  EXPECT_NE(lines.find("MEPC: 0x4215287E"), std::string::npos);
  EXPECT_NE(lines.find("MTVAL: 0xDEADBEEF"), std::string::npos);
  EXPECT_NE(lines.find("RA: 0x4038870E"), std::string::npos);
  EXPECT_NE(lines.find("SP: 0x3FCA1420"), std::string::npos);
}

// X4C (ESP32-S3): Xtensa frames reuse the Trap slots as PC/EXCCAUSE/EXCVADDR/A0/A1 and are labelled
// with Xtensa register names, never as RISC-V mcause values.
TEST(CrashReport, XtensaTrapUsesXtensaNamesAndCauses) {
  Trap trap{0x42012345, 28, 0x00000004, 0x82012300, 0x3FCEB000};
  trap.arch = crash_report::Arch::Xtensa;
  EXPECT_EQ(crash_report::summary("", &trap), "LoadProhibited (EXCCAUSE=28) at PC 0x42012345");
  const std::string lines = crash_report::trapLines(trap);
  EXPECT_NE(lines.find("Trap: LoadProhibited"), std::string::npos);
  EXPECT_NE(lines.find("EXCCAUSE: 28"), std::string::npos);
  EXPECT_NE(lines.find("PC: 0x42012345"), std::string::npos);
  EXPECT_NE(lines.find("EXCVADDR: 0x00000004"), std::string::npos);
  EXPECT_NE(lines.find("A0: 0x82012300"), std::string::npos);
  EXPECT_NE(lines.find("SP: 0x3FCEB000"), std::string::npos);
  EXPECT_EQ(lines.find("MCAUSE"), std::string::npos);
  EXPECT_STREQ(crash_report::xtensaCause(29), "StoreProhibited");
  EXPECT_STREQ(crash_report::xtensaCause(0), "IllegalInstruction");
  EXPECT_STREQ(crash_report::xtensaCause(33), "CoprocessorDisabled");
}

TEST(CrashReport, XtensaAmbiguousLowCausesNameBothReadings) {
  // IDF reuses EXCCAUSE 1..7 for SoC-level panics (interrupt watchdog, cache error, ...).
  Trap trap{0x40380000, 5, 0, 0, 0};
  trap.arch = crash_report::Arch::Xtensa;
  EXPECT_EQ(crash_report::summary(nullptr, &trap),
            "Alloca or SoC panic: Interrupt wdt timeout on CPU0 (EXCCAUSE=5) at PC 0x40380000");
  EXPECT_EQ(crash_report::xtensaCauseText(7), "Unknown exception or SoC panic: Cache error");
  EXPECT_EQ(crash_report::xtensaCauseText(0), "IllegalInstruction");
}

TEST(CrashReport, BacktraceLineMatchesIdfMonitorFormat) {
  crash_report::Backtrace bt;
  bt.pc[0] = 0x42012345;
  bt.sp[0] = 0x3FCEB000;
  bt.pc[1] = 0x42000ABC;
  bt.sp[1] = 0x3FCEB020;
  bt.depth = 2;
  EXPECT_EQ(crash_report::backtraceLine(bt), "Backtrace: 0x42012345:0x3FCEB000 0x42000ABC:0x3FCEB020");
  EXPECT_EQ(crash_report::backtraceLine(bt, false), "Backtrace: 0x42012345 0x42000ABC");
  bt.corrupted = true;
  EXPECT_EQ(crash_report::backtraceLine(bt), "Backtrace: 0x42012345:0x3FCEB000 0x42000ABC:0x3FCEB020 |<-CORRUPTED");
  bt.depth = 200;  // never reads past the array
  EXPECT_EQ(crash_report::backtraceLine(bt).find("Backtrace:"), 0u);
}

TEST(CrashReport, RiscVReportIsUnchangedByDefault) {
  Trap trap{0x4215287E, 5, 0xDEADBEEF, 0x4038870E, 0x3FCA1420};
  EXPECT_EQ(trap.arch, crash_report::Arch::RiscV);
  EXPECT_EQ(crash_report::trapLines(trap),
            "Trap: Load access fault\nMCAUSE: 5\nMEPC: 0x4215287E\nMTVAL: 0xDEADBEEF\nRA: 0x4038870E\nSP: 0x3FCA1420");
}
