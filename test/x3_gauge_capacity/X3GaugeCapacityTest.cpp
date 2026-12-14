#include <gtest/gtest.h>

#include <BoardConfig.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <Wire.h>
#include <X3Battery.h>
#include <X3BatteryGuard.h>
#include <esp_timer.h>

#include <set>
#include <string>

#include "BatteryDiagnosticRecord.h"
#include "BatteryDiagnostics.h"

using Loader = X3Battery::CapacityLoader;

namespace {
constexpr uint16_t TARGET = 650;

FakeGauge& fresh(uint16_t design = 3000, uint16_t learned = 3000) {
  gauge = FakeGauge{};
  gauge.set(DM_DC, design);
  gauge.set(DM_FCC, learned);
  gauge.fcc = learned;
  gauge.registers[0x08] = 3800;  // a healthy idle cell, no BatteryStatus alarms
  return gauge;
}

// Steps the loader every 10 ms, as the awake main loop would, for at most `calls`.
Loader::Outcome run(Loader& loader, int calls = 3000) {
  Loader::Outcome outcome = Loader::Pending;
  for (int i = 0; i < calls && outcome == Loader::Pending; ++i) {
    testMillis += 10;
    const uint32_t before = testMillis;
    outcome = loader.step(testMillis);
    EXPECT_LE(testMillis - before, 45u);  // one short step per call
  }
  return outcome;
}

Loader::Outcome boot() {
  Loader loader;
  return run(loader);
}

void expectClosed() {
  EXPECT_FALSE(gauge.cfg);
  EXPECT_EQ(gauge.sec, 3);
}

// Only the two capacity words and the TRM 6.1 commands; no other Data Memory
// (chemistry, EDV, charge or OTP parameters) is ever selected or written.
void expectOnlyCapacityWrites() {
  const std::set<std::string> allowed = {"W00=0414", "W00=3672", "W00=FFFF", "W00=0090", "W00=0091",
                                         "W00=0092", "W00=0030", "W3E=929D", "W3E=929F"};
  for (std::string entry : gauge.log) {
    if (entry.back() == '!') entry.pop_back();
    if (entry[0] != 'W' || entry.rfind("W40=", 0) == 0 || entry.rfind("W60=", 0) == 0) continue;
    EXPECT_TRUE(allowed.count(entry)) << entry;
  }
}

bool sent(const std::string& entry, size_t from = 0) {
  for (size_t i = from; i < gauge.log.size(); ++i) {
    if (gauge.log[i] == entry) return true;
  }
  return false;
}

size_t count(const std::string& entry) {
  size_t n = 0;
  for (const auto& e : gauge.log) n += e == entry;
  return n;
}
}  // namespace

// Edison's X3: 3000 mAh design and FCC from TI defaults on a 650 mAh cell.
TEST(X3GaugeCapacity, MismatchedDefaultIsLoadedVerifiedAndSealed) {
  fresh();
  const auto before = gauge.dm;
  EXPECT_EQ(boot(), Loader::Loaded);
  EXPECT_EQ(gauge.get(DM_DC), TARGET);
  EXPECT_EQ(gauge.get(DM_FCC), TARGET);
  EXPECT_EQ(gauge.fcc, TARGET);
  EXPECT_EQ(gauge.reinits, 1);
  expectClosed();
  expectOnlyCapacityWrites();
  gauge.set(DM_DC, 3000);
  gauge.set(DM_FCC, 3000);
  EXPECT_EQ(gauge.dm, before);  // nothing else in the block changed
}

// Edison's samples: SEC=2 (UNSEALED), CFGUPDATE clear, 3000/3000. Boot and
// timer wakes write nothing; the awake load sends only the keys still needed.
TEST(X3GaugeCapacity, ShippedUnsealedStateIsLoadedFromKeySuffixAndNeverTouchedAtBoot) {
  fresh().sec = 2;
  Loader loader;
  EXPECT_EQ(loader.recover(), Loader::Pending);
  EXPECT_EQ(gauge.writes(), 0);
  EXPECT_EQ(run(loader), Loader::Loaded);
  EXPECT_FALSE(sent("W00=0414") || sent("W00=3672"));
  EXPECT_EQ(count("W00=FFFF"), 2u);
  EXPECT_EQ(gauge.get(DM_DC), TARGET);
  EXPECT_EQ(gauge.fcc, TARGET);
  expectClosed();
  expectOnlyCapacityWrites();

  // FULL ACCESS is never shipped: a failed seal of ours, closed before any load.
  fresh().sec = 1;
  Loader full;
  EXPECT_EQ(full.recover(), Loader::Unchanged);  // closed, not yet loaded
  EXPECT_EQ(gauge.writes(), 1);                  // the seal
  expectClosed();
  EXPECT_EQ(run(full), Loader::Loaded);
  expectClosed();
}

