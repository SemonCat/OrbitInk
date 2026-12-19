#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "EpdFontData.h"
#include "SdFontPsram.h"

// Cross-page glyph cache of one loaded .cpfont (X4C, PSRAM only; see SdFontPsram.h).
//
// The page arena (SdCardFont's mini data) holds one page's glyphs and keeps the previous page's
// glyphs only while they are on the next page too. Turning back from page B to page A, or reading
// a chapter whose pages keep using the same few hundred CJK characters, therefore read most glyph
// records and bitmaps from SD again. This cache keeps every glyph the font read from SD (record
// and bitmap), keyed by (style, codepoint), so a later page or an on-demand miss copies it from
// PSRAM instead of seeking on the card.
//
// One PSRAM block per font, allocated on the first insert and sized at configure(): the entry
// table, a hash index and a bitmap ring. Entries leave in insertion order (FIFO) when the ring or
// the table is full; a hit does not refresh an entry. The block is freed by release() (font
// unload, a new load(), SdCardFont::releaseTransientRenderCache() before Wi-Fi or a sleep image)
// and allocated again by the next insert. When the block cannot be allocated, the cache stays
// empty until the next release() and every glyph comes from SD exactly as without it.
//
// Not thread-safe: used under the same serialization as SdCardFont's page arena (render task, or
// layout while the renderer does not draw).
class SdGlyphCache {
 public:
  static constexpr uint32_t NO_SLOT = UINT32_MAX;
  static constexpr uint32_t MAX_CODEPOINT = 0x1FFFFF;

  SdGlyphCache() = default;
  ~SdGlyphCache() { release(); }
  SdGlyphCache(const SdGlyphCache&) = delete;
  SdGlyphCache& operator=(const SdGlyphCache&) = delete;

  // Sets the bitmap ring size and the entry count; drops whatever was cached.
  void configure(const uint32_t bitmapBytes, const uint16_t maxEntries) {
    release();
    ringBytes_ = bitmapBytes;
    maxEntries_ = maxEntries;
    bucketCount_ = 1;
    while (bucketCount_ < maxEntries_) bucketCount_ <<= 1;
  }

  bool configured() const { return ringBytes_ > 0 && maxEntries_ > 0; }
  bool resident() const { return block_ != nullptr; }
  uint32_t size() const { return count_; }
  // PSRAM bytes this cache allocates when it becomes resident.
  size_t blockBytes() const {
    return static_cast<size_t>(maxEntries_) * sizeof(Entry) + static_cast<size_t>(bucketCount_) * sizeof(uint16_t) +
           ringBytes_;
  }

  // Frees the PSRAM block (all entries). A later insert allocates it again.
  void release() {
    if (block_ != nullptr) font_psram::freeGlyphCache(block_, allocatedBytes_);
    block_ = nullptr;
    allocatedBytes_ = 0;
    entries_ = nullptr;
    buckets_ = nullptr;
    ring_ = nullptr;
    count_ = 0;
    head_ = 0;
    tail_ = 0;
    liveSpan_ = 0;
    allocFailed_ = false;
  }

  // Slot of (style, codepoint), or NO_SLOT. A slot stays valid until the next insert or release.
  uint32_t find(const uint8_t style, const uint32_t codepoint) const {
    if (block_ == nullptr || count_ == 0 || codepoint > MAX_CODEPOINT) return NO_SLOT;
    const uint32_t key = makeKey(style, codepoint);
    for (uint16_t i = buckets_[bucketOf(key)]; i != NIL; i = entries_[i].chain) {
      if (entries_[i].key == key) return i;
    }
    return NO_SLOT;
  }
  // The record as read from the .cpfont (dataOffset is the file's), and its dataLength bytes.
  const EpdGlyph& glyph(const uint32_t slot) const { return entries_[slot].glyph; }
  const uint8_t* bitmap(const uint32_t slot) const { return ring_ + entries_[slot].bitmapOffset; }

  // Copies a glyph read from SD (record + glyph.dataLength bitmap bytes). Evicts the oldest
  // entries for room. False when it is not cached (no PSRAM, too large, or already present).
  bool insert(const uint8_t style, const uint32_t codepoint, const EpdGlyph& glyph, const uint8_t* bitmapBytes) {
    if (!configured() || codepoint > MAX_CODEPOINT || glyph.dataLength > ringBytes_) return false;
    if (glyph.dataLength > 0 && bitmapBytes == nullptr) return false;
    if (block_ == nullptr && !allocate()) return false;
    if (find(style, codepoint) != NO_SLOT) return false;
    const uint32_t len = glyph.dataLength;
    uint32_t offset = 0;
    uint32_t gap = 0;
    while (count_ == maxEntries_ || !place(len, offset, gap)) {
      if (count_ == 0) return false;  // unreachable: an empty ring holds any len <= ringBytes_
      evictOldest();
    }
    const uint16_t index = static_cast<uint16_t>((head_ + count_) % maxEntries_);
    Entry& e = entries_[index];
    e.key = makeKey(style, codepoint);
    e.glyph = glyph;
    e.bitmapOffset = offset;
    e.span = gap + len;
    if (len > 0) memcpy(ring_ + offset, bitmapBytes, len);
    const uint32_t bucket = bucketOf(e.key);
    e.chain = buckets_[bucket];
    buckets_[bucket] = index;
    tail_ = offset + len;
    liveSpan_ += gap + len;
    ++count_;
    ++inserts_;
    return true;
  }

