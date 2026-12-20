#include "EmbeddedEpdFont.h"

#include <Logging.h>

#include <new>

size_t EmbeddedEpdFont::testArenaLimitBytes = 0;

namespace {
EmbeddedEpdFont* liveFonts = nullptr;
constexpr uint32_t NO_CODEPOINT = 0xFFFFFFFFu;
constexpr uint16_t NO_SLOT = 0xFFFF;
constexpr uint8_t NO_SLOT8 = 0xFF;  // slot ids are 0..MAX_SLOTS - 1
static_assert(EmbeddedEpdFont::MAX_SLOTS <= NO_SLOT8, "slot ids fit the 8-bit index");
}  // namespace

EmbeddedEpdFont::EmbeddedEpdFont() {
  nextLive_ = liveFonts;
  liveFonts = this;
}

EmbeddedEpdFont::~EmbeddedEpdFont() {
  for (EmbeddedEpdFont** p = &liveFonts; *p != nullptr; p = &(*p)->nextLive_) {
    if (*p == this) {
      *p = nextLive_;
      break;
    }
  }
}

int EmbeddedEpdFont::fontId(const embedded_font::Asset& asset, const char* familyName, const uint8_t pointSize) {
  uint32_t hash = asset.contentHash() ^ 0x4F494546u;  // "OIEF"
  for (const char* c = familyName; *c != '\0'; ++c) {
    hash ^= static_cast<uint8_t>(*c);
    hash *= 16777619u;
  }
  hash ^= pointSize;
  hash *= 16777619u;
  const int id = static_cast<int>(hash & 0x7FFFFFFF);
  return id != 0 ? id : 1;
}

bool EmbeddedEpdFont::owns(const EpdFontData* data) {
  return data != nullptr && data->glyphMissHandler == &EmbeddedEpdFont::missThunk;
}

bool EmbeddedEpdFont::load(const embedded_font::Asset& asset, const uint8_t pointSize, const size_t cacheBytes,
                           const bool twoBit) {
  asset_ = nullptr;
  releaseCache();
  if (!asset.valid() || pointSize == 0) return false;
  scale_ = embedded_font::makeScale(pointSize, asset.masterPpem());
  pointSize_ = pointSize;
  bitsPerPixel_ = twoBit ? 2 : 1;

  // A slot holds an em-square glyph (plus a little bearing) at this size; anything larger takes
  // the oversize buffer, sized for the largest master glyph.
  const int64_t emDim = embedded_font::ceilDiv((static_cast<int64_t>(asset.masterPpem()) + 4) * scale_.tq, scale_.mq) + 1;
  slotBytes_ = static_cast<size_t>((emDim * emDim * bitsPerPixel_ + 7) / 8);
  const int64_t maxW = embedded_font::ceilDiv(static_cast<int64_t>(asset.maxMasterWidth()) * scale_.tq, scale_.mq) + 2;
  const int64_t maxH = embedded_font::ceilDiv(static_cast<int64_t>(asset.maxMasterHeight()) * scale_.tq, scale_.mq) + 2;
  const int64_t capW = maxW > 255 ? 255 : maxW, capH = maxH > 255 ? 255 : maxH;
  oversizeBytes_ = static_cast<size_t>((capW * capH * bitsPerPixel_ + 7) / 8);
  tableEntries_ = embedded_font::tableEntriesFor(static_cast<uint8_t>(capW > capH ? capW : capH));
  if (oversizeBytes_ < slotBytes_) oversizeBytes_ = slotBytes_;
  size_t slots = slotBytes_ ? cacheBytes / slotBytes_ : 0;
  if (slots < MIN_SLOTS) slots = MIN_SLOTS;
  if (slots > MAX_SLOTS) slots = MAX_SLOTS;
  arenaSlots_ = static_cast<uint16_t>(slots);
  // A glyph outside the subset costs a card read per metric miss: keep more metrics than bitmaps
  // for the reader size, a whole multiple of the cells (see EXTERNAL_READER_METRIC_SLOTS).
  if (asset.external() && cacheBytes >= READER_CACHE_BYTES && slots < EXTERNAL_READER_METRIC_SLOTS) {
    const size_t factor = (EXTERNAL_READER_METRIC_SLOTS + slots - 1) / slots;
    slots *= factor;
    while (slots > MAX_SLOTS) slots -= arenaSlots_;
  }
  slots_ = static_cast<uint16_t>(slots);

  glyphs_.reset(new (std::nothrow) EpdGlyph[slots_]);
  cps_.reset(new (std::nothrow) uint32_t[slots_]);
  recs_.reset(new (std::nothrow) SlotRec[slots_]);
  chain_.reset(new (std::nothrow) uint8_t[slots_]);
  if (!glyphs_ || !cps_ || !recs_ || !chain_) {
    LOG_ERR("EMBF", "No memory for %u glyph slots", static_cast<unsigned>(slots_));
    return false;
  }
  for (uint16_t i = 0; i < slots_; ++i) {
    cps_[i] = NO_CODEPOINT;
    recs_[i] = SlotRec{};
    chain_[i] = NO_SLOT8;
    glyphs_[i] = EpdGlyph{};
  }
  for (uint8_t& b : buckets_) b = NO_SLOT8;
  next_ = 0;

  const auto lm = embedded_font::lineMetrics(scale_, asset.upem(), asset.ascenderUnits(), asset.descenderUnits(),
                                             asset.lineHeightUnits());
  data_ = EpdFontData{};
  data_.advanceY = lm.advanceY;
  data_.ascender = lm.ascender;
  data_.descender = lm.descender;
  data_.is2Bit = twoBit;
  data_.glyphMissHandler = &EmbeddedEpdFont::missThunk;
  data_.glyphMissCtx = this;
  data_.coverageHandler = &EmbeddedEpdFont::coverageThunk;
  data_.vectorBitmapHandler = &EmbeddedEpdFont::bitmapThunk;
  asset_ = &asset;
  return true;
}