// 650 / 2744 as seen upstream before the fix; an aged learned FCC is kept.
TEST(X3GaugeCapacity, CapacityLearnedAgainstDefaultIsReplacedSaneLearnedKept) {
  fresh(TARGET, 2744);
  EXPECT_EQ(boot(), Loader::Loaded);
  EXPECT_EQ(gauge.get(DM_FCC), TARGET);
  EXPECT_EQ(gauge.fcc, TARGET);
  expectClosed();

  fresh(3000, 560);
  EXPECT_EQ(boot(), Loader::Loaded);
  EXPECT_EQ(gauge.get(DM_DC), TARGET);
  EXPECT_EQ(gauge.get(DM_FCC), 560);
  expectClosed();
}

TEST(X3GaugeCapacity, ReadOnlyForCustomSaneAndOtherBoards) {
  fresh(1200);
  EXPECT_EQ(boot(), Loader::Unchanged);
  EXPECT_EQ(gauge.writes(), 0);
  for (const uint16_t learned : {uint16_t{560}, TARGET, uint16_t{800}}) {
    for (const uint8_t sec : {uint8_t{3}, uint8_t{2}}) {
      fresh(TARGET, learned).sec = sec;
      EXPECT_EQ(boot(), Loader::Unchanged);
      EXPECT_EQ(gauge.writes(), 0);
    }
  }
  // Impossible FCC: reported, never Loaded, nothing written.
  fresh(TARGET, 0);
  EXPECT_EQ(boot(), Loader::Failed);
  EXPECT_EQ(gauge.writes(), 0);
  // Someone else's unsealed session with a custom capacity is left alone.
  fresh(1200).sec = 2;
  Loader custom;
  EXPECT_EQ(custom.recover(), Loader::Pending);
  EXPECT_EQ(run(custom), Loader::Unchanged);
  EXPECT_EQ(gauge.writes(), 0);
  EXPECT_EQ(gauge.sec, 2);
  // A failed first read writes nothing.
  fresh().refuse = 0;
  EXPECT_EQ(boot(), Loader::Failed);
  EXPECT_EQ(gauge.writes(), 0);

  fresh();
  BoardConfig::ACTIVE.board = BoardConfig::Board::XteinkX4;
  Loader x4;
  EXPECT_EQ(x4.recover(), Loader::Pending);
  run(x4);
  EXPECT_TRUE(gauge.log.empty());
  BoardConfig::ACTIVE.board = BoardConfig::Board::XteinkX3;
}

// Each refused bus transaction still ends out of CONFIG UPDATE and sealed in
// the same boot (status-driven exit/seal retries); the next boot completes.
TEST(X3GaugeCapacity, EveryRefusedTransactionEndsClosedAndNextBootCompletes) {
  for (const uint16_t learned : {uint16_t{3000}, uint16_t{2744}}) {
    const uint16_t design = learned == 3000 ? 3000 : TARGET;
    fresh(design, learned);
    boot();
    const auto clean = gauge.log;
    for (size_t refuse = 0; refuse < clean.size(); ++refuse) {
      SCOPED_TRACE(clean[refuse] + " #" + std::to_string(refuse));
      fresh(design, learned).refuse = static_cast<int>(refuse);
      const auto outcome = boot();
      expectClosed();
      expectOnlyCapacityWrites();
      if (outcome == Loader::Loaded) {
        EXPECT_EQ(gauge.get(DM_DC), TARGET);
        EXPECT_EQ(gauge.fcc, TARGET);
      }
      EXPECT_TRUE(gauge.get(DM_DC) == design || gauge.get(DM_DC) == TARGET);

      gauge.refuse = -1;
      gauge.log.clear();
      // A refused readback reports Failed after good writes: Unchanged next.
      Loader next;
      next.recover();
      const auto again = run(next);
      EXPECT_TRUE(again == Loader::Loaded || again == Loader::Unchanged);
      EXPECT_EQ(gauge.get(DM_DC), TARGET);
      EXPECT_EQ(gauge.get(DM_FCC), TARGET);
      EXPECT_EQ(gauge.fcc, TARGET);
      expectClosed();
    }
  }
}

