#include "EmbeddedFontAsset.h"

#include <Logging.h>

#if ORBITINK_EMBEDDED_ZH_TW_FONT
#ifndef ORBITINK_EMBEDDED_ZH_TW_FONT_PATH
#error "ORBITINK_EMBEDDED_ZH_TW_FONT needs ORBITINK_EMBEDDED_ZH_TW_FONT_PATH (see scripts/embedded_font_build.py)"
#endif
// The asset bytes go into read-only data (flash on the devices) as they are; no source array.
__asm__(
    ".section .rodata.orbitink_embedded_font,\"a\"\n"
    ".balign 4\n"
    ".global orbitink_embedded_font_begin\n"
    "orbitink_embedded_font_begin:\n"
    ".incbin \"" ORBITINK_EMBEDDED_ZH_TW_FONT_PATH "\"\n"
    ".global orbitink_embedded_font_end\n"
    "orbitink_embedded_font_end:\n"
    ".previous\n");
extern "C" const uint8_t orbitink_embedded_font_begin[];
extern "C" const uint8_t orbitink_embedded_font_end[];
#endif

namespace embedded_font {

namespace {
const Asset* attached = nullptr;
bool overridden = false;
const Asset* overrideAsset = nullptr;

const Asset* realLinkedAsset() {
#if ORBITINK_EMBEDDED_ZH_TW_FONT
  static Asset asset;
  static bool parsed = false;
  if (!parsed) {
    parsed = true;
    const size_t size = static_cast<size_t>(orbitink_embedded_font_end - orbitink_embedded_font_begin);
    const Asset::Error error = asset.parse(orbitink_embedded_font_begin, size, /*verifyHash=*/false);
    if (error != Asset::Error::None) {
      LOG_ERR("EMBF", "Embedded font asset rejected (error %u, %u B)", static_cast<unsigned>(error),
              static_cast<unsigned>(size));
    } else {
      LOG_INF("EMBF", "Embedded font %s: %u glyphs, master %u px, hash %08lx", asset.name(),
              static_cast<unsigned>(asset.glyphCount()), static_cast<unsigned>(asset.masterPpem()),
              static_cast<unsigned long>(asset.contentHash()));
    }
  }
  return asset.valid() ? &asset : nullptr;
#else
  return nullptr;
#endif
}
}  // namespace

const Asset* linkedAsset() { return overridden ? overrideAsset : realLinkedAsset(); }

bool needsSdFont() {
  const Asset* linked = linkedAsset();
  return linked != nullptr && isUiSubset(*linked);
}

const Asset* attachedAsset() { return attached; }
void attachAsset(const Asset* asset) { attached = asset != nullptr && asset->valid() ? asset : nullptr; }

const Asset* readerAsset() {
  const Asset* linked = linkedAsset();
  if (linked == nullptr) return nullptr;
  if (!isUiSubset(*linked)) return linked;
  return attached;
}

const Asset* uiAsset() {
  const Asset* linked = linkedAsset();
  if (linked == nullptr) return nullptr;
  return isUiSubset(*linked) && attached != nullptr ? attached : linked;
}

namespace test_hooks {
void overrideLinkedAsset(const Asset* asset) {
  overridden = asset != nullptr;
  overrideAsset = asset;
}
}  // namespace test_hooks

}  // namespace embedded_font
