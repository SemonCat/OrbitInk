#include <gtest/gtest.h>

#include <BoardConfig.h>
#include <Wire.h>
#include <X3Battery.h>
#include <X3BatteryGuard.h>
#include <esp_timer.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace X3BatteryGuard;
using X3Battery::Field;

namespace {
Field ok(uint16_t raw) {
  Field field;
  field.raw = raw;
  field.error = X3Battery::Ok;
  return field;
}
Field bad() { return Field{}; }

Reading sample(int mv, uint16_t status, uint16_t op = 166, int ma = 0) {
  Reading r;
  r.voltage = mv < 0 ? bad() : ok(static_cast<uint16_t>(mv));
  r.status = ok(status);
  r.operation = ok(op);
  r.current = ok(static_cast<uint16_t>(static_cast<int16_t>(ma)));
  return r;
}

// A fresh gauge model reporting this idle sample; boot = what a new boot sees.
void gaugeReads(int mv, uint16_t status, int ma = 0) {
  gauge = FakeGauge{};
  gauge.set(DM_DC, 650);
  gauge.set(DM_FCC, 522);
  gauge.fcc = 522;
  gauge.registers[0x08] = static_cast<uint16_t>(mv);
  gauge.registers[0x0A] = status;
  gauge.registers[0x0C] = static_cast<uint16_t>(static_cast<int16_t>(ma));
}

// One wake from the reference X3's discharge (numbers only, from its battery
// log; no identifiers). wake 4 = timer, 7 = button, 0 with reset 1 = cold boot.
struct Wake {
  int wake, reset, soc, mv;
  uint16_t status, op;
  int ma;
};

// Timer wakes ran BookOrbit sync each hour; TDA (bit 2) first showed at 6 %
// 3586 mV (0x502C) and the old firmware kept syncing through SYSDWN at 2 %
// 3016 mV (0x502E), that wake ending at 2898 mV with FD (0xC02F). Two cold
// boots followed at SYSDWN, the second first reading TI's 3700 mV placeholder
// with INITCOMP clear (op 4).
const std::vector<Wake> EPISODE = {
    {4, 8, 42, 3782, 0x5028, 182, 0},  {4, 8, 18, 3635, 0x5028, 182, 0},  {4, 8, 7, 3620, 0x5028, 166, 0},
    {4, 8, 7, 3604, 0x5028, 166, 0},   {4, 8, 6, 3586, 0x502C, 166, 0},   {4, 8, 6, 3556, 0x502C, 166, 0},
    {4, 8, 5, 3534, 0x502C, 166, 0},   {4, 8, 5, 3509, 0x502C, 166, 0},   {4, 8, 5, 3480, 0x502C, 166, 0},
    {4, 8, 4, 3433, 0x502C, 166, 0},   {4, 8, 4, 3374, 0x502C, 166, 0},   {4, 8, 3, 3285, 0x502C, 166, 0},
    {7, 8, 3, 3270, 0x402C, 166, 0},   {4, 8, 2, 3016, 0x502E, 166, 0},   {0, 1, 5, 3033, 0x502E, 164, -29},
    {7, 8, 3, 2894, 0x502E, 166, 0},   {0, 1, 0, 3700, 0x0009, 4, 0},
};
}  // namespace

TEST(X3BatteryGuardPolicy, FlagsAndVoltageBackupMapToLevels) {
  EXPECT_EQ(measure(sample(3782, 0x5028, 182)), Level::Normal);
  EXPECT_EQ(measure(sample(3586, 0x502C)), Level::Low);       // TDA
  EXPECT_EQ(measure(sample(3016, 0x502E)), Level::Critical);  // SYSDWN
  EXPECT_EQ(measure(sample(2898, 0xC02F, 174)), Level::Critical);
  EXPECT_EQ(measure(sample(3700, FD)), Level::Critical);
  EXPECT_EQ(measure(sample(3700, SYSDWN)), Level::Critical);
  // Voltage backup when the flags have not caught up.
  EXPECT_EQ(measure(sample(CRITICAL_MV, 0x5028)), Level::Critical);
  EXPECT_EQ(measure(sample(CRITICAL_MV + 1, 0x5028)), Level::Low);
  EXPECT_EQ(measure(sample(LOW_MV, 0x5028)), Level::Low);
  EXPECT_EQ(measure(sample(LOW_MV + 1, 0x5028)), Level::Normal);
  // 3 % under WiFi load (3217 mV, TDA, no SYSDWN) is Low, not a false critical.
  EXPECT_EQ(measure(sample(3217, 0x402D, 174, -88)), Level::Low);
}

