#include "X3Battery.h"

#include <BoardConfig.h>

#include <atomic>

#if FREEINK_MCU_C3
#include <Arduino.h>
#include <Wire.h>
#endif

namespace X3Battery {
namespace {
std::atomic<uint16_t> cachedPercentage{0};

#if FREEINK_MCU_C3
bool busReady() {
  if (BoardConfig::ACTIVE.board != BoardConfig::Board::XteinkX3) return false;
  const auto& gauge = BoardConfig::ACTIVE.batteryGauge;
  // Initialization runs on main before rendering starts. Subsequent begin()
  // calls on this already initialized bus are avoided.
  static const bool ready = Wire.begin(gauge.i2cSda, gauge.i2cScl, gauge.i2cHz);
  return ready;
}
#endif

Field readWord([[maybe_unused]] uint8_t reg) {
  Field result;
#if FREEINK_MCU_C3
  if (!busReady()) return result;
  const auto& gauge = BoardConfig::ACTIVE.batteryGauge;
  Wire.beginTransmission(gauge.gaugeAddr);
  Wire.write(reg);  // Register pointer only, never a gauge command/data write.
  result.error = Wire.endTransmission(false);
  if (result.error != Ok) return result;
  if (Wire.requestFrom(gauge.gaugeAddr, static_cast<uint8_t>(2), static_cast<uint8_t>(true)) != 2) {
    while (Wire.available()) Wire.read();
    result.error = ShortRead;
    return result;
  }
  const int lo = Wire.read();
  const int hi = Wire.read();
  if (lo < 0 || hi < 0) {
    result.error = ShortRead;
    return result;
  }
  result.raw = static_cast<uint16_t>(lo | (hi << 8));
#endif
  return result;
}

bool readValue(uint8_t reg, uint16_t& out) {
  const Field field = readWord(reg);
  out = field.raw;
  return field.valid();
}

// Gauge commands and data, for CapacityLoader only. One I2C write per word:
// the X3's BQ27220 ignores a Control() subcommand split in two.
bool writeWord([[maybe_unused]] uint8_t reg, [[maybe_unused]] uint16_t value) {
#if FREEINK_MCU_C3
  if (!busReady()) return false;
  delayMicroseconds(66);  // BQ27220 bus-free time between transactions
  Wire.beginTransmission(BoardConfig::ACTIVE.batteryGauge.gaugeAddr);
  Wire.write(reg);
  Wire.write(static_cast<uint8_t>(value & 0xFF));
  Wire.write(static_cast<uint8_t>(value >> 8));
  return Wire.endTransmission(true) == Ok;
#else
  return false;
#endif
}

void pause([[maybe_unused]] uint32_t ms) {
#if FREEINK_MCU_C3
  delay(ms);
#endif
}

// --- BQ27220 Design Capacity -------------------------------------------------
// Adapted from Free-Ink/freeink-sdk #132 (c664d9d, BatteryMonitor::
// loadDesignCapacity, Copyright (c) 2026 FreeInk, MIT) as used by CrossPoint
// #3730, keeping its X3 timing. TRM SLUUBD4A 6.1: unseal, full access, CONFIG
// UPDATE, checksummed RAM Data Memory writes, exit with reinit, seal. The X3's
// gauge ignores keys sent back to back, so they go 1.5 s apart.
constexpr uint16_t DESIGN_MAH = 650;  // Xteink X3 product page
constexpr uint16_t TI_DEFAULT_MAH = 3000;
constexpr uint8_t CONTROL = 0x00;
constexpr uint8_t FULL_CHARGE_CAPACITY = 0x12;
constexpr uint8_t OPERATION_STATUS = 0x3A;  // CFGUPDATE bit 10, SEC[1:0] bits 2:1
constexpr uint8_t DESIGN_CAPACITY = 0x3C;
constexpr uint8_t MAC_CONTROL = 0x3E;
constexpr uint8_t MAC_DATA = 0x40;
constexpr uint8_t MAC_DATA_SUM = 0x60;  // MACDataLen() in the high byte
constexpr uint16_t CFGUPDATE = 0x0400;
constexpr uint16_t DM_LEARNED_FCC = 0x929D;
constexpr uint16_t DM_DESIGN_CAPACITY = 0x929F;
constexpr uint16_t EXIT_CFG_REINIT = 0x0091;
constexpr uint16_t EXIT_CFG = 0x0092;
constexpr uint16_t SEAL = 0x0030;
// Unseal, full access, ENTER_CFG_UPDATE.
constexpr uint16_t UNLOCK[] = {0x0414, 0x3672, 0xFFFF, 0xFFFF, 0x0090};
// Close polls, 500 ms apart: exit and seal resent every 1 s, for 5 s and 2 s.
// CFGUPDATE may take up to 2 s to show after ENTER_CFG_UPDATE (TRM 2.2.21), so
// until it has been seen set, a clear reading counts only from the 4th poll.
constexpr uint8_t EXIT_POLLS = 10;
constexpr uint8_t SEAL_POLLS = 4;
constexpr uint8_t CFGUPDATE_VISIBLE_POLLS = 4;
// Sealed readback polls, 500 ms apart: FullChargeCapacity() can lag the reinit.
constexpr uint8_t VERIFY_POLLS = 6;

uint8_t security(uint16_t status) { return (status >> 1) & 3; }  // 3 sealed, 2 unsealed, 1 full access

// What an interrupted load leaves behind: CONFIG UPDATE, or FULL ACCESS after a
// failed seal. UNSEALED alone is the X3's shipped state, and a custom capacity
// is someone else's.
bool leftOpen(uint16_t design, uint16_t status) {
  return ((status & CFGUPDATE) || security(status) == 1) && (design == DESIGN_MAH || design == TI_DEFAULT_MAH);
}

// A learning cycle moves Learned Full Charge Capacity at most 256 mAh down (TRM
// 1.1.3), so one learned against TI's 3000 mAh default stays far above a small cell.
bool tooHigh(uint16_t learned) { return learned > DESIGN_MAH + DESIGN_MAH / 4; }

// Replaces TI's default Design Capacity, or a Learned FCC that is too high, in one
// big-endian word, adjusting the block checksum by the bytes that change.
bool writeParam(uint16_t address, bool& wrote) {
  uint16_t old = 0;
  uint16_t sum = 0;
  if (!writeWord(MAC_CONTROL, address)) return false;
  pause(10);
  if (!readValue(MAC_DATA, old) || !readValue(MAC_DATA_SUM, sum)) return false;
  const uint16_t value = __builtin_bswap16(old);
  if (address == DM_LEARNED_FCC ? !tooHigh(value) : value != TI_DEFAULT_MAH) return true;
  wrote = true;
  sum = (sum & 0xFF00) |
        static_cast<uint8_t>(sum + (old & 0xFF) + (old >> 8) - (DESIGN_MAH & 0xFF) - (DESIGN_MAH >> 8));
  // Reading MACDataSum() moves the X3's gauge to the next block: select this one again.
  if (!writeWord(MAC_CONTROL, address)) return false;
  pause(10);
  return writeWord(MAC_DATA, __builtin_bswap16(DESIGN_MAH)) && writeWord(MAC_DATA_SUM, sum);
}

// One readback for a Loaded claim: sealed and out of CONFIG UPDATE, then Design
// Capacity and FullChargeCapacity. Sane is 650 with FCC 1..812, Stale is 650
// with FCC still too high (the partial load), Other is anything else.
enum class Readback : uint8_t { Unreliable, Sane, Stale, Other };
Readback readback(uint16_t& full) {
  uint16_t status = 0;
  uint16_t design = 0;
  full = 0;
  if (!readValue(OPERATION_STATUS, status) || (status & CFGUPDATE) || security(status) != 3 ||
      !readValue(DESIGN_CAPACITY, design) || !readValue(FULL_CHARGE_CAPACITY, full)) {
    return Readback::Unreliable;
  }
  if (design != DESIGN_MAH || full == 0) return Readback::Other;
  return tooHigh(full) ? Readback::Stale : Readback::Sane;
}

// Blocking twin of CapacityLoader::verifyStep() for close() and recover(): Loaded
// takes the same two agreeing Sane readbacks, 500 ms apart, within VERIFY_POLLS + 1
// reads (about 3 s); Other ends it at once. Never starts another load.
CapacityLoader::Outcome confirm() {
  uint16_t agreed = 0;
  for (uint8_t poll = 0; poll <= VERIFY_POLLS; ++poll) {
    if (poll) pause(500);
    uint16_t full = 0;
    const Readback result = readback(full);
    if (result == Readback::Sane && agreed == full) return CapacityLoader::Loaded;
    if (result == Readback::Other) return CapacityLoader::Failed;
    agreed = result == Readback::Sane ? full : 0;
  }
  return CapacityLoader::Failed;
}
}  // namespace

Field readSoc() { return checkedSoc(readWord(0x2C)); }

Field readRegister(uint8_t reg) { return readWord(reg); }

void readDetails(Sample& sample) {
  // TI SLUUBD4, sections 2.6-2.10, 2.27-2.28 (standard read commands).
  sample.voltage = readWord(0x08);    // unsigned mV
  sample.current = readWord(0x0C);    // signed mA, positive into battery
  sample.remaining = readWord(0x10);  // unsigned mAh
  sample.full = readWord(0x12);       // unsigned mAh
  sample.status = readWord(0x0A);     // BatteryStatus, raw bits
  sample.operation = readWord(0x3A);  // OperationStatus, raw bits
  sample.design = readWord(0x3C);     // unsigned mAh
}

void publish(const State& state) {
  if (state.known) cachedPercentage.store(state.accepted, std::memory_order_relaxed);
}

uint16_t percentage() { return cachedPercentage.load(std::memory_order_relaxed); }

void CapacityLoader::next(uint8_t stage, uint32_t now, uint32_t gap) {
  at_ = stage;
  due_ = now + gap;
}

CapacityLoader::Outcome CapacityLoader::finish(Outcome outcome) {
  at_ = Done;
  outcome_ = outcome;
  return outcome;
}

// One status poll of the close: EXIT_CFG_UPDATE (with reinit once a block was
// written) until CFGUPDATE reads clear, then SEAL until SEC reads sealed. Never
// seals in CONFIG UPDATE; gives up after the bound and the next boot recovers.
CapacityLoader::Outcome CapacityLoader::settle() {
  uint16_t status = 0;
  const bool read = readValue(OPERATION_STATUS, status);
  if (read && (status & CFGUPDATE)) unconfirmed_ = false;
  if (at_ == Exit && read && !(status & CFGUPDATE) && (!unconfirmed_ || tries_ >= CFGUPDATE_VISIBLE_POLLS)) {
    at_ = Seal;
    tries_ = 0;
  }
  if (at_ == Seal && read && security(status) == 3) {
    at_ = Verify;
    tries_ = 0;
    agreed_ = 0;
    return Pending;
  }
  if (tries_ >= (at_ == Exit ? EXIT_POLLS : SEAL_POLLS)) return finish(Failed);
  if (tries_++ % 2 == 0) {
    writeWord(CONTROL, at_ == Seal ? SEAL : wrote_ ? EXIT_CFG_REINIT : EXIT_CFG);
  }
  return Pending;
}

CapacityLoader::Outcome CapacityLoader::closeStep(uint32_t now) {
  at_ = Exit;
  tries_ = 0;
  const Outcome outcome = settle();
  if (outcome == Pending) next(at_, now, 500);
  return outcome;
}

// Blocking close (sleep, boot recovery): once sealed, confirm() as verifyStep().
CapacityLoader::Outcome CapacityLoader::drain() {
  Outcome outcome = Pending;
  while (at_ < Verify && (outcome = settle()) == Pending) pause(500);
  if (at_ == Verify) outcome = finish(confirm());
  return outcome;
}

// One readback() per call, 500 ms apart. Loaded takes two agreeing Sane reads.
// Stale after the polls is the partial load seen after a cold boot (650/3000):
// retried in this boot, bounded by MAX_ATTEMPTS.
CapacityLoader::Outcome CapacityLoader::verifyStep(uint32_t now) {
  uint16_t full = 0;
  const Readback result = readback(full);
  const bool good = result == Readback::Sane;
  if (good && agreed_ == full) return finish(Loaded);
  if (result == Readback::Other) return finish(Failed);  // design not 650: nothing to wait for
  agreed_ = good ? full : 0;
  ++tries_;
  if (tries_ < VERIFY_POLLS || (good && tries_ == VERIFY_POLLS)) {  // a last good read gets its confirmation
    next(Verify, now, 500);
    return Pending;
  }
  if (result == Readback::Stale && attempts_ < MAX_ATTEMPTS) {
    wrote_ = false;
    staleFcc_ = false;
    unconfirmed_ = false;
    tries_ = 0;
    agreed_ = 0;
    next(Check, now, RETRY_GAP_MS);
    return Pending;
  }
  return finish(Failed);
}

CapacityLoader::Outcome CapacityLoader::step(uint32_t now, bool writesAllowed) {
  if (at_ == Done) return outcome_;
  if (!writesAllowed && at_ < Exit) {
    if (at_ == Check) return Pending;  // low battery: no load starts, no I/O
    return closeStep(now);             // nothing written yet in this stage: close
  }
  if (static_cast<int32_t>(now - due_) < 0) return Pending;
  uint16_t status = 0;
  if (at_ == Check) {
    uint16_t design = 0;
    uint16_t full = 0;
    if (!readValue(DESIGN_CAPACITY, design) || !readValue(OPERATION_STATUS, status)) return finish(Failed);
    if (leftOpen(design, status)) {
      wrote_ = true;  // an earlier load was cut short: close it, the next boot retries
      return closeStep(now);
    }
    if (design == DESIGN_MAH) {
      if (!readValue(FULL_CHARGE_CAPACITY, full) || full == 0) return finish(Failed);
      // Learned on the cell (522 included), sealed or not.
      if (!tooHigh(full) && !attempts_) return finish(Unchanged);
      // FCC settled during a retry gap: one read claims nothing. Re-verify sealed
      // (counted as an attempt, so a flapping FCC stays bounded).
      if (!tooHigh(full)) {
        ++attempts_;
        at_ = Verify;
        tries_ = 0;
        agreed_ = 0;
        return verifyStep(now);
      }
      // Learned FCC may already hold 650 with FullChargeCapacity() not yet
      // reinitialized from it: such a load exits with reinit even if no word changes.
      staleFcc_ = true;
    } else if (design != TI_DEFAULT_MAH) {
      return finish(Unchanged);  // a custom capacity is kept
    }
    ++attempts_;
    // The suffix of the key sequence this security state still needs (FULL
    // ACCESS was closed by leftOpen()).
    at_ = security(status) == 3 ? Keys : Keys + 2;
  }
  if (at_ < LearnedFcc) {
    since_ = now;
    if (at_ == Keys + 4) unconfirmed_ = true;
    if (!writeWord(CONTROL, UNLOCK[at_ - Keys])) return closeStep(now);
    next(at_ + 1, now, at_ == Keys + 4 ? 500 : 1500);
    return Pending;
  }
  if (at_ == LearnedFcc) {
    const bool reached = readValue(OPERATION_STATUS, status) && (status & CFGUPDATE);
    if (reached) unconfirmed_ = false;
    if (reached && staleFcc_) wrote_ = true;
    if (!reached && now - since_ < 5000) {
      next(at_, now, 500);
      return Pending;
    }
    // Learned FCC first, Design Capacity half a second later: the X3's gauge can miss
    // a block select sent right after a block write. If anything fails, Design
    // Capacity still reads 3000 or FullChargeCapacity() too high, and the next boot retries.
    if (reached && writeParam(DM_LEARNED_FCC, wrote_)) {
      next(Design, now, 500);
      return Pending;
    }
  } else if (at_ == Design) {
    writeParam(DM_DESIGN_CAPACITY, wrote_);
  } else if (at_ == Verify) {
    return verifyStep(now);
  } else {
    const Outcome outcome = settle();
    if (outcome == Pending) next(at_, now, 500);
    return outcome;
  }
  return closeStep(now);
}

CapacityLoader::Outcome CapacityLoader::close() {
  if (at_ == Verify) return finish(confirm());  // already sealed: readbacks only
  if (!active()) return at_ == Done ? outcome_ : Pending;
  if (at_ < Exit) {
    at_ = Exit;
    tries_ = 0;
  }
  return drain();
}

CapacityLoader::Outcome CapacityLoader::recover() {
  uint16_t design = 0;
  uint16_t status = 0;
  if (at_ != Check || !readValue(DESIGN_CAPACITY, design) || !readValue(OPERATION_STATUS, status) ||
      !leftOpen(design, status)) {
    return Pending;
  }
  wrote_ = true;  // reinit applies whatever the interrupted load wrote
  at_ = Exit;
  tries_ = 0;
  const Outcome outcome = drain();
  const bool closed = readValue(OPERATION_STATUS, status) && !(status & CFGUPDATE) && security(status) == 3;
  *this = CapacityLoader{};  // the awake main loop checks again
  return outcome == Loaded ? Loaded : closed ? Unchanged : Failed;
}
}  // namespace X3Battery