void EmbeddedEpdFont::releaseCache() {
  arena_.reset();
  oversize_.reset();
  scratch_.reset();
  code_.reset();
  tables_.reset();
  cellOwner_.reset();
  cells_ = 0;
  oversizeOwner_ = nullptr;
  allocBlocked_ = false;
}

void EmbeddedEpdFont::releaseAllCaches() {
  for (EmbeddedEpdFont* f = liveFonts; f != nullptr; f = f->nextLive_) f->releaseCache();
}

bool EmbeddedEpdFont::ensureArena() {
  const bool needCode = asset_->external();
  if (arena_ && scratch_ && tables_ && (code_ || !needCode)) return true;
  if (allocBlocked_) return false;
  if (!tables_) tables_.reset(new (std::nothrow) int32_t[2 * tableEntries_]);
  if (needCode && !code_) code_.reset(new (std::nothrow) uint8_t[asset_->maxCodeBytes()]);
  if (!scratch_) {
    const size_t scratchBytes =
        embedded_font::rowStride(asset_->maxMasterWidth()) * static_cast<size_t>(asset_->maxMasterHeight());
    scratch_.reset(new (std::nothrow) uint8_t[scratchBytes]);
  }
  if (tables_ && scratch_ && (code_ || !needCode) && !arena_) {
    // Full cache first, then halves: a fragmented heap still gets a working (smaller) cache.
    for (uint16_t cells = arenaSlots_; cells >= 1; cells = static_cast<uint16_t>(cells / 2)) {
      std::unique_ptr<uint16_t[]> owners(new (std::nothrow) uint16_t[cells]);
      const size_t bytes = static_cast<size_t>(cells) * slotBytes_;
      const bool allowed = testArenaLimitBytes == 0 || bytes <= testArenaLimitBytes;
      std::unique_ptr<uint8_t[]> arena(owners && allowed ? new (std::nothrow) uint8_t[bytes] : nullptr);
      if (owners && arena) {
        for (uint16_t i = 0; i < cells; ++i) owners[i] = NO_SLOT;
        cellOwner_ = std::move(owners);
        arena_ = std::move(arena);
        cells_ = cells;
        if (cells < arenaSlots_) {
          LOG_INF("EMBF", "%upt glyph cache reduced to %u of %u cells (heap pressure)", static_cast<unsigned>(pointSize_),
                  static_cast<unsigned>(cells), static_cast<unsigned>(arenaSlots_));
        }
        break;
      }
    }
  }
  if (arena_ && scratch_ && tables_ && (code_ || !needCode)) return true;
  ++stats_.allocFailures;
  allocBlocked_ = true;
  if (!loggedAllocFailure_) {
    loggedAllocFailure_ = true;
    LOG_ERR("EMBF", "No memory even for one %upt glyph cell (%u B); drawing resumes after the next cache release",
            static_cast<unsigned>(pointSize_), static_cast<unsigned>(slotBytes_));
  }
  return false;
}

void EmbeddedEpdFont::unlinkSlot(const uint16_t slot) {
  if (cps_[slot] == NO_CODEPOINT) return;
  uint8_t* link = &buckets_[cps_[slot] & 0xFF];
  while (*link != NO_SLOT8 && *link != slot) link = &chain_[*link];
  if (*link == slot) *link = chain_[slot];
  chain_[slot] = NO_SLOT8;
  cps_[slot] = NO_CODEPOINT;
}

embedded_font::GlyphRecord EmbeddedEpdFont::recordOf(const uint16_t slot) const {
  const SlotRec& r = recs_[slot];
  embedded_font::GlyphRecord rec;
  rec.width = r.width;
  rec.height = r.height;
  rec.left = r.left;
  rec.top = r.top;
  rec.advanceUnits = r.advanceUnits;
  rec.streamBegin = r.begin & 0xFFFFFFu;
  rec.streamEnd = rec.streamBegin + r.length;
  return rec;
}