TEST(X3BatteryGuardPolicy, RealEpisodeStopsTimerSyncAtFirstTdaAndSleepsAtSysdwn) {
  Level retained = Level::Unknown;
  int syncedAfterTda = 0, loggedAfterTda = 0;
  bool tdaSeen = false;
  for (const auto& w : EPISODE) {
    SCOPED_TRACE(std::to_string(w.soc) + "% " + std::to_string(w.mv) + " mV");
    if (w.reset != 8) retained = Level::Unknown;  // RTC lost on power-on
    const auto a = assess(sample(w.mv, w.status, w.op, w.ma), retained);
    retained = a.level;
    tdaSeen = tdaSeen || (w.status & TDA);
    if (w.wake == 4 && tdaSeen) {
      ++loggedAfterTda;
      syncedAfterTda += allowsUnattended(a);
    }
    if (w.soc >= 7) EXPECT_TRUE(allowsUnattended(a));
    if (w.status & (SYSDWN | FD)) EXPECT_TRUE(sleepsNow(a));
  }
  EXPECT_EQ(loggedAfterTda, 9);  // the old firmware's WiFi wakes from 6 % down
  EXPECT_EQ(syncedAfterTda, 0);
}

// Cold boot op=4 / 3700 mV: a placeholder neither releases a retained Critical
// nor invents one; a healthy device keeps its button boot and is re-checked.
TEST(X3BatteryGuardPolicy, UnreadyPlaceholderNeverReleasesAndNeverBlocks) {
  const auto placeholder = sample(3700, 0x0009, 4);
  EXPECT_EQ(measure(placeholder), Level::Unknown);
  for (const Level retained : {Level::Unknown, Level::Normal, Level::Low, Level::Critical}) {
    const auto a = assess(placeholder, retained);
    EXPECT_EQ(a.level, retained);
    EXPECT_FALSE(a.trusted);
    EXPECT_FALSE(allowsUnattended(a));
    EXPECT_FALSE(allowsConfigWrites(a));
    EXPECT_EQ(sleepsNow(a), retained == Level::Critical);
  }
  // Even alarm bits in a placeholder do not count.
  EXPECT_EQ(measure(sample(2900, SYSDWN | FD, 4)), Level::Unknown);
  // The real reading after INITCOMP: 2973 mV 4 % 0x402E.
  EXPECT_TRUE(sleepsNow(assess(sample(2973, 0x402E), Level::Unknown)));
}

TEST(X3BatteryGuardPolicy, ChargingCurrentIsNeverASafeVoltage) {
  const auto charging = assess(sample(3050, 0x5002, 166, 300), Level::Critical);
  EXPECT_TRUE(charging.charging);
  EXPECT_TRUE(sleepsNow(charging));  // charger works in deep sleep
  EXPECT_TRUE(sleepsNow(assess(sample(3300, 0x8000, 166, 400), Level::Low)));
  // Flags clear but voltage still under CLEAR_MV: charging does not release Low.
  const auto rising = assess(sample(3500, 0x5028, 166, 300), Level::Critical);
  EXPECT_EQ(rising.level, Level::Low);
  EXPECT_FALSE(allowsUnattended(rising));
  EXPECT_FALSE(warns(rising));  // no please-charge prompt while charging
  // Charged: physical recovery, everything resumes.
  const auto charged = assess(sample(3800, 0x5028, 166, 300), Level::Critical);
  EXPECT_EQ(charged.level, Level::Normal);
  EXPECT_TRUE(allowsUnattended(charged));
  EXPECT_FALSE(sleepsNow(charged));
}

