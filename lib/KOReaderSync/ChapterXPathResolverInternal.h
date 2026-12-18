#pragma once

// Internal implementation detail of ChapterXPathResolver.cpp, split into a header solely so
// host tests can drive these classes directly with raw XHTML byte strings (via their Print
// write() interface) without needing a real Epub/ZIP/HalStorage stack. Not part of
// ChapterXPathResolver's public API -- callers outside ChapterXPathResolver.cpp and its test
// should not use this header; use the ChapterXPathResolver functions instead.
//
// See ChapterXPathResolver.cpp's top-of-file comment for the full rationale (replacing an
// Expat-based implementation that could OOM immediately after a TLS handshake on the X3).
//
// Visible-text counting follows lib/Epub/Epub/VisibleText.h, the same rule the page builder uses,
// so an offset produced here names the same code point as a page's LUT offset.

#include <Print.h>
#include <Utf8.h>

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

#include "Epub/VisibleText.h"
#include "Epub/htmlEntities.h"
#include "XPointerHead.h"

namespace koxpath_detail {

// ---- Bounded-memory constants --------------------------------------------------------------
// MAX_XPATH_DEPTH matches the existing INBOUND cap in ProgressMapper.cpp (parseXPathSteps),
// which already establishes 16 ancestor levels as this codebase's accepted "real XHTML never
// nests deeper than this" assumption for KOReader XPath handling.
constexpr int MAX_XPATH_DEPTH = 16;
// Longest real XHTML tag name this needs to hold exactly (e.g. "blockquote", "figcaption" are
// both 10 chars); truncation beyond this only affects the (nonexistent, in practice) tag names
// longer than this, and truncated names still compare/sort consistently with themselves.
constexpr int MAX_TAG_NAME_LEN = 15;
// Distinct child tag names tracked per ancestor level for sibling-index purposes (e.g. telling
// the 3rd <div> apart from interleaved <p>/<div> siblings). Real EPUB markup under one parent
// rarely uses more than a handful of distinct element names; this is a generous cap with a
// documented, deterministic (non-crashing) fallback below for the pathological case.
constexpr int MAX_SIBLING_NAMES_PER_LEVEL = 8;

inline std::string stripPrefix(const char* name) { return std::string(visibletext::localName(name)); }

inline size_t countUtf8Codepoints(const char* data, const size_t len) {
  if (!data || len == 0) return 0;
  size_t count = 0;
  const auto* ptr = reinterpret_cast<const unsigned char*>(data);
  const unsigned char* end = ptr + len;
  while (ptr < end) {
    utf8NextCodepoint(&ptr);
    count++;
  }
  return count;
}

// Per-ancestor-level sibling-index tracker: PER LEVEL, remembers how many of each distinct
// child tag name have opened so far, so (for example) the 3rd <div> among interleaved <div>/<p>
// siblings is correctly reported as div[3], matching XPath's per-name sibling indexing.
//
// Deterministic overflow fallback: once a level has seen MAX_SIBLING_NAMES_PER_LEVEL distinct
// child tag names, any FURTHER distinct name is treated as its own first occurrence (index 1)
// rather than crashing, growing unbounded, or aliasing onto a wrong existing slot. This can only
// under/over-count the sibling index for a tag name beyond the 8th distinct one seen at a single
// nesting level -- not observed in real EPUB markup, but bounded and safe if it ever occurs.
struct LevelSiblingState {
  struct Slot {
    char name[MAX_TAG_NAME_LEN + 1];
    int count;
  };
  Slot slots[MAX_SIBLING_NAMES_PER_LEVEL];
  int slotCount = 0;

  void reset() { slotCount = 0; }