TEST(X3GaugeCapacity, RefusedExitAndSealAreRetriedBeforeReportingLoaded) {
  for (const std::string refused : {"W00=0091", "W00=0030"}) {
    fresh();
    boot();
    const auto clean = gauge.log;
    size_t index = 0;
    while (clean[index] != refused) ++index;
    fresh().refuse = static_cast<int>(index);
    EXPECT_EQ(boot(), Loader::Loaded) << refused;
    EXPECT_EQ(count(refused + "!"), 1u);
    EXPECT_EQ(count(refused), 1u);  // the retry
    expectClosed();
  }
}

// A gauge that never leaves CONFIG UPDATE is never sealed in it, the close is
// bounded, and the next boot recovers it without keys or data writes.
TEST(X3GaugeCapacity, StuckExitOrSealIsBoundedThenRecoveredOnNextBoot) {
  fresh().ignoreExit = true;
  const uint32_t start = testMillis;
  EXPECT_EQ(boot(), Loader::Failed);
  EXPECT_LT(testMillis - start, 20000u);
  EXPECT_TRUE(gauge.cfg);
  size_t entered = 0;
  while (gauge.log[entered] != "W00=0090") ++entered;
  EXPECT_FALSE(sent("W00=0030", entered));
  EXPECT_LE(count("W00=0091"), 5u);

  gauge.ignoreExit = false;
  gauge.log.clear();
  Loader next;
  EXPECT_EQ(next.recover(), Loader::Loaded);
  expectClosed();
  EXPECT_FALSE(sent("W00=0414") || sent("W00=0090") || sent("W3E=929D") || sent("W3E=929F"));
  EXPECT_EQ(run(next), Loader::Unchanged);
  EXPECT_EQ(gauge.fcc, TARGET);

  fresh().ignoreSeal = true;
  EXPECT_EQ(boot(), Loader::Failed);
  EXPECT_FALSE(gauge.cfg);
  EXPECT_LE(count("W00=0030"), 2u);
  gauge.ignoreSeal = false;
  Loader sealed;
  EXPECT_EQ(sealed.recover(), Loader::Loaded);
  expectClosed();
}

// Deep sleep after any step: close() leaves CONFIG UPDATE before sealing, and
// the next boot loads 650 mAh from whatever was left.
TEST(X3GaugeCapacity, SleepAfterEveryStepClosesAndNextBootCompletes) {
  fresh();
  Loader idle;
  EXPECT_EQ(idle.close(), Loader::Pending);
  EXPECT_TRUE(gauge.log.empty());

  int calls = 0;
  {
    fresh();
    Loader loader;
    while (loader.step(testMillis += 10) == Loader::Pending) ++calls;
  }
  for (int run_ = 0; run_ < 2 * calls; run_ += 7) {
    const int k = run_ / 2 + 1;
    const uint32_t delay = run_ % 2 ? 1900 : 0;
    SCOPED_TRACE(std::to_string(k) + " delay " + std::to_string(delay));
    fresh().cfgDelay = delay;
    Loader loader;
    for (int i = 0; i < k; ++i) loader.step(testMillis += 10);
    const bool wasActive = loader.active();
    const auto outcome = loader.close();
    EXPECT_NE(outcome, Loader::Pending);
    EXPECT_FALSE(loader.active());
    expectClosed();
    EXPECT_TRUE(gauge.get(DM_DC) == 3000 || gauge.get(DM_DC) == TARGET);
    if (!wasActive) continue;

    gauge.log.clear();
    Loader next;
    next.recover();
    const auto again = run(next);
    EXPECT_TRUE(again == Loader::Loaded || (outcome == Loader::Loaded && again == Loader::Unchanged));
    EXPECT_EQ(gauge.get(DM_DC), TARGET);
    EXPECT_EQ(gauge.fcc, TARGET);
    expectClosed();
  }
}