TEST(X3BatteryGuardPolicy, PartialReadsRaiseButNeverAllowOrRelease) {
  auto statusOnly = sample(-1, 0x5028);
  auto voltageOnly = sample(3800, 0);
  voltageOnly.status = bad();
  for (const auto& partial : {statusOnly, voltageOnly}) {
    EXPECT_EQ(measure(partial), Level::Unknown);
    for (const Level retained : {Level::Unknown, Level::Normal, Level::Low, Level::Critical}) {
      const auto a = assess(partial, retained);
      EXPECT_EQ(a.level, retained);
      EXPECT_FALSE(allowsUnattended(a));
      EXPECT_FALSE(allowsConfigWrites(a));
    }
  }
  // Raising needs only one alarm source.
  auto lowVolts = sample(3016, 0);
  lowVolts.status = bad();
  EXPECT_EQ(measure(lowVolts), Level::Critical);
  EXPECT_EQ(measure(sample(-1, 0x502C)), Level::Low);
  EXPECT_EQ(measure(sample(-1, 0x502E)), Level::Critical);
  auto noOp = sample(3700, 0x5002);
  noOp.operation = bad();
  EXPECT_EQ(measure(noOp), Level::Critical);
  noOp.status = ok(0x5028);
  EXPECT_EQ(measure(noOp), Level::Unknown);
  // A partial raise never lowers a retained Critical; a complete reading can.
  auto statusTda = sample(-1, 0x502C);
  EXPECT_EQ(assess(statusTda, Level::Critical).level, Level::Critical);
  auto lowVoltsOnly = sample(3300, 0);
  lowVoltsOnly.status = bad();
  EXPECT_EQ(assess(lowVoltsOnly, Level::Critical).level, Level::Critical);
  EXPECT_EQ(assess(lowVoltsOnly, Level::Normal).level, Level::Low);
  EXPECT_EQ(assess(sample(3300, 0x502C), Level::Critical).level, Level::Low);
  // CONFIG UPDATE pauses gauging: it can raise, never clear.
  EXPECT_EQ(measure(sample(3800, 0x5028, 166 | CFGUPDATE)), Level::Unknown);
  EXPECT_EQ(measure(sample(3800, 0x502E, 166 | CFGUPDATE)), Level::Critical);
  // A zero voltage word is not a reading.
  EXPECT_EQ(measure(sample(0, 0x5028)), Level::Unknown);
}

TEST(X3BatteryGuardPolicy, PollsFastOnceLowOrUntrusted) {
  EXPECT_EQ(pollInterval(assess(sample(3782, 0x5028), Level::Normal)), AWAKE_POLL_MS);
  EXPECT_EQ(pollInterval(assess(sample(3586, 0x502C), Level::Normal)), ALERT_POLL_MS);
  EXPECT_EQ(pollInterval(assess(sample(3700, 0x0009, 4), Level::Normal)), ALERT_POLL_MS);
  EXPECT_LT(ALERT_POLL_MS, 12000u);  // the recorded SYSDWN -> FD collapse
}

TEST(X3BatteryGuardPolicy, LeavingLowNeedsClearVoltage) {
  EXPECT_EQ(assess(sample(3500, 0x5028), Level::Low).level, Level::Low);
  EXPECT_EQ(assess(sample(CLEAR_MV - 1, 0x5028), Level::Critical).level, Level::Low);
  EXPECT_EQ(assess(sample(CLEAR_MV, 0x5028), Level::Low).level, Level::Normal);
  EXPECT_EQ(assess(sample(3500, 0x5028), Level::Normal).level, Level::Normal);  // no hysteresis without an episode
  EXPECT_TRUE(warns(assess(sample(3586, 0x502C), Level::Normal)));
  EXPECT_TRUE(warns(assess(sample(3016, 0x502E), Level::Low)));
}