  int nextIndex(const char* name) {
    for (int i = 0; i < slotCount; i++) {
      if (std::strcmp(slots[i].name, name) == 0) {
        return ++slots[i].count;
      }
    }
    if (slotCount < MAX_SIBLING_NAMES_PER_LEVEL) {
      std::strncpy(slots[slotCount].name, name, MAX_TAG_NAME_LEN);
      slots[slotCount].name[MAX_TAG_NAME_LEN] = '\0';
      slots[slotCount].count = 1;
      slotCount++;
      return 1;
    }
    return 1;  // deterministic overflow fallback -- see comment above
  }
};

struct AncestrySegment {
  char name[MAX_TAG_NAME_LEN + 1];
  int index;
};

// textNodeIndex 0 = element-only pointer. A zero char offset is omitted (legacy paragraph form)
// unless includeZeroOffset is set; visible-offset anchors always carry it, as CrossPoint does.
inline std::string buildParagraphXPath(const int spineIndex, const AncestrySegment* path, const int pathCount,
                                       const int textNodeIndex, const size_t charOffset,
                                       const bool includeZeroOffset = false) {
  std::string xpath = "/body/DocFragment[" + std::to_string(spineIndex + 1) + "]/body";
  for (int i = 0; i < pathCount; i++) {
    xpath += "/" + std::string(path[i].name) + "[" + std::to_string(path[i].index) + "]";
  }
  if (textNodeIndex > 0 && (charOffset > 0 || includeZeroOffset)) {
    xpath += "/text()[" + std::to_string(textNodeIndex) + "]." + std::to_string(charOffset);
  }
  return xpath;
}

// ---- XPointer parsing (KOReader / BookOrbit progress strings) ------------------------------
struct ParsedXPointer {
  int docFragment = 0;  // 1-based; 0 = absent
  AncestrySegment steps[MAX_XPATH_DEPTH];
  int stepCount = 0;
  int textNode = 0;  // 1-based; 0 = element-only pointer
  uint32_t charOffset = 0;
};

// Accepts /body/DocFragment[N]/body[/name[i]...][/text()[k]][.c]. Missing sibling or fragment
// indices mean [1]; a bare "/text()" means text()[1]. Returns false for anything else, including paths deeper
// than MAX_XPATH_DEPTH (callers fall back to the older paragraph/percentage mapping).
inline bool parseXPointer(const std::string& raw, ParsedXPointer& out) {
  out = ParsedXPointer{};
  // CREngine 20260812 indexed head ("/body[1]/DocFragment[N]/body[1]/...") -> plain head; a
  // malformed head is rejected (XPointerHead.h).
  const std::string xpath = xpointerhead::interpret(raw);
  static constexpr char kPrefix[] = "/body/DocFragment";
  const size_t prefixLen = sizeof(kPrefix) - 1;
  if (xpath.compare(0, prefixLen, kPrefix) != 0) return false;
  size_t pos = prefixLen;
  const auto readNumber = [&](uint32_t& value) {
    const size_t start = pos;
    uint64_t v = 0;
    while (pos < xpath.size() && xpath[pos] >= '0' && xpath[pos] <= '9') {
      v = v * 10 + static_cast<uint64_t>(xpath[pos] - '0');
      if (v > 0x7FFFFFFFu) return false;
      pos++;
    }
    value = static_cast<uint32_t>(v);
    return pos > start;
  };
  uint32_t fragment = 1;  // BookOrbit's parser also defaults a bare DocFragment to [1]
  if (pos < xpath.size() && xpath[pos] == '[') {
    pos++;
    if (!readNumber(fragment) || fragment == 0 || pos >= xpath.size() || xpath[pos] != ']') return false;
    pos++;
  }
  out.docFragment = static_cast<int>(fragment);
  static constexpr char kBody[] = "/body";
  if (xpath.compare(pos, sizeof(kBody) - 1, kBody) != 0) return false;
  pos += sizeof(kBody) - 1;
  if (pos < xpath.size() && xpath[pos] == '[') {  // tolerate body[1]
    pos++;
    uint32_t ignored = 0;
    if (!readNumber(ignored) || pos >= xpath.size() || xpath[pos] != ']') return false;
    pos++;
  }
  while (pos < xpath.size() && xpath[pos] == '/') {
    pos++;
    static constexpr char kText[] = "text()";
    if (xpath.compare(pos, sizeof(kText) - 1, kText) == 0) {
      pos += sizeof(kText) - 1;
      uint32_t node = 1;
      if (pos < xpath.size() && xpath[pos] == '[') {
        pos++;
        if (!readNumber(node) || node == 0 || pos >= xpath.size() || xpath[pos] != ']') return false;
        pos++;
      }
      out.textNode = static_cast<int>(node);
      break;
    }
    const size_t nameStart = pos;
    while (pos < xpath.size() && xpath[pos] != '[' && xpath[pos] != '/' && xpath[pos] != '.') pos++;
    const size_t nameLen = pos - nameStart;
    if (nameLen == 0 || nameLen > static_cast<size_t>(MAX_TAG_NAME_LEN) || out.stepCount >= MAX_XPATH_DEPTH) {
      return false;
    }
    AncestrySegment& step = out.steps[out.stepCount++];
    std::memcpy(step.name, xpath.data() + nameStart, nameLen);
    step.name[nameLen] = '\0';
    step.index = 1;
    if (pos < xpath.size() && xpath[pos] == '[') {
      pos++;
      uint32_t index = 0;
      if (!readNumber(index) || index == 0 || pos >= xpath.size() || xpath[pos] != ']') return false;
      pos++;
      step.index = static_cast<int>(index);
    }
  }
  if (pos < xpath.size() && xpath[pos] == '.') {
    pos++;
    uint32_t offset = 0;
    if (!readNumber(offset)) return false;
    // crengine can emit an element-level offset; like BookOrbit, read it as the first text node.
    if (out.textNode == 0) out.textNode = 1;
    out.charOffset = offset;
  }
  return pos == xpath.size();
}

// ---- Shared bounded tag/entity tokenizer ---------------------------------------------------
// Recognizes start/end/self-closing tags, skips comments/processing-instructions/doctype,
// reports CDATA content as text, decodes entities and UTF-8 to code points, and applies the
// visibletext::Tracker rule (body gating, non-visible elements). Subclasses react to
// already-<body>-gated open/close events and to counted code points; none of the low-level
// byte-scanning state is duplicated per-subclass.
class BoundedHtmlScanner : public Print {
 public:
  // Kept for call-site parity with the Expat classes this replaces. There is no external parser
  // object that can fail to construct. finish() flushes a truncated UTF-8 sequence and lets
  // resolvers settle a pointer that ended with the stream.
  bool ok() const { return true; }
  bool finish() {
    if (!stopped_) {
      flushPendingCodepoint();
      onStreamEnd();
    }
    return true;
  }