// Sleep right after ENTER_CFG_UPDATE, before CFGUPDATE shows: a clear reading
// then is not trusted, so the gauge is never sealed on its way into CONFIG UPDATE.
TEST(X3GaugeCapacity, SleepRightAfterEnterWaitsForCfgUpdateToShowBeforeSealing) {
  for (const uint32_t delay : {0u, 500u, 1500u, 1900u}) {
    SCOPED_TRACE(delay);
    fresh().cfgDelay = delay;
    Loader loader;
    while (gauge.log.empty() || gauge.log.back() != "W00=0090") loader.step(testMillis += 10);
    EXPECT_EQ(loader.close(), Loader::Failed);  // nothing written yet
    expectClosed();
    EXPECT_FALSE(gauge.entering);
    EXPECT_EQ(gauge.get(DM_DC), 3000);
  }
}

// Power loss mid-load: boot closes what was left before any new attempt.
TEST(X3GaugeCapacity, InterruptedLoadIsClosedAtBootBeforeAnotherAttempt) {
  for (const uint16_t design : {uint16_t{3000}, TARGET}) {
    fresh(design, 2744);
    gauge.cfg = true;
    gauge.sec = 1;
    Loader loader;
    EXPECT_EQ(loader.recover(), Loader::Unchanged);  // closed, not yet loaded
    expectClosed();
    EXPECT_FALSE(sent("W00=0414") || sent("W00=0090") || sent("W3E=929D") || sent("W3E=929F"));
    EXPECT_EQ(run(loader), Loader::Loaded);
    EXPECT_EQ(gauge.get(DM_DC), TARGET);
    EXPECT_EQ(gauge.fcc, TARGET);
    expectClosed();
  }
  // Without recover(), step() itself only closes on that boot.
  fresh(3000, 3000).sec = 1;
  gauge.cfg = true;
  EXPECT_EQ(boot(), Loader::Failed);
  expectClosed();
  EXPECT_FALSE(sent("W00=0414") || sent("W3E=929D"));
  EXPECT_EQ(boot(), Loader::Loaded);
}

// The render lock held past the key window: the gauge drops the key and the
// load ends closed within its bound; the next boot completes.
TEST(X3GaugeCapacity, MissedKeyWindowIsBoundedAndClosed) {
  fresh();
  Loader loader;
  while (gauge.log.empty() || gauge.log.back() != "W00=0414") loader.step(testMillis += 10);
  testMillis += 5000;
  EXPECT_EQ(run(loader), Loader::Failed);
  expectClosed();
  EXPECT_EQ(gauge.get(DM_DC), 3000);
  EXPECT_EQ(boot(), Loader::Loaded);
}

// Through BatteryDiagnostics: headless begin/sleep never write in the shipped
// UNSEALED state; the awake loop loads without diagnostics reads in between;
// sleep in CONFIG UPDATE (Learned FCC written, Design Capacity not yet) closes
// and logs the readback; a true low SOC stays accepted.
TEST(X3GaugeCapacity, DiagnosticsWiringHeadlessAwakeAndSleepMidLoad) {
  using namespace BatteryDiagnostics;
  fresh().sec = 2;  // as shipped
  gauge.registers[0x2C] = 3;
  ASSERT_TRUE(X3BatteryGuard::allowsConfigWrites(X3BatteryGuard::check(true)));  // boot, before rendering
  gauge.log.clear();
  gauge.requireLock = true;
  disk = FakeDisk{};
  begin();
  beforeSleep();  // timer wake path: no poll()
  EXPECT_EQ(gauge.writes(), 0);
  EXPECT_EQ(gauge.sec, 2);
  EXPECT_EQ(X3Battery::percentage(), 3);

  RenderLock::busy = true;
  poll(false);
  EXPECT_EQ(gauge.writes(), 0);
  RenderLock::busy = false;

  size_t firstKey = SIZE_MAX;
  while (gauge.get(DM_FCC) != TARGET) {
    testMillis += 10;
    poll(false);
    if (firstKey == SIZE_MAX && sent("W00=FFFF")) firstKey = gauge.log.size();
  }
  EXPECT_FALSE(sent("R2C", firstKey));
  EXPECT_TRUE(gauge.cfg);
  EXPECT_EQ(gauge.get(DM_DC), 3000);
  beforeSleep();
  expectClosed();
  EXPECT_EQ(gauge.fcc, TARGET);  // reinit applied the written Learned FCC
  const auto& log = disk.files[CURRENT_PATH];
  EXPECT_NE(log.find("events=192 soc_raw=3 soc_err=0 accepted=3"), std::string::npos) << log;
  EXPECT_NE(log.find("fcc_mah=650 fcc_err=0"), std::string::npos);
  EXPECT_NE(log.find("op=38 op_err=0 design_mah=3000 design_err=0"), std::string::npos);
  EXPECT_EQ(X3Battery::percentage(), 3);

  const auto writes = gauge.writes();
  testMillis += PERIOD_MS;
  poll(false);
  EXPECT_EQ(gauge.writes(), writes);
}