// --- I/O through the gauge model --------------------------------------------

TEST(X3BatteryGuardIo, BootWaitsBoundedForInitcompAndReadsOnlyStandardCommands) {
  hostReset(true);
  gaugeReads(2973, 0x402E);
  gauge.initAt = testMillis + 800;
  uint32_t start = testMillis;
  auto a = check(true);
  EXPECT_GE(testMillis - start, 800u);
  EXPECT_LT(testMillis - start, INIT_WAIT_MS);
  EXPECT_TRUE(sleepsNow(a));
  EXPECT_EQ(gauge.writes(), 0);

  // INITCOMP never shows: bounded, Unknown, nothing blocked or allowed.
  hostReset(true);
  gaugeReads(3700, 0x0009);
  gauge.initAt = UINT32_MAX;
  start = testMillis;
  a = check(true);
  EXPECT_LE(testMillis - start, INIT_WAIT_MS + INIT_POLL_MS);
  EXPECT_EQ(a.level, Level::Unknown);
  EXPECT_FALSE(sleepsNow(a));
  EXPECT_FALSE(allowsUnattended(a));
  // Awake checks never wait.
  start = testMillis;
  check(false);
  EXPECT_EQ(testMillis, start);
}

TEST(X3BatteryGuardIo, DeadBusIsBoundedAndKeepsRetainedProtection) {
  hostReset(true);
  gaugeReads(3016, 0x502E);
  EXPECT_TRUE(sleepsNow(check(true)));
  hostReset(false);  // deep-sleep wake: RTC kept
  gauge.dead = true;
  gauge.log.clear();
  const uint32_t start = testMillis;
  const auto a = check(true);
  EXPECT_EQ(testMillis, start);  // a dead bus is not waited for
  EXPECT_EQ(gauge.log.size(), 4u * READ_ATTEMPTS);
  EXPECT_FALSE(a.trusted);
  EXPECT_TRUE(sleepsNow(a));
}

TEST(X3BatteryGuardIo, TransientReadErrorIsRetried) {
  hostReset(true);
  gaugeReads(3782, 0x5028);
  gauge.refuse = 0;  // the first OperationStatus() read
  const auto a = check(true);
  EXPECT_TRUE(a.trusted);
  EXPECT_TRUE(allowsUnattended(a));
}

// An interrupted capacity load left CONFIG UPDATE set: the boot check closes it
// (exit and seal, no keys or data) instead of staying Unknown forever.
TEST(X3BatteryGuardIo, StaleConfigUpdateAtBootIsClosedNotDeadlocked) {
  hostReset(true);
  gaugeReads(3782, 0x5028);
  gauge.cfg = true;
  gauge.sec = 1;
  const auto a = check(true);
  EXPECT_FALSE(gauge.cfg);
  EXPECT_EQ(gauge.sec, 3);
  EXPECT_TRUE(allowsConfigWrites(a));
  for (const auto& entry : gauge.log) {
    EXPECT_TRUE(entry[0] == 'R' || entry == "W00=0091" || entry == "W00=0092" || entry == "W00=0030") << entry;
  }
}

TEST(X3BatteryGuardIo, TimerGateStopsAtLowAndBoundsBlindRearms) {
  constexpr uint64_t HOUR = 3600ULL * 1000 * 1000;
  hostReset(true);
  gaugeReads(3782, 0x5028);
  check(true);
  EXPECT_EQ(gateTimer(HOUR), HOUR);
  // Unreadable gauge after a healthy wake: the cadence survives, bounded.
  for (uint8_t i = 0; i < MAX_BLIND_TIMER_WAKES; ++i) {
    hostReset(false);
    gauge.dead = true;
    check(true);
    EXPECT_EQ(gateTimer(HOUR), HOUR) << int(i);
  }
  hostReset(false);
  check(true);
  EXPECT_EQ(gateTimer(HOUR), 0u);
  // TDA on a readable gauge: no timer.
  hostReset(false);
  gaugeReads(3586, 0x502C);
  check(true);
  EXPECT_EQ(gateTimer(HOUR), 0u);
  // Power-on with no reading yet: no timer either.
  hostReset(true);
  EXPECT_EQ(gateTimer(HOUR), 0u);
  // X4 is untouched: no gauge I/O, delay passes through.
  BoardConfig::ACTIVE.board = BoardConfig::Board::XteinkX4;
  gauge.log.clear();
  EXPECT_TRUE(allowsUnattended(check(true)));
  EXPECT_EQ(gateTimer(HOUR), HOUR);
  EXPECT_TRUE(gauge.log.empty());
  BoardConfig::ACTIVE.board = BoardConfig::Board::XteinkX3;
}

