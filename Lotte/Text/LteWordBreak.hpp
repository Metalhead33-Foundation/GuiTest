#ifndef LTEWORDBREAK_HPP
#define LTEWORDBREAK_HPP
/**
 * @file LteWordBreak.hpp
 * @brief Unicode word-character classification without a segmentation dictionary.
 *
 * `TextInput` needs one question answered for Ctrl+arrow and double click: is this code point part
 * of a word? This is a generated range table of the Unicode letter, number, connector-punctuation
 * and combining-mark categories, plus an explicit CJK ideograph test. It is not UAX#29 dictionary
 * segmentation; scripts that need a dictionary (Thai, Lao, Khmer, Japanese) still fall back to a
 * word run, and the ideograph test makes Han characters step one at a time.
 */
#include <cstdint>
#include <functional>
#include <string_view>

namespace Lotte {
namespace Text {

/** @brief True when @p codepoint is a letter, digit, connector punctuation, mark or apostrophe. */
bool isWordCodePoint(char32_t codepoint) noexcept;

/** @brief True for a Han ideograph, which is one word per code point without a dictionary. */
bool isIdeographic(char32_t codepoint) noexcept;

/**
 * @brief A host dictionary's word boundary callback.
 *
 * @param text The UTF-8 buffer.
 * @param index Byte offset inside the buffer; always a code-point boundary.
 * @param direction `+1` for the end of the run containing @p index, `-1` for its start.
 * @return A byte offset on a code-point boundary, clamped by the field.
 *
 * The callback is the dictionary seam: Thai, Lao, Khmer and Japanese need a language dictionary,
 * which this library does not ship. A host installs its segmenter on `TextInput`; without one the
 * field uses the range table above and Han-per-ideograph stepping.
 */
using WordSegmenter =
	std::function<std::size_t(std::string_view text, std::size_t index, int direction)>;

} // namespace Text
} // namespace Lotte

#endif // LTEWORDBREAK_HPP