const EpdGlyph* EmbeddedEpdFont::fault(const uint32_t cp) {
  if (asset_ == nullptr) return nullptr;
  for (uint8_t s = buckets_[cp & 0xFF]; s != NO_SLOT8; s = chain_[s]) {
    if (cps_[s] == cp) return &glyphs_[s];
  }
  embedded_font::GlyphRecord rec;
  const embedded_font::Asset* owner = asset_->find(cp, rec);
  if (owner == nullptr) return nullptr;
  const auto box = embedded_font::targetBox(rec, scale_, asset_->upem());

  if (rec.streamEnd - rec.streamBegin > 0xFFFFu) return nullptr;  // never: maxCodeBytes() is far below
  ++stats_.metricMisses;
  const uint16_t slot = next_;
  next_ = static_cast<uint16_t>((next_ + 1) % slots_);
  unlinkSlot(slot);
  if (oversizeOwner_ == &glyphs_[slot]) oversizeOwner_ = nullptr;
  if (cells_ != 0 && cellOwner_[slot % cells_] == slot) cellOwner_[slot % cells_] = NO_SLOT;
  EpdGlyph g{};
  g.advanceX = box.advance12_4;
  if (box.fits && box.width != 0) {
    g.width = box.width;
    g.height = box.height;
    g.left = box.left;
    g.top = box.top;
    const size_t bytes = box.bytes(bitsPerPixel_);
    g.dataLength = static_cast<uint16_t>(bytes > 0xFFFF ? 0xFFFF : bytes);
    g.dataOffset = static_cast<uint32_t>(slot) * static_cast<uint32_t>(slotBytes_);
  }
  glyphs_[slot] = g;
  SlotRec& r = recs_[slot];
  r.begin = rec.streamBegin | (owner != asset_ ? SlotRec::FROM_ACCEL : 0);
  r.length = static_cast<uint16_t>(rec.streamEnd - rec.streamBegin);
  r.advanceUnits = rec.advanceUnits;
  r.width = rec.width;
  r.height = rec.height;
  r.left = rec.left;
  r.top = rec.top;
  cps_[slot] = cp;
  chain_[slot] = buckets_[cp & 0xFF];
  buckets_[cp & 0xFF] = static_cast<uint8_t>(slot);
  return &glyphs_[slot];
}

const uint8_t* EmbeddedEpdFont::bitmap(const EpdGlyph* glyph) {
  if (asset_ == nullptr || glyph == nullptr || glyph->dataLength == 0) return nullptr;
  const ptrdiff_t slotIndex = glyph - glyphs_.get();
  if (slotIndex < 0 || slotIndex >= slots_) return nullptr;
  const auto slot = static_cast<uint16_t>(slotIndex);
  const bool oversize = glyph->dataLength > slotBytes_;
  if (!ensureArena()) return nullptr;
  uint8_t* dst = nullptr;
  if (oversize) {
    if (oversizeOwner_ == glyph && oversize_) return oversize_.get();
    if (!oversize_) oversize_.reset(new (std::nothrow) uint8_t[oversizeBytes_]);
    if (!oversize_ || glyph->dataLength > oversizeBytes_) return nullptr;
    dst = oversize_.get();
    ++stats_.oversize;
  } else {
    const uint16_t cell = static_cast<uint16_t>(slot % cells_);
    dst = arena_.get() + static_cast<size_t>(cell) * slotBytes_;
    if (cellOwner_[cell] == slot) return dst;
    cellOwner_[cell] = NO_SLOT;  // being overwritten: owned by nobody until the decode succeeds
  }
  if (cps_[slot] == NO_CODEPOINT) return nullptr;
  const embedded_font::GlyphRecord rec = recordOf(slot);
  const embedded_font::Asset* owner =
      (recs_[slot].begin & SlotRec::FROM_ACCEL) != 0 ? asset_->accelerator() : asset_;
  if (owner == nullptr) return nullptr;
  const uint8_t* code = owner->code(rec, code_.get(), code_ ? asset_->maxCodeBytes() : 0);
  if (code == nullptr ||
      !embedded_font::decodeGlyph(code, rec.streamEnd - rec.streamBegin, rec.width, rec.height, owner->probs(),
                                  scratch_.get())) {
    return nullptr;
  }
  const auto box = embedded_font::targetBox(rec, scale_, asset_->upem());
  embedded_font::ScaleTables tables;
  tables.cols = tables_.get();
  tables.rows = tables_.get() + tableEntries_;
  tables.capacity = tableEntries_;
  if (!embedded_font::scaleGlyph(scratch_.get(), rec, scale_, box, tables, dst, bitsPerPixel_)) return nullptr;
  ++stats_.decodes;
  if (oversize) oversizeOwner_ = glyph;
  else cellOwner_[slot % cells_] = slot;
  return dst;
}

const EpdGlyph* EmbeddedEpdFont::missThunk(void* ctx, const uint32_t codepoint) {
  return static_cast<EmbeddedEpdFont*>(ctx)->fault(codepoint);
}
const uint8_t* EmbeddedEpdFont::bitmapThunk(void* ctx, const EpdGlyph* glyph) {
  return static_cast<EmbeddedEpdFont*>(ctx)->bitmap(glyph);
}
bool EmbeddedEpdFont::coverageThunk(void* ctx, const uint32_t codepoint) {
  const auto* self = static_cast<EmbeddedEpdFont*>(ctx);
  return self->asset_ != nullptr && self->asset_->covers(codepoint);
}
