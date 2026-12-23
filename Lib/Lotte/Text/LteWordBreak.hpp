#ifndef LTEWORDBREAK_HPP
#define LTEWORDBREAK_HPP
/**
 * @file LteWordBreak.hpp
 * @brief Word and line break queries backed by libunibreak and SheenBidi's Unicode tables.
 *
 * `TextInput` needs one question answered for Ctrl+arrow and double click: is this code point part
 * of a word? `isWordCodePoint` answers it from SheenBidi's general-category table, and
 * `isIdeographic` from its script table. Full UAX#29 word boundaries and UAX#14 line-break
 * opportunities come from libunibreak (`wordBreakBoundaries`, `isLineBreakAllowed`,
 * `lineBreakOpportunities`); `TextLayout` uses the line-breaking query for wrapping. Scripts
 * that need a dictionary (Thai, Lao, Khmer, Japanese) still accept a host `WordSegmenter`, and
 * the ideograph test makes Han characters step one at a time without one.
 */
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Text {

/** @brief True when @p codepoint is a letter, digit, connector punctuation, mark or apostrophe. */
bool isWordCodePoint(char32_t codepoint) noexcept;

/** @brief True for a Han ideograph, which is one word per code point without a dictionary. */
bool isIdeographic(char32_t codepoint) noexcept;

/**
 * @brief Returns the UAX#29 word-break boundaries of @p text.
 *
 * Indices are code-point offsets; the list always ends with `text.size()`.
 * @param text UTF-32 text to segment.
 * @param language Optional BCP 47 language tag for language-specific rules.
 */
std::vector<std::size_t> wordBreakBoundaries(std::u32string_view text,
											 std::string_view language = {});

/**
 * @brief True when UAX#14 allows a line break between @p before and @p after.
 * @param before Code point before the break opportunity.
 * @param after Code point after it.
 * @param language Optional BCP 47 language tag.
 */
bool isLineBreakAllowed(char32_t before, char32_t after, std::string_view language = {});

/**
 * @brief Returns the UAX#14 line-break opportunity after each code point.
 *
 * A `true` entry at index `i` means a line may end after `text[i]` (a mandatory
 * or allowed break); the final code point is reported `false` because the end of
 * the text is not a wrap point of its own.
 * @param text UTF-32 text to analyse.
 * @param language Optional BCP 47 language tag.
 */
std::vector<bool> lineBreakOpportunities(std::u32string_view text,
										 std::string_view language = {});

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

/**
 * @brief A longest-match dictionary segmenter over a host-supplied word list.
 *
 * Add the words (UTF-8) and install @ref callback on a `TextInput`. Forward matching takes the
 * longest word starting at the index, backward the longest ending there; when no word matches, the
 * walk falls back to one code point so the caret still moves. The dictionary owns no language data
 * and does not ship words; it is the mechanism a Thai/Lao/Khmer/Japanese host feeds.
 *
 * The callback captures `this`, so the dictionary must outlive the field's use of it.
 */
class DictionarySegmenter
{
public:
	/** @brief Adds @p word; empty strings are ignored. */
	void addWord(std::string word);
	/** @brief Removes every word. */
	void clear();
	/** @brief True when no word is registered. */
	bool empty() const noexcept { return wordList.empty(); }
	/** @brief The registered words, in insertion order. */
	const std::vector<std::string>& words() const noexcept { return wordList; }

	/** @brief Longest word starting at @p index, or the next code point when none matches. */
	std::size_t next(std::string_view text, std::size_t index) const;
	/** @brief Longest word ending at @p index, or the previous code point when none matches. */
	std::size_t previous(std::string_view text, std::size_t index) const;
	/** @brief A callback that dispatches @ref next / @ref previous; captures this. */
	WordSegmenter callback() const;

private:
	/** @brief Host words, insertion order. */
	std::vector<std::string> wordList;
};

} // namespace Text
} // namespace Lotte

#endif // LTEWORDBREAK_HPP