  size_t write(uint8_t c) override {
    if (stopped_) return 0;
    processByte(c);
    return 1;
  }

  size_t write(const uint8_t* buffer, size_t size) override {
    size_t consumed = 0;
    while (consumed < size && !stopped_) processByte(buffer[consumed++]);
    return consumed;
  }

  // Visible code points counted so far (the shared visible-text offset of the next code point).
  uint32_t visibleOffset() const { return visibleOffset_; }

 protected:
  virtual void onOpenTag(const char* name) {}
  virtual void onCloseTag(const char* name) {}
  virtual void onBodyOpen() {}
  virtual void onBodyClose() {}
  // `offset` is this code point's zero-based visible offset.
  virtual void onVisibleCodepoint(uint32_t /*cp*/, uint32_t /*offset*/) {}
  // Comment/PI/CDATA boundary inside <body>: ends the current text node, like an element edge.
  virtual void onMarkupBoundary() {}
  virtual void onStreamEnd() {}

  void requestStop() { stopped_ = true; }
  bool insideBody() const { return tracker_.insideBody(); }

 private:
  enum SkipKind { SKIP_COMMENT, SKIP_CDATA, SKIP_BANG_OR_PI };

  void handleOpenTagName(const char* rawName) {
    flushPendingCodepoint();
    const bool wasInside = tracker_.insideBody();
    tracker_.onStart(rawName);
    if (!wasInside) {
      if (tracker_.insideBody()) onBodyOpen();
      return;
    }
    const std::string name = stripPrefix(rawName);
    onOpenTag(name.c_str());
  }

  void handleCloseTagName(const char* rawName) {
    flushPendingCodepoint();
    const bool wasInside = tracker_.insideBody();
    tracker_.onEnd(rawName);
    if (!wasInside) return;
    if (!tracker_.insideBody()) {
      onBodyClose();
      return;
    }
    const std::string name = stripPrefix(rawName);
    onCloseTag(name.c_str());
  }

  // Every counted code point funnels through here, so offset and CR/LF folding are defined once.
  void emitCodepoint(uint32_t cp) {
    if (cp == '\n' && lastWasCr_) {
      lastWasCr_ = false;
      return;  // "\r\n" is one line end
    }
    lastWasCr_ = cp == '\r';
    if (cp == '\r') cp = '\n';
    if (!tracker_.counting()) return;
    const uint32_t offset = visibleOffset_++;
    onVisibleCodepoint(cp, offset);
  }

  void emitUtf8String(const char* s) {
    const auto* ptr = reinterpret_cast<const unsigned char*>(s);
    while (*ptr) emitCodepoint(utf8NextCodepoint(&ptr));
  }

  void flushPendingCodepoint() {
    if (utf8Remaining_ > 0) {
      utf8Remaining_ = 0;
      emitCodepoint(0xFFFD);  // truncated sequence still occupies one code point, like a lead byte
    }
  }

  void decodeTextByte(uint8_t c) {
    if (c < 0x80) {
      flushPendingCodepoint();
      emitCodepoint(c);
      return;
    }
    if ((c & 0xC0) == 0x80) {
      if (utf8Remaining_ == 0) return;  // stray continuation byte: not a code point
      utf8Cp_ = (utf8Cp_ << 6) | (c & 0x3F);
      if (--utf8Remaining_ == 0) emitCodepoint(utf8Cp_);
      return;
    }
    flushPendingCodepoint();
    if ((c & 0xE0) == 0xC0) {
      utf8Cp_ = c & 0x1F;
      utf8Remaining_ = 1;
    } else if ((c & 0xF0) == 0xE0) {
      utf8Cp_ = c & 0x0F;
      utf8Remaining_ = 2;
    } else {
      utf8Cp_ = c & 0x07;
      utf8Remaining_ = 3;
    }
  }

  void finishEntity() {
    entityBuffer_[entityLen_] = '\0';
    // Numeric entity: &#123; or &#x1F600; -- one code point.
    if (entityLen_ >= 4 && entityBuffer_[1] == '#') {
      const bool isHex = entityBuffer_[2] == 'x' || entityBuffer_[2] == 'X';
      const size_t digitsStart = isHex ? 3 : 2;
      bool allDigits = digitsStart < entityLen_ - 1;
      for (size_t i = digitsStart; i < entityLen_ - 1 && allDigits; i++) {
        const char ch = entityBuffer_[i];
        allDigits = isHex ? std::isxdigit(static_cast<unsigned char>(ch)) != 0 : (ch >= '0' && ch <= '9');
      }
      if (allDigits) {
        const uint32_t cp = static_cast<uint32_t>(std::strtoul(entityBuffer_ + digitsStart, nullptr, isHex ? 16 : 10));
        globalInEntity_ = false;
        entityLen_ = 0;
        emitCodepoint(cp);
        return;
      }
    }
    const char* resolved = lookupHtmlEntity(entityBuffer_, entityLen_);
    globalInEntity_ = false;
    const size_t len = entityLen_;
    entityLen_ = 0;
    if (resolved) {
      emitUtf8String(resolved);
    } else {
      // Unknown entity: its literal text is what the page builder receives and lays out.
      for (size_t i = 0; i < len; i++) decodeTextByte(static_cast<uint8_t>(entityBuffer_[i]));
    }
  }

