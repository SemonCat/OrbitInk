#pragma once

// Inbound KOReader/BookOrbit XPointer head normalization.
//
// CREngine DOM version 20260812 writes an explicit [1] on the first sibling, so current KOReader
// (and Kobalt's release) send "/body[1]/DocFragment[2]/body[1]/p[3]/text()[1].4" where older
// builds sent "/body/DocFragment[2]/body/p[3]/text()[1].4". The server stores and returns it as
// sent. Every inbound parser here expected the plain head, missed the chapter number and fell
// back to the whole-book percentage (wrong chapter). See CrossPoint #4688.
//
// Only the two fixed steps of the head are rewritten: the document root /body and the fragment's
// body. [1] on any other node is meaningful XPath and is kept. The result is used to INTERPRET a
// position only; the original string stays the wire identity (receipts, same-event comparisons,
// echoed XPaths, bookmark keys).
//
// Malformed heads (a body index other than [1], leading zeros, non-digits, an absurd fragment
// number) are rejected: interpret() returns an empty string, which every caller treats as "no
// structural anchor" and maps by percentage, instead of trusting a fragment number from a string
// it does not understand.

#include <cstddef>
#include <string>

namespace xpointerhead {

enum class Form { Plain, Indexed, Malformed, Other };

namespace detail {
// "[digits]" at pos with no leading zero and at most maxDigits digits. Sets end past ']'.
inline bool readIndex(const std::string& s, size_t pos, size_t maxDigits, size_t& end, unsigned long& value) {
  if (pos >= s.size() || s[pos] != '[') return false;
  size_t i = pos + 1;
  const size_t start = i;
  value = 0;
  while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
    if (i - start >= maxDigits) return false;
    value = value * 10 + static_cast<unsigned long>(s[i] - '0');
    ++i;
  }
  if (i == start || i >= s.size() || s[i] != ']') return false;
  if (s[start] == '0') return false;  // "[0]" and "[01]" are not CREngine output
  end = i + 1;
  return true;
}

inline bool startsWith(const std::string& s, size_t pos, const char* lit) {
  return s.compare(pos, std::char_traits<char>::length(lit), lit) == 0;
}

// Optional "[1]" after a body step. True when well formed; `indexed` reports whether it was there.
inline bool readBodyIndex(const std::string& s, size_t& pos, bool& indexed) {
  if (pos < s.size() && s[pos] == '[') {
    size_t end = 0;
    unsigned long v = 0;
    if (!readIndex(s, pos, 3, end, v) || v != 1) return false;  // there is exactly one body
    pos = end;
    indexed = true;
  }
  return true;
}
}  // namespace detail

// Classifies `xpath` and, for Plain/Indexed, writes the plain-head form to `plain`.
inline Form classify(const std::string& xpath, std::string& plain) {
  using namespace detail;
  if (!startsWith(xpath, 0, "/body")) return Form::Other;
  size_t pos = 5;
  bool indexed = false;
  if (pos < xpath.size() && xpath[pos] != '/' && xpath[pos] != '[') return Form::Other;  // "/bodyX..."
  if (!readBodyIndex(xpath, pos, indexed)) return Form::Malformed;
  if (!startsWith(xpath, pos, "/DocFragment")) return indexed ? Form::Malformed : Form::Other;
  pos += 12;
  if (pos >= xpath.size() || xpath[pos] != '[') {
    // A bare DocFragment has no chapter number to misread; leave it to the existing parsers.
    if (indexed) return Form::Malformed;
    plain = xpath;
    return Form::Plain;
  }
  const size_t fragStart = pos;
  size_t fragEnd = 0;
  unsigned long fragment = 0;
  if (!readIndex(xpath, pos, 5, fragEnd, fragment)) return Form::Malformed;
  pos = fragEnd;
  std::string out = "/body/DocFragment" + xpath.substr(fragStart, fragEnd - fragStart);
  if (pos < xpath.size() && startsWith(xpath, pos, "/body")) {
    size_t after = pos + 5;
    if (after < xpath.size() && xpath[after] != '/' && xpath[after] != '[' && xpath[after] != '.') {
      return Form::Malformed;  // "/bodyX"
    }
    if (!readBodyIndex(xpath, after, indexed)) return Form::Malformed;
    out += "/body";
    out += xpath.substr(after);
  } else {
    out += xpath.substr(pos);  // end, ".N", or something the existing parsers judge
  }
  plain = std::move(out);
  return indexed ? Form::Indexed : Form::Plain;
}

// The string inbound parsers should read: the plain head for Plain/Indexed, the input for
// non-XPointer strings (they never matched before either), empty for a malformed head.
inline std::string interpret(const std::string& xpath) {
  std::string plain;
  switch (classify(xpath, plain)) {
    case Form::Plain:
    case Form::Indexed:
      return plain;
    case Form::Other:
      return xpath;
    case Form::Malformed:
      return {};
  }
  return {};
}

}  // namespace xpointerhead
