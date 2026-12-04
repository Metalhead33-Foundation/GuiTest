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