  void flushEntityAsLiteral() {
    const size_t len = entityLen_;
    globalInEntity_ = false;
    entityLen_ = 0;
    for (size_t i = 0; i < len; i++) decodeTextByte(static_cast<uint8_t>(entityBuffer_[i]));
  }

  void beginSkip(SkipKind kind) {
    flushPendingCodepoint();
    inSkip_ = true;
    skipKind_ = kind;
    skipTail_ = 0;
    cdataBrackets_ = 0;
    if (tracker_.insideBody() && kind != SKIP_BANG_OR_PI) onMarkupBoundary();
    if (tracker_.insideBody() && kind == SKIP_BANG_OR_PI && isPi_) onMarkupBoundary();
  }

  void endSkip() {
    flushPendingCodepoint();
    inSkip_ = false;
    if (tracker_.insideBody() && (skipKind_ != SKIP_BANG_OR_PI || isPi_)) onMarkupBoundary();
    isPi_ = false;
  }

  // Comment uses a small rolling suffix match so embedded '>' characters (e.g. "<!-- a > b -->")
  // don't end the skip early. CDATA content is character data (Expat reports it as text), so it
  // is decoded and counted, holding back "]" runs until we know they are not the "]]>" closer.
  // Generic "<!...>"/"<?...?>" constructs (DOCTYPE, XML declaration) end at the next '>'.
  void processSkipByte(uint8_t c) {
    switch (skipKind_) {
      case SKIP_COMMENT:
        skipTail_ = ((skipTail_ << 8) | c) & 0xFFFFFF;
        if (skipTail_ == 0x2D2D3E) endSkip();  // "-->"
        break;
      case SKIP_CDATA:
        if (c == ']') {
          if (cdataBrackets_ < 2) {
            cdataBrackets_++;
          } else {
            decodeTextByte(']');  // the oldest held bracket was content
          }
        } else if (c == '>' && cdataBrackets_ == 2) {
          cdataBrackets_ = 0;
          endSkip();
        } else {
          while (cdataBrackets_ > 0) {
            decodeTextByte(']');
            cdataBrackets_--;
          }
          decodeTextByte(c);
        }
        break;
      case SKIP_BANG_OR_PI:
        if (c == '>') endSkip();
        break;
    }
  }

  void processByteInTag(uint8_t c) {
    switch (tagState_) {
      case TAG_IDLE:
        if (c == '/') {
          tagIsClose_ = true;
          tagState_ = TAG_IN_NAME;
        } else if (c == '!') {
          // Look ahead for "--" (comment) or "[CDATA[" via a tiny local buffer; anything else
          // starting with '!' is a bang declaration (DOCTYPE, etc.), skipped to the next '>'.
          bangLen_ = 0;
          tagState_ = TAG_BANG_LOOKAHEAD;
        } else if (c == '?') {
          isPi_ = true;
          beginSkip(SKIP_BANG_OR_PI);
          tagState_ = TAG_SKIPPING;
        } else {
          tagIsClose_ = false;
          tagName_[0] = static_cast<char>(c);
          tagNameLen_ = 1;
          tagState_ = TAG_IN_NAME;
        }
        break;
      case TAG_BANG_LOOKAHEAD:
        if (bangLen_ < 7) bangLookahead_[bangLen_++] = static_cast<char>(c);
        if (bangLen_ == 2 && bangLookahead_[0] == '-' && bangLookahead_[1] == '-') {
          beginSkip(SKIP_COMMENT);
          tagState_ = TAG_SKIPPING;
        } else if (bangLen_ == 7 && std::memcmp(bangLookahead_, "[CDATA[", 7) == 0) {
          beginSkip(SKIP_CDATA);
          tagState_ = TAG_SKIPPING;
        } else if (bangLen_ >= 2 && !(bangLen_ == 2 && bangLookahead_[0] == '-')) {
          // Not a comment opener and can no longer become "[CDATA[" -- generic bang decl.
          if (!(bangLen_ <= 7 && std::memcmp(bangLookahead_, "[CDATA[", bangLen_) == 0)) {
            beginSkip(SKIP_BANG_OR_PI);
            tagState_ = TAG_SKIPPING;
            if (c == '>') endSkip();
          }
        }
        break;
      case TAG_SKIPPING:
        // Not currently reachable (processByte()'s own inSkip_ check intercepts every byte
        // before dispatch reaches here once inSkip_ is set), but kept correct defensively.
        processSkipByte(c);
        if (!inSkip_) {
          tagState_ = TAG_IDLE;
          globalInTag_ = false;
        }
        break;
      case TAG_IN_NAME:
        if (c == '>' || c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/') {
          tagName_[tagNameLen_] = '\0';
          if (tagNameLen_ > 0) {
            if (tagIsClose_)
              handleCloseTagName(tagName_);
            else
              handleOpenTagName(tagName_);
            if (c == '/' && !tagIsClose_) handleCloseTagName(tagName_);  // self-closing, e.g. <br/>
          }
          tagNameLen_ = 0;
          tagState_ = (c == '>') ? TAG_IDLE : TAG_ATTRS;
        } else if (tagNameLen_ + 1 < static_cast<int>(sizeof(tagName_))) {
          tagName_[tagNameLen_++] = static_cast<char>(c);
        }
        break;
      case TAG_ATTRS:
        if (!inAttrQuote_) {
          if (c == '"' || c == '\'') {
            inAttrQuote_ = true;
            attrQuoteChar_ = c;
          }
        } else if (c == attrQuoteChar_) {
          inAttrQuote_ = false;
        }
        if (c == '/' && !inAttrQuote_ && !tagIsClose_) {
          handleCloseTagName(lastOpenedName_);  // self-closing, e.g. <img src="x" />
        }
        break;
    }
  }

