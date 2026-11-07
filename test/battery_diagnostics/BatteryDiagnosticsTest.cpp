#include <gtest/gtest.h>

#include <BoardConfig.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <Wire.h>
#include <X3Battery.h>
#include <esp_timer.h>

#include "BatteryDiagnosticRecord.h"
#include "BatteryDiagnostics.h"

using namespace X3Battery;
using namespace BatteryDiagnostics;

TEST(X3Battery, MalformedAndFailedReadsRetainActualLastGoodIncludingLowAndZero) {
  Wire = FakeWire{};
  State state;
  Wire.registers[0x2C] = 90;
  state.observe(readSoc());
  ASSERT_EQ(state.accepted, 90);
  for (uint16_t raw : {101, 255, 65535}) {
    Wire.registers[0x2C] = raw;
    const auto field = readSoc();
    EXPECT_EQ(field.error, InvalidSoc);
    EXPECT_EQ(field.raw, raw);
    state.observe(field);
    EXPECT_EQ(state.accepted, 90);
  }
  Wire.errors[0x2C] = 5;
  EXPECT_EQ(readSoc().error, 5);
  state.observe(readSoc());
  EXPECT_EQ(state.accepted, 90);
  Wire.errors[0x2C] = 0;
  Wire.lengths[0x2C] = 1;
  EXPECT_EQ(readSoc().error, ShortRead);
  Wire.lengths[0x2C] = 2;
  Wire.registers[0x2C] = 4;
  EXPECT_EQ(state.observe(readSoc()), Jump | SocRecovered);
  EXPECT_EQ(state.accepted, 4);
  Wire.registers[0x2C] = 0;
  state.observe(readSoc());
  EXPECT_EQ(state.accepted, 0);
  publish(state);
  EXPECT_EQ(percentage(), 0);
}

TEST(X3Battery, FirstFailureIsUnknownAndRetainedSnapshotSurvivesInvalidWakeRead) {
  State cold;
  EXPECT_TRUE(cold.observe(checkedSoc({65535, Ok})) & SocError);
  EXPECT_FALSE(cold.known);
  State wake;
  wake.known = true;
  wake.accepted = 90;  // RTC_DATA_ATTR restores this only across deep sleep.
  EXPECT_TRUE(wake.observe(checkedSoc({65535, Ok})) & SocError);
  EXPECT_TRUE(wake.known);
  EXPECT_EQ(wake.accepted, 90);
  EXPECT_TRUE(wake.observe({4, Ok}) & Jump);
  EXPECT_EQ(wake.accepted, 4);
  EXPECT_EQ(wake.observe({4, Ok}), 0);
}

TEST(X3Battery, OnlyVerifiedRegistersAndIndividualValidityWithSignedCurrent) {
  Wire = FakeWire{};
  Sample s;
  Wire.registers[0x2C] = 4;
  Wire.registers[0x0C] = static_cast<uint16_t>(-127);
  Wire.errors[0x10] = 2;
  s.soc = readSoc();
  readDetails(s);
  EXPECT_EQ(Wire.reads, (std::vector<uint8_t>{0x2C, 0x08, 0x0C, 0x12, 0x0A, 0x3A, 0x3C}));
  EXPECT_EQ(s.remaining.error, 2);
  EXPECT_TRUE(s.full.valid());
  EXPECT_EQ(static_cast<int16_t>(s.current.raw), -127);
  BoardConfig::ACTIVE.board = BoardConfig::Board::XteinkX4;
  const auto count = Wire.reads.size();
  EXPECT_FALSE(readSoc().valid());
  readDetails(s);
  EXPECT_EQ(Wire.reads.size(), count);
  BoardConfig::ACTIVE.board = BoardConfig::Board::XteinkX3;
}

TEST(BatteryDiagnostics, QueuePreservesJumpOverPeriodicAndSleepAndTracksLostEvents) {
  Pending pending;
  Record periodic;
  periodic.events = Periodic;
  pending.offer(periodic);
  Record jump;
  jump.events = Jump;
  jump.sample.soc = {4, Ok};
  jump.sample.voltage = {3300, Ok};
  jump.previous = 90;
  jump.accepted = 4;
  pending.offer(jump);
  Record sleep;
  sleep.events = Sleep;
  sleep.sample.soc = {8, Ok};
  pending.offer(sleep);
  EXPECT_EQ(pending.record.events, Jump);
  EXPECT_EQ(pending.record.sample.soc.raw, 4);
  EXPECT_EQ(pending.record.sample.voltage.raw, 3300);
  EXPECT_EQ(pending.record.previous, 90);
  EXPECT_EQ(pending.record.lost, 2);
  EXPECT_EQ(pending.record.lostEvents, Periodic | Sleep);
  pending.record.lost = UINT32_MAX;
  pending.offer(sleep);
  EXPECT_EQ(pending.record.lost, UINT32_MAX);

  Pending failure;
  failure.offer(periodic);
  Record error;
  error.events = SocError;
  error.sample.soc = {65535, InvalidSoc};
  failure.offer(error);
  failure.offer(sleep);
  EXPECT_EQ(failure.record.sample.soc.raw, 65535);
  EXPECT_EQ(failure.record.events, SocError);
}