// The reference X3 after a cold boot: design 650 already in RAM, Learned FCC
// 650, FullChargeCapacity() still 3000 (650/3000). The old loader wrote nothing,
// exited without reinit and failed on every boot; now the load exits with
// reinit and reads back 650/650 sealed in the same boot.
TEST(X3GaugeCapacity, PartialDesignLoadedFccStaleIsReinitializedSameBoot) {
  fresh(TARGET, TARGET).fcc = 3000;
  const auto before = gauge.dm;
  EXPECT_EQ(boot(), Loader::Loaded);
  EXPECT_EQ(gauge.fcc, TARGET);
  EXPECT_EQ(gauge.reinits, 1);
  EXPECT_EQ(gauge.dm, before);  // no Data Memory word changed
  expectClosed();
  expectOnlyCapacityWrites();
}

// TI defaults 3000/3000 whose first reinit is lost (650/3000 afterwards): a
// bounded retry in the same boot completes; a gauge that never reinitializes
// stops after MAX_ATTEMPTS, closed and sealed, and is left to the next boot.
TEST(X3GaugeCapacity, PartialLoadRetriesInSameBootBounded) {
  fresh().missReinits = 1;
  Loader loader;
  EXPECT_EQ(run(loader), Loader::Loaded);
  EXPECT_EQ(loader.attempts(), 2);
  EXPECT_EQ(gauge.get(DM_DC), TARGET);
  EXPECT_EQ(gauge.fcc, TARGET);
  expectClosed();
  expectOnlyCapacityWrites();

  fresh().missReinits = 100;
  Loader stuck;
  const uint32_t start = testMillis;
  EXPECT_EQ(run(stuck, 10000), Loader::Failed);
  EXPECT_EQ(stuck.attempts(), Loader::MAX_ATTEMPTS);
  EXPECT_LT(testMillis - start, 60000u);
  EXPECT_EQ(count("W00=0090"), Loader::MAX_ATTEMPTS);
  EXPECT_EQ(gauge.get(DM_DC), TARGET);
  expectClosed();
  expectOnlyCapacityWrites();
}

// FullChargeCapacity() taking a while after the reinit is polled for, sealed,
// and needs two agreeing readbacks; no second load.
TEST(X3GaugeCapacity, LaggingFccIsVerifiedByAgreeingSealedReadbacks) {
  fresh().fccLag = 1800;
  Loader loader;
  EXPECT_EQ(run(loader), Loader::Loaded);
  EXPECT_EQ(loader.attempts(), 1);
  EXPECT_EQ(count("W00=0090"), 1u);
  EXPECT_GE(count("R12"), 2u);
  expectClosed();
}

// A learned 522 mAh (the reference X3's healthy state) is never touched,
// sealed or unsealed, and nothing recalibrates it.
TEST(X3GaugeCapacity, ValidLearned522IsKept) {
  for (const uint8_t sec : {uint8_t{3}, uint8_t{2}}) {
    fresh(TARGET, 522).sec = sec;
    EXPECT_EQ(boot(), Loader::Unchanged);
    EXPECT_EQ(gauge.writes(), 0);
    EXPECT_EQ(gauge.fcc, 522);
    EXPECT_EQ(gauge.reinits, 0);
  }
}

// Low battery: no load starts (no I/O at all); one that has sent keys closes
// before any Data Memory write; charged, the same boot loads.
TEST(X3GaugeCapacity, LowBatteryStartsNoLoadAndClosesOneBeforeDataWrites) {
  fresh();
  Loader loader;
  for (int i = 0; i < 1000; ++i) EXPECT_EQ(loader.step(testMillis += 10, false), Loader::Pending);
  EXPECT_TRUE(gauge.log.empty());
  EXPECT_EQ(run(loader), Loader::Loaded);

  fresh();
  Loader cut;
  while (!sent("W00=0090")) cut.step(testMillis += 10);
  auto outcome = Loader::Pending;
  for (int i = 0; i < 3000 && outcome == Loader::Pending; ++i) outcome = cut.step(testMillis += 10, false);
  EXPECT_EQ(outcome, Loader::Failed);
  expectClosed();
  EXPECT_FALSE(sent("W3E=929D") || sent("W3E=929F"));
  EXPECT_EQ(gauge.get(DM_DC), 3000);
  EXPECT_EQ(gauge.reinits, 0);
}