  void processByte(uint8_t c) {
    if (globalInEntity_) {
      if (entityLen_ + 1 < sizeof(entityBuffer_)) {
        entityBuffer_[entityLen_++] = static_cast<char>(c);
      } else {
        flushEntityAsLiteral();
        processByte(c);
        return;
      }
      if (c == ';') {
        finishEntity();
      } else if (c == '<' || c == '&' || c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        entityLen_--;  // the terminator is not part of the literal
        flushEntityAsLiteral();
        processByte(c);
      }
      return;
    }

    if (inSkip_) {
      processSkipByte(c);
      if (!inSkip_) {
        // Comment/CDATA/bang-decl/PI has fully closed -- must also drop globalInTag_, or every
        // byte after it (real visible text, or the next real tag) gets misrouted into
        // processByteInTag() as if still inside markup, silently swallowing it.
        tagState_ = TAG_IDLE;
        globalInTag_ = false;
      }
      return;
    }

    if (c == '<') {
      flushPendingCodepoint();
      globalInTag_ = true;
      tagState_ = TAG_IDLE;
      tagNameLen_ = 0;
      tagIsClose_ = false;
      inAttrQuote_ = false;
    } else if (globalInTag_ && c == '>' && !(tagState_ == TAG_ATTRS && inAttrQuote_)) {
      if (tagState_ == TAG_IN_NAME && tagNameLen_ > 0) {
        tagName_[tagNameLen_] = '\0';
        if (tagIsClose_)
          handleCloseTagName(tagName_);
        else
          handleOpenTagName(tagName_);
        tagNameLen_ = 0;
      }
      globalInTag_ = false;
      inAttrQuote_ = false;
      tagState_ = TAG_IDLE;
    } else if (globalInTag_) {
      // Remember the last opened element's name so a later self-close ('/' inside TAG_ATTRS)
      // closes the right element even though tagName_ isn't repopulated in TAG_ATTRS state.
      if (tagState_ == TAG_IN_NAME) {
        std::strncpy(lastOpenedName_, tagName_, sizeof(lastOpenedName_) - 1);
        lastOpenedName_[sizeof(lastOpenedName_) - 1] = '\0';
      }
      processByteInTag(c);
    } else if (c == '&') {
      flushPendingCodepoint();
      globalInEntity_ = true;
      entityBuffer_[0] = '&';
      entityLen_ = 1;
    } else {
      decodeTextByte(c);
    }
  }

  visibletext::Tracker tracker_;
  bool stopped_ = false;
  uint32_t visibleOffset_ = 0;
  bool lastWasCr_ = false;
  uint32_t utf8Cp_ = 0;
  uint8_t utf8Remaining_ = 0;

  bool globalInTag_ = false;
  bool globalInEntity_ = false;
  static constexpr size_t MAX_ENTITY_SIZE = 16;
  char entityBuffer_[MAX_ENTITY_SIZE] = {};
  size_t entityLen_ = 0;

  enum TagParseState { TAG_IDLE, TAG_IN_NAME, TAG_ATTRS, TAG_BANG_LOOKAHEAD, TAG_SKIPPING } tagState_ = TAG_IDLE;
  bool tagIsClose_ = false;
  char tagName_[MAX_TAG_NAME_LEN + 2] = {};
  int tagNameLen_ = 0;
  char lastOpenedName_[MAX_TAG_NAME_LEN + 2] = {};
  bool inAttrQuote_ = false;
  char attrQuoteChar_ = 0;