  // Lifetime counters (diagnostics and tests).
  uint32_t inserts() const { return inserts_; }
  uint32_t evictions() const { return evictions_; }
  uint32_t allocationFailures() const { return allocationFailures_; }

 private:
  static constexpr uint16_t NIL = 0xFFFF;
  struct Entry {
    uint32_t key;
    uint32_t bitmapOffset;
    uint32_t span;  // ring bytes this entry holds: the wrap gap before it plus its bitmap
    EpdGlyph glyph;
    uint16_t chain;
    uint16_t pad;
  };

  static uint32_t makeKey(const uint8_t style, const uint32_t codepoint) {
    return (static_cast<uint32_t>(style & 0x03u) << 21) | codepoint;
  }
  uint32_t bucketOf(const uint32_t key) const { return (key * 2654435761u) & (bucketCount_ - 1); }

  bool allocate() {
    if (allocFailed_) return false;
    const size_t bytes = blockBytes();
    auto* block = static_cast<uint8_t*>(font_psram::allocGlyphCache(bytes));
    if (block == nullptr) {
      allocFailed_ = true;  // retried after the next release()
      ++allocationFailures_;
      return false;
    }
    block_ = block;
    allocatedBytes_ = bytes;
    entries_ = reinterpret_cast<Entry*>(block);
    buckets_ = reinterpret_cast<uint16_t*>(block + static_cast<size_t>(maxEntries_) * sizeof(Entry));
    ring_ = block + static_cast<size_t>(maxEntries_) * sizeof(Entry) +
            static_cast<size_t>(bucketCount_) * sizeof(uint16_t);
    for (uint32_t i = 0; i < bucketCount_; ++i) buckets_[i] = NIL;
    count_ = 0;
    head_ = 0;
    tail_ = 0;
    liveSpan_ = 0;
    return true;
  }

  // The live bitmaps are one circular run of liveSpan_ bytes ending at tail_; the free bytes are
  // the rest of the ring, starting at tail_. A bitmap goes at tail_ when it fits before the end of
  // the ring, else at 0 (the bytes from tail_ to the end are then charged to it as its gap).
  bool place(const uint32_t len, uint32_t& offset, uint32_t& gap) const {
    const uint32_t freeBytes = ringBytes_ - liveSpan_;
    const uint32_t toEnd = ringBytes_ - tail_;
    if (len <= toEnd && len <= freeBytes) {
      offset = tail_;
      gap = 0;
      return true;
    }
    if (toEnd <= freeBytes && len <= freeBytes - toEnd) {
      offset = 0;
      gap = toEnd;
      return true;
    }
    return false;
  }

  void evictOldest() {
    const uint16_t index = static_cast<uint16_t>(head_);
    const Entry& e = entries_[index];
    uint16_t* link = &buckets_[bucketOf(e.key)];
    while (*link != NIL && *link != index) link = &entries_[*link].chain;
    if (*link == index) *link = e.chain;
    liveSpan_ -= e.span;
    head_ = (head_ + 1) % maxEntries_;
    --count_;
    ++evictions_;
    if (count_ == 0) {
      head_ = 0;
      tail_ = 0;
      liveSpan_ = 0;
    }
  }

  uint32_t ringBytes_ = 0;
  uint16_t maxEntries_ = 0;
  uint32_t bucketCount_ = 1;
  uint8_t* block_ = nullptr;
  size_t allocatedBytes_ = 0;
  Entry* entries_ = nullptr;
  uint16_t* buckets_ = nullptr;
  uint8_t* ring_ = nullptr;
  uint32_t count_ = 0;
  uint32_t head_ = 0;      // entry index of the oldest entry
  uint32_t tail_ = 0;      // ring offset for the next bitmap (may equal ringBytes_)
  uint32_t liveSpan_ = 0;  // ring bytes held by live entries, gaps included
  bool allocFailed_ = false;
  uint32_t inserts_ = 0;
  uint32_t evictions_ = 0;
  uint32_t allocationFailures_ = 0;
};