// A long sync pulls a Normal cell to TDA or SYSDWN: the post-teardown re-read
// (check(false), as LowBatteryGuard::recheck) drops the cadence and, at
// Critical, the sleep paths arm nothing at all.
TEST(X3BatteryGuardIo, NormalToLowOrCriticalDuringSyncDropsTheCadence) {
  constexpr uint64_t HOUR = 3600ULL * 1000 * 1000;
  struct Case {
    int mv;
    uint16_t status;
    Level level;
  };
  for (const auto& c : {Case{3565, 0x402C, Level::Low}, Case{3237, 0x402D, Level::Low},
                        Case{3016, 0x502E, Level::Critical}, Case{2898, 0xC02F, Level::Critical},
                        Case{3090, 0x4028, Level::Critical}}) {
    SCOPED_TRACE(c.mv);
    hostReset(true);
    gaugeReads(3620, 0x5028);  // 7 %: the wake is allowed to sync
    ASSERT_TRUE(allowsUnattended(check(true)));
    gauge.registers[0x08] = static_cast<uint16_t>(c.mv);
    gauge.registers[0x0A] = c.status;
    const auto start = testMillis;
    const auto after = check(false);
    EXPECT_EQ(testMillis, start);  // no wait after a sync
    EXPECT_EQ(after.level, c.level);
    EXPECT_FALSE(allowsUnattended(after));
    EXPECT_EQ(sleepsNow(after), c.level == Level::Critical);
    EXPECT_EQ(gateTimer(HOUR), 0u);
    EXPECT_EQ(gauge.writes(), 0);
  }
  // An unreadable gauge after the sync does not keep a just-failed Normal as trusted.
  hostReset(true);
  gaugeReads(3620, 0x5028);
  check(true);
  gauge.dead = true;
  EXPECT_FALSE(allowsUnattended(check(false)));
}

// --- Device-only wiring the host cannot link (activities, render task) -------
namespace {
std::string source(const std::string& path) {
  std::ifstream file(std::string(REPO_ROOT) + path);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}
std::string braced(const std::string& text, size_t from) {
  const auto open = text.find('{', from);
  int depth = 0;
  for (size_t i = open; open != std::string::npos && i < text.size(); ++i) {
    if (text[i] == '{') ++depth;
    if (text[i] == '}' && --depth == 0) return text.substr(open, i - open + 1);
  }
  return {};
}
}  // namespace

