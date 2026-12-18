#pragma once

#include <cstddef>
#include <cstdint>

#include "ProgressTimestamp.h"

namespace ProgressRecord {

constexpr size_t LEGACY_SIZE = 4;
constexpr size_t PAGINATION_SIZE = 6;
constexpr size_t TIMESTAMPED_SIZE = 14;
// Owned record: the 14-byte timestamped record, then a tag byte and the 16-byte BookOrbit owner
// fingerprint (BookOrbitOwnerId) of the account configured when this reading event happened.
// Written in the same atomic save as the position, so it never needs a separate SD write.
// Firmware that predates it reads only the first 14 bytes (its buffer is 14 bytes) and is
// unaffected; RecentBookProgress keys on those 14 bytes too.
constexpr uint8_t OWNER_TAG = 0x42;
// Written in place of OWNER_TAG when a re-save carries an event whose owner bytes were damaged or
// unreadable, so the "fail closed" verdict survives the re-save instead of turning into an
// unattributed (claimable) record.
constexpr uint8_t OWNER_LOST_TAG = 0x55;
constexpr size_t OWNER_BYTES = 16;
constexpr size_t OWNED_SIZE = TIMESTAMPED_SIZE + 1 + OWNER_BYTES;

// known=false, damaged=false: the record carries no owner (older firmware, legacy record).
// known=true with all-zero bytes: the event happened with no BookOrbit account configured.
// damaged=true: an owned record whose owner bytes are corrupt or could not be read; the position
// stays usable, but the event must not be uploaded under any account.
struct Owner {
  bool known = false;
  bool damaged = false;
  uint8_t bytes[OWNER_BYTES] = {};
  bool none() const {
    for (const uint8_t b : bytes) {
      if (b != 0) return false;
    }
    return true;
  }
};

struct Value {
  uint16_t spineIndex = 0;
  uint16_t pageNumber = 0;
  uint16_t pageCount = 0;
  uint64_t timestamp = 0;
  bool legacy = false;
  Owner owner;
};

inline uint16_t readU16(const uint8_t* data) {
  return static_cast<uint16_t>(data[0]) | (static_cast<uint16_t>(data[1]) << 8);
}

inline uint64_t readU64(const uint8_t* data) {
  uint64_t value = 0;
  for (unsigned i = 0; i < 8; ++i) value |= static_cast<uint64_t>(data[i]) << (i * 8);
  return value;
}

inline void writeU16(uint8_t* data, uint16_t value) {
  data[0] = static_cast<uint8_t>(value & 0xff);
  data[1] = static_cast<uint8_t>((value >> 8) & 0xff);
}

inline void writeU64(uint8_t* data, uint64_t value) {
  for (unsigned i = 0; i < 8; ++i) data[i] = static_cast<uint8_t>((value >> (i * 8)) & 0xff);
}

// Legacy 4/6-byte records remain readable. Their event chronology is unknowable, so timestamp
// stays zero. A corrupt timestamp likewise degrades to unknown while preserving the position.
inline bool decode(const uint8_t* data, size_t size, Value& out) {
  if (data && size == OWNED_SIZE) {
    if (!decode(data, TIMESTAMPED_SIZE, out)) return false;
    if (data[TIMESTAMPED_SIZE] == OWNER_TAG) {
      out.owner.known = true;
      for (size_t i = 0; i < OWNER_BYTES; ++i) out.owner.bytes[i] = data[TIMESTAMPED_SIZE + 1 + i];
    } else {
      out.owner.damaged = true;  // OWNER_LOST_TAG or a corrupt tag: fail closed, keep the position
    }
    return true;
  }
  if (!data || (size != LEGACY_SIZE && size != PAGINATION_SIZE && size != TIMESTAMPED_SIZE)) return false;
  out = {};
  out.legacy = size != TIMESTAMPED_SIZE;
  out.spineIndex = readU16(data);
  out.pageNumber = readU16(data + 2);
  if (out.pageNumber == UINT16_MAX) out.pageNumber = 0;
  if (size >= PAGINATION_SIZE) out.pageCount = readU16(data + 4);
  if (size == TIMESTAMPED_SIZE) {
    const uint64_t timestamp = readU64(data + 6);
    out.timestamp = ProgressTimestamp::valid(timestamp) ? timestamp : 0;
  }
  return true;
}

inline size_t encode(const Value& value, uint8_t (&data)[TIMESTAMPED_SIZE], bool preserveLegacy) {
  writeU16(data, value.spineIndex);
  writeU16(data + 2, value.pageNumber);
  writeU16(data + 4, value.pageCount);
  if (preserveLegacy) return PAGINATION_SIZE;
  writeU64(data + 6, ProgressTimestamp::valid(value.timestamp) ? value.timestamp : 0);
  return TIMESTAMPED_SIZE;
}

// Writes the owned record when value.owner.known (never for a preserved legacy record).
inline size_t encode(const Value& value, uint8_t (&data)[OWNED_SIZE], bool preserveLegacy) {
  uint8_t base[TIMESTAMPED_SIZE];
  const size_t size = encode(value, base, preserveLegacy);
  for (size_t i = 0; i < size; ++i) data[i] = base[i];
  if (preserveLegacy || (!value.owner.known && !value.owner.damaged)) return size;
  data[TIMESTAMPED_SIZE] = value.owner.known ? OWNER_TAG : OWNER_LOST_TAG;
  for (size_t i = 0; i < OWNER_BYTES; ++i) {
    data[TIMESTAMPED_SIZE + 1 + i] = value.owner.known ? value.owner.bytes[i] : 0;
  }
  return OWNED_SIZE;
}

inline void encode(const Value& value, uint8_t (&data)[TIMESTAMPED_SIZE]) {
  (void)encode(value, data, false);
}

inline bool sameLogicalPosition(const Value& a, const Value& b) {
  return a.spineIndex == b.spineIndex && a.pageNumber == b.pageNumber;
}

}  // namespace ProgressRecord