TEST(BatteryDiagnostics, SerializationBoundsAndWrap) {
  Record r;
  r.events = Jump | SocError;
  r.sample.soc = {65535, InvalidSoc};
  r.sample.current = {static_cast<uint16_t>(-32768), Ok};
  r.uptimeMs = UINT64_MAX;
  r.epochSeconds = UINT64_MAX;
  r.lost = UINT32_MAX;
  char line[LINE_BYTES];
  const auto length = format(r, line, sizeof(line));
  ASSERT_GT(length, 0);
  EXPECT_LT(length, LINE_BYTES);
  EXPECT_EQ(line[0], '\n');  // Separates any torn previous record.
  EXPECT_EQ(line[length - 1], '\n');
  EXPECT_NE(std::string(line).find("soc_raw=65535 soc_err=7 accepted=-1"), std::string::npos);
  EXPECT_NE(std::string(line).find("ma=-32768 ma_err=0"), std::string::npos);
  EXPECT_NE(std::string(line).find("usb_known=0 usb=-1"), std::string::npos);
  EXPECT_EQ(format(r, line, 10), 0);
  EXPECT_FALSE(needsRotation(MAX_FILE_BYTES - 10, 10));
  EXPECT_TRUE(needsRotation(MAX_FILE_BYTES - 10, 11));
  EXPECT_TRUE(needsRotation(SIZE_MAX, 10));
  EXPECT_FALSE(elapsed(100, UINT32_MAX - 100, 202));
  EXPECT_TRUE(elapsed(100, UINT32_MAX - 100, 201));
}

// Exercise the actual writer/scheduler once, in order, without adding firmware
// reset hooks. The fake disk injects mount, full-card, rename and close failures.
TEST(BatteryDiagnostics, AwakeServiceRotationBackpressureAndRecovery) {
  Wire = FakeWire{};
  Wire.requireLock = true;
  Wire.registers[0x2C] = 90;
  Wire.registers[0x08] = 4100;
  disk = FakeDisk{};
  disk.ready = false;
  testMillis = 100;
  begin();  // Boot before SD ready must keep evidence and accepted percent.
  EXPECT_EQ(percentage(), 90);
  EXPECT_TRUE(disk.files.empty());
  disk.ready = true;
  testMillis += RETRY_MS;
  poll(false);
  ASSERT_NE(disk.files[CURRENT_PATH].find("events=1"), std::string::npos);

  // Make a periodic snapshot pending during an SD failure, then observe the
  // target jump. The critical snapshot must reach SD after recovery.
  disk.readOnly = true;
  testMillis += PERIOD_MS;
  poll(false);
  Wire.registers[0x2C] = 4;
  Wire.registers[0x08] = 3300;
  testMillis += POLL_MS;
  poll(false);
  EXPECT_EQ(percentage(), 4);
  beforeSleep();  // Cannot discard the jump while disk is read-only.
  disk.readOnly = false;
  testMillis += RETRY_MS;
  poll(false);
  EXPECT_NE(disk.files[CURRENT_PATH].find("soc_raw=4 soc_err=0 accepted=4 prev=90"), std::string::npos);
  EXPECT_NE(disk.files[CURRENT_PATH].find("mv=3300"), std::string::npos);

  const auto reads = Wire.reads.size();
  RenderLock::busy = true;
  testMillis += PERIOD_MS;
  poll(true);
  EXPECT_EQ(Wire.reads.size(), reads);
  RenderLock::busy = false;
  poll(false);
  EXPECT_GT(Wire.reads.size(), reads);

  // Rotation failure preserves active evidence. Retry recovers the bounded
  // pair without deleting the active file as an error fallback.
  disk.files[CURRENT_PATH] = std::string(MAX_FILE_BYTES, 'x');
  disk.failRename = true;
  testMillis += PERIOD_MS;
  poll(false);
  EXPECT_EQ(disk.files[CURRENT_PATH].size(), MAX_FILE_BYTES);
  disk.failRename = false;
  testMillis += RETRY_MS;
  poll(false);
  EXPECT_EQ(disk.files[PREVIOUS_PATH].size(), MAX_FILE_BYTES);
  EXPECT_LT(disk.files[CURRENT_PATH].size(), MAX_FILE_BYTES);

  // Full card / torn record / failed close: bounded retry, newline recovery.
  disk.writeLimit = 7;
  testMillis += PERIOD_MS;
  poll(false);
  const auto writes = disk.writes;
  poll(false);
  beforeSleep();
  EXPECT_EQ(disk.writes, writes);
  disk.writeLimit = SIZE_MAX;
  disk.failClose = true;
  testMillis += RETRY_MS;
  poll(false);
  disk.failClose = false;
  testMillis += RETRY_MS;
  poll(false);
  EXPECT_NE(disk.files[CURRENT_PATH].find("\nv=1 fw=v1.3.3-test"), std::string::npos);
  EXPECT_LE(disk.files[CURRENT_PATH].size(), MAX_FILE_BYTES);
  EXPECT_LE(disk.files[PREVIOUS_PATH].size(), MAX_FILE_BYTES);

  gpio.x3 = false;
  begin();
  const auto nonX3Reads = Wire.reads.size();
  const auto nonX3Writes = disk.writes;
  testMillis += PERIOD_MS;
  poll(true);
  beforeSleep();
  EXPECT_EQ(Wire.reads.size(), nonX3Reads);
  EXPECT_EQ(disk.writes, nonX3Writes);
}