// Every reader ReaderActivity can open (EPUB, XTC, TXT) saves its debounced
// position at TDA. Each flushes state its render() also touches, so each takes
// RenderLock as its own loop() flush does, and nothing below takes it again. The
// caller holds no lock, so stacked readers cannot deadlock.
TEST(X3BatteryGuardWiring, EveryReachableReaderPersistsUnderTheRightLock) {
  const auto router = source("/src/activities/reader/ReaderActivity.cpp");
  for (const std::string reader : {"Epub", "Xtc", "Txt"}) {
    SCOPED_TRACE(reader);
    EXPECT_NE(router.find("std::make_unique<" + reader + "ReaderActivity>("), std::string::npos);
    const auto header = source("/src/activities/reader/" + reader + "ReaderActivity.h");
    const auto at = header.find("bool persistForPowerLoss() override");
    ASSERT_NE(at, std::string::npos);
    const auto body = braced(header, at);
    ASSERT_NE(body.find("return flushPendingProgress();"), std::string::npos);
    EXPECT_LT(body.find("RenderLock lock(true);"), body.find("flushPendingProgress()"));
    const auto impl = source("/src/activities/reader/" + reader + "ReaderActivity.cpp");
    const auto flush = braced(impl, impl.find("bool " + reader + "ReaderActivity::flushPendingProgress()"));
    ASSERT_FALSE(flush.empty());
    EXPECT_EQ(flush.find("RenderLock"), std::string::npos);  // no nested lock
    const auto save = braced(impl, impl.find("bool " + reader + "ReaderActivity::saveProgress("));
    ASSERT_FALSE(save.empty());
    EXPECT_EQ(save.find("RenderLock"), std::string::npos);
    // Its own loop() flush takes the same lock: the render task is the other writer.
    const auto loop = braced(impl, impl.find("void " + reader + "ReaderActivity::loop()"));
    EXPECT_LT(loop.find("RenderLock lock(true, true);"), loop.find("progressDebounce.markFlushed()"));
  }
  // Any activity with a debounced progress flush must override too: exactly these three.
  int flushing = 0;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(std::string(REPO_ROOT) + "/src/activities")) {
    if (entry.path().extension() != ".h") continue;
    std::ifstream file(entry.path());
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (text.find("bool flushPendingProgress();") == std::string::npos) continue;
    ++flushing;
    EXPECT_NE(text.find("bool persistForPowerLoss() override"), std::string::npos) << entry.path();
  }
  EXPECT_EQ(flushing, 3);
  const auto manager = source("/src/activities/ActivityManager.cpp");
  const auto persist = braced(manager, manager.find("bool ActivityManager::persistForPowerLoss()"));
  EXPECT_NE(persist.find("stackActivities"), std::string::npos);
  EXPECT_NE(persist.find("currentActivity->persistForPowerLoss()"), std::string::npos);
  EXPECT_EQ(persist.find("RenderLock"), std::string::npos);
}

// The TDA warning never writes at Critical or during a firmware write, and only
// a successful persist is reported as saved. The flash guard names the real activities.
TEST(X3BatteryGuardWiring, WarningSkipsCriticalAndFlashingAndReportsPersistHonestly) {
  const auto main = source("/src/main.cpp");
  const auto warn = braced(main, main.find("static void warnLowBattery()"));
  const auto persist = warn.find("activityManager.persistForPowerLoss()");
  ASSERT_NE(persist, std::string::npos);
  EXPECT_LT(warn.find("LowBatteryGuard::critical()"), persist);
  EXPECT_LT(warn.find("activityManager.isFirmwareFlashing()"), persist);
  const auto ok = braced(warn, warn.find("if (activityManager.persistForPowerLoss())"));
  EXPECT_NE(ok.find("progress saved"), std::string::npos);
  EXPECT_EQ(warn.rfind("progress saved"), warn.find("progress saved"));
  EXPECT_NE(warn.find("progress NOT saved"), std::string::npos);

  const auto manager = source("/src/activities/ActivityManager.cpp");
  const auto flashing = braced(manager, manager.find("bool ActivityManager::isFirmwareFlashing() const"));
  for (const auto& [file, name] :
       {std::pair{"/src/activities/settings/OtaUpdateActivity.h", "OtaUpdate"},
        std::pair{"/src/activities/settings/SdFirmwareUpdateActivity.h", "SdFirmwareUpdate"}}) {
    EXPECT_NE(source(file).find(std::string(": Activity(\"") + name + "\""), std::string::npos) << file;
    EXPECT_NE(flashing.find(std::string("\"") + name + "\""), std::string::npos) << name;
  }
  EXPECT_NE(flashing.find("preventAutoSleep()"), std::string::npos);
}