namespace {
// Which FullChargeCapacity() read is the retry's Check: the last R12 before the
// second attempt's first key, in a boot whose first reinit is lost.
int retryCheckFccRead() {
  fresh().missReinits = 1;
  boot();
  int keys = 0, reads = 0;
  for (const auto& entry : gauge.log) {
    if (entry == "W00=0414" && ++keys == 2) return reads;
    reads += entry == "R12";
  }
  return 0;
}

// Steps a fresh load until it has sealed and is reading back (not active, seal sent).
void stepUntilSealedReadback(Loader& loader) {
  for (int i = 0; i < 3000 && !(sent("W00=0030") && !loader.active()); ++i) loader.step(testMillis += 10);
  ASSERT_TRUE(sent("W00=0030") && !loader.active());
}
}  // namespace

// One sane FCC read in the retry gap is not a load: it is re-verified sealed,
// and the outcome follows the gauge's real state, still bounded.
TEST(X3GaugeCapacity, TransientSaneFccDuringRetryGapNeedsTwoAgreeingReadbacks) {
  const int check = retryCheckFccRead();
  ASSERT_GT(check, 0);

  fresh().missReinits = 100;  // FCC never really reinitializes
  gauge.transientRead = check;
  gauge.transientFcc = TARGET;
  Loader stuck;
  EXPECT_EQ(run(stuck, 10000), Loader::Failed);
  EXPECT_EQ(stuck.attempts(), Loader::MAX_ATTEMPTS);
  EXPECT_EQ(gauge.fcc, 3000);
  expectClosed();

  fresh().missReinits = 1;  // the next reinit works: Loaded only on real readbacks
  gauge.transientRead = check;
  gauge.transientFcc = TARGET;
  Loader loader;
  EXPECT_EQ(run(loader, 10000), Loader::Loaded);
  EXPECT_EQ(loader.attempts(), 3);  // load, re-verification, load
  EXPECT_EQ(gauge.fcc, TARGET);
  EXPECT_EQ(gauge.reinits, 1);
  expectClosed();
  expectOnlyCapacityWrites();
}

// Sleep while the sealed readback is under way: close() blocks for the same two
// agreeing readbacks, bounded, and a single odd read claims nothing.
TEST(X3GaugeCapacity, BlockingCloseNeedsTwoAgreeingReadbacks) {
  fresh();
  Loader healthy;
  stepUntilSealedReadback(healthy);
  EXPECT_EQ(healthy.close(), Loader::Loaded);

  fresh().fccLag = 1200;
  Loader lagging;
  stepUntilSealedReadback(lagging);
  uint32_t start = testMillis;
  EXPECT_EQ(lagging.close(), Loader::Loaded);
  EXPECT_LE(testMillis - start, 3000u);

  fresh().missReinits = 1;
  Loader stale;
  stepUntilSealedReadback(stale);
  gauge.transientRead = gauge.fccReads + 1;
  gauge.transientFcc = TARGET;
  start = testMillis;
  EXPECT_EQ(stale.close(), Loader::Failed);
  EXPECT_LE(testMillis - start, 3000u);
  EXPECT_EQ(stale.close(), Loader::Failed);  // finished: no further I/O claims
  expectClosed();
}

// Boot recovery of an interrupted load claims Loaded only on two agreeing
// sealed readbacks; one odd read leaves it closed but not loaded.
TEST(X3GaugeCapacity, RecoverNeedsTwoAgreeingReadbacks) {
  fresh(TARGET, TARGET).fcc = 3000;
  gauge.cfg = true;
  gauge.sec = 1;
  Loader loader;
  EXPECT_EQ(loader.recover(), Loader::Loaded);  // exit with reinit applies Learned FCC 650
  EXPECT_EQ(gauge.fcc, TARGET);
  expectClosed();

  fresh(TARGET, TARGET).fcc = 3000;
  gauge.cfg = true;
  gauge.sec = 1;
  gauge.missReinits = 1;
  gauge.transientRead = 1;
  gauge.transientFcc = TARGET;
  Loader odd;
  EXPECT_EQ(odd.recover(), Loader::Unchanged);
  EXPECT_EQ(gauge.fcc, 3000);
  expectClosed();
  EXPECT_EQ(run(odd, 10000), Loader::Loaded);  // the awake loop then loads it properly
  EXPECT_EQ(gauge.fcc, TARGET);
}