  char bangLookahead_[7] = {};
  int bangLen_ = 0;
  bool inSkip_ = false;
  bool isPi_ = false;
  SkipKind skipKind_ = SKIP_BANG_OR_PI;
  uint32_t skipTail_ = 0;
  uint8_t cdataBrackets_ = 0;
};

// ---- Ancestry-recording resolvers ----------------------------------------------------------
// Shared ancestry bookkeeping for the resolvers below: records (tagName, siblingIndex) at
// each open <body>-descendant level in a fixed array, bounded by MAX_XPATH_DEPTH. Deterministic
// depth-cap fallback: once real nesting exceeds the cap, paragraph/list-item counting keeps
// working (it doesn't need the array), but no further ancestry segments are recorded -- a match
// found beyond the cap yields an XPath truncated at the deepest recorded (16th-level) ancestor
// rather than the exact target element. This never crashes or grows memory; it only reduces
// precision for documents nested unrealistically deep (real EPUB XHTML rarely exceeds ~10
// levels).
class AncestryRecordingScanner : public BoundedHtmlScanner {
 protected:
  void onBodyOpen() override {
    ancestryCount_ = 0;
    depthBeyondCap_ = 0;
    levels_[0].reset();
  }

  void onOpenTag(const char* name) override {
    bool recorded;
    if (depthBeyondCap_ > 0 || ancestryCount_ >= MAX_XPATH_DEPTH) {
      depthBeyondCap_++;
      recorded = false;
    } else {
      const int siblingIdx = levels_[ancestryCount_].nextIndex(name);
      std::strncpy(ancestry_[ancestryCount_].name, name, MAX_TAG_NAME_LEN);
      ancestry_[ancestryCount_].name[MAX_TAG_NAME_LEN] = '\0';
      ancestry_[ancestryCount_].index = siblingIdx;
      ancestryCount_++;
      levels_[ancestryCount_].reset();
      recorded = true;
    }
    // Always fires, even beyond the depth cap: paragraph/list-item counting (and progress
    // character counting) must keep working regardless of nesting depth -- KOReader progress
    // counts <p>/<li> globally, not by how deep they happen to be nested. Only the ANCESTRY
    // array recording above is capped; a match found beyond the cap still gets a valid xpath,
    // truncated at the deepest recorded (16th) ancestor -- see class comment.
    onChildOpened(name, recorded);
  }

  void onCloseTag(const char* name) override {
    bool wasRecorded;
    if (depthBeyondCap_ > 0) {
      depthBeyondCap_--;
      wasRecorded = false;
    } else if (ancestryCount_ > 0) {
      wasRecorded = true;
    } else {
      return;  // unbalanced close past body-open; defensively ignore rather than underflow
    }
    onChildClosing(name, wasRecorded);
    if (wasRecorded) ancestryCount_--;
    onChildClosed(name, wasRecorded);
  }

  // Hooks for the leaf classes: fire for EVERY element inside <body>, regardless of whether it
  // was beyond the depth cap (see onOpenTag's comment) -- `recorded` tells the leaf class
  // whether ancestryPath()/ancestryDepth() actually grew for this element (false once capped).
  virtual void onChildOpened(const char* /*name*/, bool /*recorded*/) {}
  virtual void onChildClosing(const char* /*name*/, bool /*recorded*/) {}  // ancestry still includes it
  virtual void onChildClosed(const char* /*name*/, bool /*recorded*/) {}  // ancestry popped

  int ancestryDepth() const { return ancestryCount_; }
  const AncestrySegment* ancestryPath() const { return ancestry_; }
  bool depthCapped() const { return depthBeyondCap_ > 0; }

 private:
  AncestrySegment ancestry_[MAX_XPATH_DEPTH];
  LevelSiblingState levels_[MAX_XPATH_DEPTH + 1];
  int ancestryCount_ = 0;
  int depthBeyondCap_ = 0;
};

// Replaces XPathParagraphResolver (Expat-based). Finds the Nth <p>/<li> (KOReader progress
// counts both, matching the prior implementation) and captures its ancestry path.
class BoundedXPathParagraphResolver final : public AncestryRecordingScanner {
 public:
  explicit BoundedXPathParagraphResolver(const int targetParagraph) : targetParagraph_(targetParagraph) {}

  bool hasMatch() const { return !xpath_.empty(); }
  const std::string& getXPath() const { return xpath_; }
  bool wasDepthCapped() const { return depthCapped(); }

  int spineIndex = 0;

 protected:
  void onChildOpened(const char* name, bool recorded) override {
    (void)recorded;
    if (matched_) return;
    // Counted regardless of `recorded`: KOReader progress counts <p>/<li> globally. If the
    // match happens beyond the ancestry depth cap, buildParagraphXPath() below naturally
    // truncates at whatever ancestryDepth() actually reached (capped at MAX_XPATH_DEPTH) --
    // see AncestryRecordingScanner's class comment for the deterministic fallback rationale.
    if (std::strcmp(name, "p") == 0 || std::strcmp(name, "li") == 0) {
      paragraphCount_++;
      if (paragraphCount_ == targetParagraph_) {
        xpath_ = buildParagraphXPath(spineIndex, ancestryPath(), ancestryDepth(), 0, 0);
        matched_ = true;
        requestStop();
      }
    }
  }