// --- Replay of a real battery.log through the production policy -------------
// X3_BATTERY_REPLAY=/path/to/battery.log ./X3BatteryGuardTest --gtest_filter='*Replay*'
// The log stays outside Git; skipped when the variable is unset.
namespace {
std::map<std::string, std::string> fields(const std::string& line) {
  std::map<std::string, std::string> out;
  std::istringstream in(line);
  std::string token;
  while (in >> token) {
    const auto eq = token.find('=');
    if (eq != std::string::npos) out[token.substr(0, eq)] = token.substr(eq + 1);
  }
  return out;
}

Field field(const std::map<std::string, std::string>& f, const char* value, const char* error) {
  if (!f.count(value) || !f.count(error) || std::stoi(f.at(error)) != 0 || std::stoi(f.at(value)) < 0) return bad();
  return ok(static_cast<uint16_t>(static_cast<int16_t>(std::stoi(f.at(value)))));
}

const char* name(Level level) {
  static const char* names[] = {"unknown", "normal", "low", "critical"};
  return names[static_cast<int>(level)];
}
}  // namespace

TEST(X3BatteryGuardReplay, RealLogHoldsGuardInvariants) {
  const char* path = std::getenv("X3_BATTERY_REPLAY");
  if (!path) GTEST_SKIP() << "set X3_BATTERY_REPLAY to a battery.log";
  std::ifstream in(path);
  ASSERT_TRUE(in) << path;
  std::string line, boot;
  Level retained = Level::Unknown;
  int samples = 0, timerWakes = 0, timerSyncs = 0, timerWakesAfterLow = 0, criticalBoots = 0;
  bool lowSeen = false;
  while (std::getline(in, line)) {
    const auto f = fields(line);
    if (!f.count("v") || !f.count("boot")) continue;
    ++samples;
    const bool newBoot = f.at("boot") != boot;
    boot = f.at("boot");
    if (newBoot && f.count("reset") && f.at("reset") != "8") retained = Level::Unknown;
    Reading r;
    r.status = field(f, "status", "status_err");
    r.voltage = field(f, "mv", "mv_err");
    r.operation = field(f, "op", "op_err");
    r.current = field(f, "ma", "ma_err");
    const auto a = assess(r, retained);
    SCOPED_TRACE(line);
    // Invariants on every sample.
    if (!placeholder(r) && r.status.valid() && (r.status.raw & (FD | SYSDWN))) EXPECT_EQ(a.level, Level::Critical);
    if (!placeholder(r) && r.status.valid() && (r.status.raw & TDA)) EXPECT_GE(a.level, Level::Low);
    if (placeholder(r)) EXPECT_EQ(a.level, retained);
    if (allowsUnattended(a)) {
      EXPECT_TRUE(complete(r));
      EXPECT_FALSE(r.status.raw & (TDA | SYSDWN | FD));
      EXPECT_GT(r.voltage.raw, LOW_MV);
    }
    if (a.level == Level::Critical) EXPECT_TRUE(sleepsNow(a));
    if (newBoot) {
      const bool timer = f.count("wake") && f.at("wake") == "4";
      timerWakes += timer;
      timerSyncs += timer && allowsUnattended(a);
      timerWakesAfterLow += timer && lowSeen;
      criticalBoots += sleepsNow(a);
      std::printf("boot %s wake=%s mv=%s status=0x%04x op=%s -> %s%s%s\n", boot.c_str(),
                  f.count("wake") ? f.at("wake").c_str() : "?", f.count("mv") ? f.at("mv").c_str() : "?",
                  r.status.raw, f.count("op") ? f.at("op").c_str() : "?", name(a.level),
                  a.trusted ? "" : " untrusted", sleepsNow(a) ? " SLEEP" : allowsUnattended(a) ? " sync" : "");
    }
    lowSeen = lowSeen || a.level >= Level::Low;
    retained = a.level;
  }
  std::printf("%d samples: %d timer wakes, %d allowed to sync, %d logged after the first low (guard arms none), "
              "%d boots sent back to sleep\n",
              samples, timerWakes, timerSyncs, timerWakesAfterLow, criticalBoots);
  EXPECT_GT(samples, 0);
}