namespace {
// Event bits of the first record in a battery.log text.
int firstEvents(const std::string& log) {
  const auto at = log.find(" events=");  // not lost_events=
  return at == std::string::npos ? -1 : std::stoi(log.substr(at + 8));
}
}  // namespace

// Normal sleep while the sealed readback runs or waits to retry: no outcome yet,
// so the sleep record carries the readback as a Capacity event (Sleep|Capacity),
// without claiming Loaded, blocking to finish it, or starting the retry.
TEST(X3GaugeCapacity, SleepDuringVerificationOrRetryGapReportsItInterrupted) {
  using namespace BatteryDiagnostics;
  for (const uint32_t afterSeal : {1200u, 5000u}) {  // in the readback; in the retry gap
    SCOPED_TRACE(afterSeal);
    fresh().fccLag = 1000000;  // FCC stays 3000: never Loaded in this boot
    X3BatteryGuard::hostReset(true);
    ASSERT_TRUE(X3BatteryGuard::allowsConfigWrites(X3BatteryGuard::check(true)));
    hostReset();
    disk = FakeDisk{};
    begin();
    while (!sent("W00=0030")) {
      testMillis += 10;
      poll(false);
    }
    const uint32_t until = testMillis + afterSeal;
    while (testMillis < until) {
      testMillis += 10;
      poll(false);
    }
    ASSERT_EQ(count("W00=0414"), 1u);  // still the first attempt
    expectClosed();
    const auto writes = gauge.writes();
    const uint32_t start = testMillis;
    beforeSleep();
    EXPECT_EQ(gauge.writes(), writes);  // no retry, exit or seal
    EXPECT_LT(testMillis - start, 100u);  // no blocking readback
    const auto& log = disk.files[CURRENT_PATH];
    const auto sleep = log.rfind(" events=");  // the sleep record is the last one
    ASSERT_NE(sleep, std::string::npos);
    ASSERT_GE(firstEvents(log.substr(sleep)), 0);
    EXPECT_EQ(firstEvents(log.substr(sleep)) & (X3Battery::Sleep | X3Battery::Capacity),
              X3Battery::Sleep | X3Battery::Capacity)
        << log;
    EXPECT_NE(log.find("fcc_mah=3000 fcc_err=0"), std::string::npos);
  }
}

// The guard's boot check closes a stale CONFIG UPDATE before SD is up; that
// outcome reaches diagnostics begin() once, as Boot|Capacity, and not again.
TEST(X3GaugeCapacity, GuardBootRecoveryIsForwardedToDiagnosticsOnce) {
  using namespace BatteryDiagnostics;
  fresh(TARGET, TARGET).fcc = 3000;
  gauge.cfg = true;
  gauge.sec = 1;
  X3BatteryGuard::hostReset(true);
  EXPECT_TRUE(X3BatteryGuard::check(true).trusted);
  expectClosed();
  EXPECT_EQ(gauge.fcc, TARGET);  // its exit with reinit applied Learned FCC 650
  hostReset();
  disk = FakeDisk{};
  begin();
  const auto& log = disk.files[CURRENT_PATH];
  ASSERT_GE(firstEvents(log), 0);
  EXPECT_EQ(firstEvents(log) & (X3Battery::Boot | X3Battery::Capacity), X3Battery::Boot | X3Battery::Capacity) << log;
  EXPECT_NE(log.find("fcc_mah=650 fcc_err=0"), std::string::npos);
  EXPECT_EQ(X3BatteryGuard::takeBootRecovery(), Loader::Pending);  // consumed

  hostReset();  // the next boot: nothing left to forward
  disk = FakeDisk{};
  begin();
  EXPECT_EQ(firstEvents(disk.files[CURRENT_PATH]) & (X3Battery::Boot | X3Battery::Capacity), X3Battery::Boot);
}