 private:
  const int targetParagraph_;
  int paragraphCount_ = 0;
  bool matched_ = false;
  std::string xpath_;
};

// CREngine text-node model shared by the two offset resolvers, matching BookOrbit v3.11.0
// position-converter (chapter-text-index.ts emitRun, xpointer.utils.ts), i.e. KOReader's units.
// Page caches keep RAW visible offsets; only the XPointer is in engine units:
//   - a text run is the character data between two boundaries (element edge, comment, PI, CDATA)
//     directly inside one element;
//   - text()[k] counts only runs that contain something other than ASCII space/tab/CR/LF;
//     whitespace-only runs are skipped;
//   - inside a run, each run of ASCII whitespace (including a leading one) is one engine code
//     point; Unicode spaces (U+00A0, U+3000, ...) and astral code points count once each.
class TextNodeScanner : public AncestryRecordingScanner {
 protected:
  static bool isEngineSpace(uint32_t cp) { return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r'; }

  void onChildOpened(const char* /*name*/, bool recorded) override {
    if (recorded) runIndexAtDepth_[ancestryDepth()] = 0;
    pendingRun_ = true;
  }
  void onChildClosed(const char* /*name*/, bool /*recorded*/) override { pendingRun_ = true; }
  void onMarkupBoundary() override { pendingRun_ = true; }
  void onBodyOpen() override {
    AncestryRecordingScanner::onBodyOpen();
    runIndexAtDepth_[0] = 0;
    pendingRun_ = true;
  }

  // Call for every counted code point before using the accessors below.
  void advanceRun(uint32_t cp) {
    if (pendingRun_) {
      pendingRun_ = false;
      runHasText_ = false;
      engineCount_ = 0;
      lastWasSpace_ = false;
    }
    const bool space = isEngineSpace(cp);
    if (!space || !lastWasSpace_) {
      engineIndex_ = engineCount_++;
    } else {
      engineIndex_ = engineCount_ - 1;  // folded into the previous whitespace code point
    }
    lastWasSpace_ = space;
    if (!space && !runHasText_) {
      runHasText_ = true;
      runIndexAtDepth_[ancestryDepth()]++;
    }
  }
  bool runHasText() const { return runHasText_; }
  int currentRunIndex() const { return runIndexAtDepth_[ancestryDepth()]; }  // valid when runHasText()
  uint32_t engineIndex() const { return engineIndex_; }
  bool runEnded() const { return pendingRun_; }

 private:
  int runIndexAtDepth_[MAX_XPATH_DEPTH + 1] = {};
  bool pendingRun_ = true;
  bool runHasText_ = false;
  bool lastWasSpace_ = false;
  uint32_t engineCount_ = 0;
  uint32_t engineIndex_ = 0;
};

// Counts all visible body code points (VisibleText rule). Replaces the <p>-only
// BoundedVisibleCharCounter, whose narrower basis made div/span/heading-only chapters report no
// text and fall back to a chapter-root XPath (CrossPoint #3923).
class BoundedVisibleTextCounter final : public BoundedHtmlScanner {
 public:
  uint32_t totalVisibleChars() const { return visibleOffset(); }
  // Code points up to and including the last non-whitespace one. Trailing formatting whitespace
  // is excluded so a 100% target still resolves inside real text.
  uint32_t textEnd() const { return textEnd_; }

 protected:
  void onVisibleCodepoint(uint32_t cp, uint32_t offset) override {
    if (!visibletext::isAnchorWhitespace(cp)) textEnd_ = offset + 1;
  }

 private:
  uint32_t textEnd_ = 0;
};

// Raw visible offset -> XPointer (engine units). Exclusive: anchor BEFORE the code point at
// `target` (zero-based),
// used for page-start offsets. Inclusive: anchor AFTER the target-th code point (1-based),
// used for percentage progress so the output matches CrossPoint's findXPathForProgress.
// A target on whitespace never anchors there: it carries forward to the next non-whitespace
// code point, which is the first thing a reader would see.
class BoundedOffsetXPathResolver final : public TextNodeScanner {
 public:
  enum class Mode { Exclusive, Inclusive };

  BoundedOffsetXPathResolver(uint32_t target, Mode mode = Mode::Exclusive) : mode_(mode) {
    if (mode == Mode::Inclusive) {
      target_ = target > 0 ? target - 1 : 0;
    } else {
      target_ = target;
    }
  }

  bool hasMatch() const { return !xpath_.empty(); }
  const std::string& getXPath() const { return xpath_; }
  bool wasDepthCapped() const { return depthCapped(); }
  // Offset of the code point the anchor names (>= target after whitespace carry-forward).
  uint32_t anchoredOffset() const { return anchoredOffset_; }

  int spineIndex = 0;

 protected:
  void onVisibleCodepoint(uint32_t cp, uint32_t offset) override {
    advanceRun(cp);
    if (offset < target_) return;
    if (isEngineSpace(cp)) {
      carried_ = true;
      return;
    }
    // Raw visible offset in, CREngine run index and engine offset out (see TextNodeScanner).
    const bool after = mode_ == Mode::Inclusive && !carried_;
    const uint32_t charOff = engineIndex() + (after ? 1 : 0);
    xpath_ = buildParagraphXPath(spineIndex, ancestryPath(), ancestryDepth(), currentRunIndex(), charOff,
                                 /*includeZeroOffset=*/true);
    anchoredOffset_ = offset;
    requestStop();
  }

