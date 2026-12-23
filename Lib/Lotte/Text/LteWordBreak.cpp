/**
 * @file LteWordBreak.cpp
 * @brief Unicode word/line break queries over SheenBidi's categories and libunibreak.
 *
 * `isWordCodePoint` and `isIdeographic` read SheenBidi's general-category and
 * script tables, so they cover the whole Unicode database instead of a generated
 * range table. `wordBreakBoundaries`, `isLineBreakAllowed` and
 * `lineBreakOpportunities` delegate to libunibreak's UAX#29 and UAX#14
 * implementations. `DictionarySegmenter` remains the host seam for languages
 * that need a dictionary (Thai, Lao, Khmer, Japanese).
 */
#include <Lotte/Text/LteWordBreak.hpp>
#include <SheenBidi/SheenBidi.h>
#include <linebreak.h>
#include <unibreakbase.h>
#include <wordbreak.h>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Text {

bool isWordCodePoint(char32_t codepoint) noexcept
{
if (codepoint == 0x0027u || codepoint == 0x2019u) {
return true;
}
const auto value = static_cast<std::uint32_t>(codepoint);
if (value > SBCodepointMax) {
return false;
}
const SBGeneralCategory category = SBCodepointGetGeneralCategory(static_cast<SBCodepoint>(value));
return SBGeneralCategoryIsLetter(category)
|| SBGeneralCategoryIsNumber(category)
|| SBGeneralCategoryIsMark(category)
|| category == SBGeneralCategoryPC;
}

bool isIdeographic(char32_t codepoint) noexcept
{
const auto value = static_cast<std::uint32_t>(codepoint);
if (value > SBCodepointMax) {
return false;
}
return SBCodepointGetScript(static_cast<SBCodepoint>(value)) == SBScriptHANI;
}

std::vector<std::size_t> wordBreakBoundaries(std::u32string_view text, std::string_view language)
{
std::vector<std::size_t> boundaries;
if (text.empty()) {
return boundaries;
}
static_assert(sizeof(char32_t) == sizeof(utf32_t));
std::vector<char> breaks(text.size(), WORDBREAK_BREAK);
const std::string languageTag(language);
init_wordbreak();
set_wordbreaks_utf32(reinterpret_cast<const utf32_t*>(text.data()), text.size(),
 languageTag.empty() ? nullptr : languageTag.c_str(), breaks.data());
for (std::size_t i = 0; i < breaks.size(); ++i) {
if (breaks[i] == WORDBREAK_BREAK) {
boundaries.push_back(i + 1);
}
}
if (boundaries.empty() || boundaries.back() != text.size()) {
boundaries.push_back(text.size());
}
return boundaries;
}

bool isLineBreakAllowed(char32_t before, char32_t after, std::string_view language)
{
const std::string languageTag(language);
const int result = is_line_breakable(static_cast<utf32_t>(before), static_cast<utf32_t>(after),
 languageTag.empty() ? nullptr : languageTag.c_str());
return result == LINEBREAK_ALLOWBREAK || result == LINEBREAK_MUSTBREAK;
}

std::vector<bool> lineBreakOpportunities(std::u32string_view text, std::string_view language)
{
std::vector<bool> opportunities(text.size(), false);
if (text.empty()) {
return opportunities;
}
static_assert(sizeof(char32_t) == sizeof(utf32_t));
std::vector<char> breaks(text.size(), LINEBREAK_NOBREAK);
const std::string languageTag(language);
init_linebreak();
set_linebreaks_utf32(reinterpret_cast<const utf32_t*>(text.data()), text.size(),
 languageTag.empty() ? nullptr : languageTag.c_str(), breaks.data());
for (std::size_t i = 0; i < breaks.size(); ++i) {
opportunities[i] = breaks[i] == LINEBREAK_ALLOWBREAK || breaks[i] == LINEBREAK_MUSTBREAK;
}
return opportunities;
}

namespace {

/** @brief One UTF-8 code point forward, clamped to the end. */
std::size_t nextBoundary(std::string_view text, std::size_t index) noexcept
{
if (index >= text.size()) {
return text.size();
}
std::size_t position = index + 1;
while (position < text.size()
   && (static_cast<unsigned char>(text[position]) & 0xC0u) == 0x80u) {
++position;
}
return position;
}

/** @brief One UTF-8 code point backward, clamped to zero. */
std::size_t previousBoundary(std::string_view text, std::size_t index) noexcept
{
if (index == 0) {
return 0;
}
std::size_t position = std::min(index, text.size()) - 1;
while (position > 0
   && (static_cast<unsigned char>(text[position]) & 0xC0u) == 0x80u) {
--position;
}
return position;
}

} // namespace

void DictionarySegmenter::addWord(std::string word)
{
if (!word.empty()) {
wordList.push_back(std::move(word));
}
}

void DictionarySegmenter::clear()
{
wordList.clear();
}

std::size_t DictionarySegmenter::next(std::string_view text, std::size_t index) const
{
if (index >= text.size()) {
return text.size();
}
std::size_t best = index;
for (const std::string& word : wordList) {
if (word.size() <= text.size() - index
&& text.substr(index, word.size()) == word
&& (best == index || word.size() > best - index)) {
best = index + word.size();
}
}
return best > index ? best : nextBoundary(text, index);
}

std::size_t DictionarySegmenter::previous(std::string_view text, std::size_t index) const
{
if (index == 0) {
return 0;
}
const std::size_t clamped = std::min(index, text.size());
std::size_t best = clamped;
for (const std::string& word : wordList) {
if (word.size() <= clamped
&& text.substr(clamped - word.size(), word.size()) == word
&& (best == clamped || word.size() > clamped - best)) {
best = clamped - word.size();
}
}
return best < clamped ? best : previousBoundary(text, clamped);
}

WordSegmenter DictionarySegmenter::callback() const
{
return [this](std::string_view text, std::size_t index, int direction) {
return direction > 0 ? next(text, index) : previous(text, index);
};
}

} // namespace Text
} // namespace Lotte
