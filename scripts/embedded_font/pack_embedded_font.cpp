// Packs rasterized master glyphs (from build_embedded_font.py) into an embedded font asset
// (lib/EpdFont/EmbeddedFontFormat.h). Host tool; it shares EmbeddedFontCodec.h with the firmware,
// so the coded stream is decoded by exactly the code that wrote it.
//
//   pack_embedded_font <raw input> <asset output>
//
// Raw input ("OIER" v1, little-endian): u16 masterPpem, u16 upem, i16 ascender, i16 descender,
// u16 lineHeight (font units), u32 glyphCount, char name[16], then per glyph in any order:
// u32 codepoint, u16 advanceUnits, u8 w, u8 h, i8 left, i8 top, rowStride(w) * h bytes of bits.
//
// After writing, every glyph is decoded again from the written bytes and compared with its input
// (a packer that cannot round-trip its own output fails instead of shipping it).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "EmbeddedFontPacker.h"

namespace {
using namespace embedded_font;

bool readAll(const char* path, std::vector<uint8_t>& out) {
  FILE* f = std::fopen(path, "rb");
  if (!f) return false;
  uint8_t buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
  std::fclose(f);
  return true;
}
int fail(const char* msg) {
  std::fprintf(stderr, "pack_embedded_font: %s\n", msg);
  return 1;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) return fail("usage: pack_embedded_font <raw input> <asset output>");
  std::vector<uint8_t> raw;
  if (!readAll(argv[1], raw) || raw.size() < 4 + 14 + 16 || std::memcmp(raw.data(), "OIER", 4) != 0) {
    return fail("unreadable raw input");
  }
  size_t p = 4;
  PackMeta meta;
  meta.masterPpem = rd16(&raw[p]);
  meta.upem = rd16(&raw[p + 2]);
  meta.ascender = static_cast<int16_t>(rd16(&raw[p + 4]));
  meta.descender = static_cast<int16_t>(rd16(&raw[p + 6]));
  meta.lineHeight = rd16(&raw[p + 8]);
  const uint32_t count = rd32(&raw[p + 10]);
  p += 14;
  std::memcpy(meta.name, &raw[p], NAME_BYTES - 1);
  p += NAME_BYTES;
  std::vector<RawGlyph> glyphs(count);
  for (auto& g : glyphs) {
    if (p + 10 > raw.size()) return fail("truncated glyph header");
    g.cp = rd32(&raw[p]);
    g.advance = rd16(&raw[p + 4]);
    g.w = raw[p + 6];
    g.h = raw[p + 7];
    g.left = static_cast<int8_t>(raw[p + 8]);
    g.top = static_cast<int8_t>(raw[p + 9]);
    p += 10;
    const size_t n = rowStride(g.w) * g.h;
    if (p + n > raw.size()) return fail("truncated glyph bits");
    g.bits.assign(raw.begin() + p, raw.begin() + p + n);
    p += n;
  }
  if (p != raw.size()) return fail("trailing bytes in raw input");
  std::vector<uint8_t> out;
  PackStats stats;
  const std::string error = packAsset(std::move(glyphs), meta, out, &stats);
  if (!error.empty()) return fail(error.c_str());
  FILE* f = std::fopen(argv[2], "wb");
  if (!f || std::fwrite(out.data(), 1, out.size(), f) != out.size() || std::fclose(f) != 0) {
    return fail("cannot write output");
  }
  std::printf(
      "{\"glyphs\": %zu, \"bmp\": %u, \"smp\": %zu, \"advances\": %zu, \"max_w\": %u, \"max_h\": %u, "
      "\"stream_bytes\": %zu, \"asset_bytes\": %zu, \"content_hash\": \"%08x\"}\n",
      stats.glyphs, stats.bmp, stats.smp, stats.advances, stats.maxW, stats.maxH, stats.streamBytes, out.size(),
      rd32(&out[68]));
  return 0;
}