 private:
  Mode mode_;
  uint32_t target_ = 0;
  bool carried_ = false;
  uint32_t anchoredOffset_ = 0;
  std::string xpath_;
};

// XPointer -> visible offset, the inverse of BoundedOffsetXPathResolver.
//   text()[k].c  -> raw offset of the c-th CREngine code point of the k-th non-whitespace run
//                   (TextNodeScanner); a pointer at or past the run's end clamps to its last
//                   non-whitespace code point (so the page shown still contains it).
// Backward compatibility: XPaths written by 5c88962 counted raw code points and whitespace-only
// runs. They differ from engine units only inside runs with repeated/leading ASCII whitespace or
// after a whitespace-only run, so they still resolve inside the same element; the error is bounded
// by that element's whitespace and the element-start fallback below catches missing runs.
//   element only -> the first non-whitespace code point at or after the element's start
//                   (an empty <p> therefore resolves to the next real text, not to nothing).
// If the text node is missing but the element exists, the element rule applies.
class BoundedXPathOffsetResolver final : public TextNodeScanner {
 public:
  explicit BoundedXPathOffsetResolver(const ParsedXPointer& target) : target_(target) {}

  bool hasMatch() const { return resolved_; }
  bool elementFound() const { return elementFound_; }
  uint32_t offset() const { return offset_; }

 protected:
  void onChildOpened(const char* name, bool recorded) override {
    endTargetNode();
    TextNodeScanner::onChildOpened(name, recorded);
    if (!recorded || resolved_) return;
    const int d = ancestryDepth() - 1;
    if (matched_ == d && d < target_.stepCount && visibletext::equalsIgnoreCaseBoth(name, target_.steps[d].name) &&
        ancestryPath()[d].index == target_.steps[d].index) {
      matched_ = d + 1;
      if (matched_ == target_.stepCount && !elementFound_) onTargetElementOpened();
    }
  }

  void onChildClosing(const char* name, bool recorded) override {
    (void)name;
    endTargetNode();
    if (!recorded || resolved_) return;
    const int d = ancestryDepth() - 1;
    if (matched_ > d) {
      if (matched_ == target_.stepCount && d == target_.stepCount - 1) onTargetElementClosed();
      matched_ = d;
    }
  }

  void onMarkupBoundary() override {
    endTargetNode();
    TextNodeScanner::onMarkupBoundary();
  }

  void onBodyOpen() override {
    TextNodeScanner::onBodyOpen();
    if (target_.stepCount == 0) onTargetElementOpened();  // an empty step list targets <body>
  }

  void onBodyClose() override {
    endTargetNode();
    if (!resolved_ && target_.stepCount == 0 && elementFound_) onTargetElementClosed();
  }

  void onVisibleCodepoint(uint32_t cp, uint32_t offset) override {
    advanceRun(cp);
    if (resolved_) return;
    const bool whitespace = isEngineSpace(cp);
    if (seekingText_) {
      if (!whitespace) resolve(offset);
      return;
    }
    if (!elementFound_ || matched_ != target_.stepCount) return;
    if (!whitespace && !fallbackOffset_.has_value()) fallbackOffset_ = offset;
    // Engine offset c names the c-th CREngine code point of run k. A whitespace target (folded
    // or not) lands on the next non-whitespace code point of the run, which is what is drawn.
    if (ancestryDepth() == target_.stepCount && !depthCapped() && target_.textNode > 0 && !whitespace &&
        runHasText() && currentRunIndex() == target_.textNode) {
      inTargetNode_ = true;
      lastTargetNodeOffset_ = offset;
      if (engineIndex() >= target_.charOffset) resolve(offset);
    }
  }

  void onStreamEnd() override {
    endTargetNode();
    if (!resolved_ && elementFound_ && fallbackOffset_.has_value()) resolve(*fallbackOffset_);
  }

 private:
  void onTargetElementOpened() {
    matched_ = target_.stepCount;
    elementFound_ = true;
    seekingText_ = target_.textNode == 0;
  }

  // The element ended without the requested text node or char: use its first visible text, or
  // the next text after it when it had none.
  void onTargetElementClosed() {
    if (resolved_) return;
    if (fallbackOffset_.has_value()) {
      resolve(*fallbackOffset_);
    } else {
      seekingText_ = true;
    }
  }

  // A text-run boundary while inside the requested node: the char offset was past its end.
  void endTargetNode() {
    if (inTargetNode_ && !resolved_) resolve(lastTargetNodeOffset_);
    inTargetNode_ = false;
  }

  void resolve(uint32_t offset) {
    offset_ = offset;
    resolved_ = true;
    inTargetNode_ = false;
    requestStop();
  }

  ParsedXPointer target_;
  int matched_ = 0;
  bool elementFound_ = false;
  bool seekingText_ = false;
  bool inTargetNode_ = false;
  uint32_t lastTargetNodeOffset_ = 0;
  std::optional<uint32_t> fallbackOffset_;
  bool resolved_ = false;
  uint32_t offset_ = 0;
};

}  // namespace koxpath_detail
