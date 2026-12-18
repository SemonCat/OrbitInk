#pragma once

#include <Epub.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

class ChapterXPathResolver {
 public:
  /**
   * Resolve the Nth paragraph in a spine item to its real XHTML ancestry path.
   *
   * Returns a KOReader-compatible path like:
   * /body/DocFragment[8]/body/div[2]/section[1]/p[4]
   *
   * An empty string means parsing failed or the paragraph index was not found.
   */
  static std::string findXPathForParagraph(const std::shared_ptr<Epub>& epub, int spineIndex, uint16_t paragraphIndex);

  /**
   * Resolve a zero-based visible-text offset (lib/Epub/Epub/VisibleText.h) to an XPointer naming
   * the first non-whitespace code point at or after it, e.g.
   * /body/DocFragment[8]/body/div[2]/span[1]/text()[1].0
   *
   * An empty string means parsing failed or no text exists at or after the offset.
   */
  static std::string findXPathForVisibleTextOffset(const std::shared_ptr<Epub>& epub, int spineIndex,
                                                   uint32_t visibleTextOffset);

  /**
   * Inverse of findXPathForVisibleTextOffset for any KOReader/BookOrbit XPointer in this spine
   * item. A char offset past its text node clamps to that node's last code point; an element-only
   * pointer (or a missing text node) resolves to the element's first visible text, or the next
   * text after an empty element. nullopt when the pointer is malformed, names another
   * DocFragment, or its element does not exist.
   */
  static std::optional<uint32_t> findVisibleTextOffsetForXPath(const std::shared_ptr<Epub>& epub, int spineIndex,
                                                               const std::string& xpath);

  /**
   * Resolve intra-spine progress to a real XHTML ancestry path plus text offset. Progress is
   * measured over all visible body text (not only <p>), matching CrossPoint 2.0.0.
   *
   * Returns a KOReader-compatible path like:
   * /body/DocFragment[8]/body/div[2]/section[1]/p[4]/text().96
   *
   * An empty string means parsing failed or the location could not be resolved.
   */
  static std::string findXPathForProgress(const std::shared_ptr<Epub>& epub, int spineIndex, float intraSpineProgress);
};
