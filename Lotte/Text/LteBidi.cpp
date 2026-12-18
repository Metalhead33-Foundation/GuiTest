#include "LteBidi.hpp"
#include <algorithm>

namespace Lotte {
namespace Text {

namespace {

bool isHebrewOrArabic(char32_t cp) noexcept
{
	return (cp >= 0x0590u && cp <= 0x05ffu) || (cp >= 0x0600u && cp <= 0x06ffu)
		|| (cp >= 0x0700u && cp <= 0x074fu) || (cp >= 0x0750u && cp <= 0x077fu)
		|| (cp >= 0x0780u && cp <= 0x07bfu) || (cp >= 0x08a0u && cp <= 0x08ffu)
		|| (cp >= 0xfb1du && cp <= 0xfdffu) || (cp >= 0xfe70u && cp <= 0xfeffu);
}

bool isArabicLetter(char32_t cp) noexcept
{
	return cp >= 0x0620u && cp <= 0x064au;
}

bool isStrongLeft(char32_t cp) noexcept
{
	return (cp >= U'A' && cp <= U'Z') || (cp >= U'a' && cp <= U'z')
		|| (cp >= 0x00c0u && cp <= 0x02afu && !isHebrewOrArabic(cp))
		|| (cp >= 0x0370u && cp <= 0x052fu);
}

bool isParagraphSeparator(char32_t cp) noexcept
{
	return cp == U'\n' || cp == U'\r' || cp == U'\u2029' || cp == U'\x0b' || cp == U'\x0c';
}

bool isWhitespace(char32_t cp) noexcept
{
	return cp == U' ' || cp == U'\t' || (cp >= 0x2000u && cp <= 0x200au) || cp == 0x00a0u
		|| cp == 0x3000u;
}

bool isNumber(char32_t cp) noexcept
{
	return cp >= U'0' && cp <= U'9';
}

bool isArabicNumber(char32_t cp) noexcept
{
	return cp >= 0x0660u && cp <= 0x0669u;
}

bool isFormattingControl(char32_t cp) noexcept
{
	return cp == 0x200eu || cp == 0x200fu || cp == 0x202au || cp == 0x202bu || cp == 0x202cu
		|| cp == 0x202du || cp == 0x202eu || cp == 0x2066u || cp == 0x2067u || cp == 0x2068u
		|| cp == 0x2069u;
}

std::uint8_t baseLevelFor(std::u32string_view text, TextDirection base) noexcept
{
	if (base == TextDirection::LeftToRight) return 0;
	if (base == TextDirection::RightToLeft) return 1;
	for (const char32_t cp : text) {
		const BidiClass cls = bidiClassOf(cp);
		if (cls == BidiClass::R || cls == BidiClass::AL) return 1;
		if (cls == BidiClass::L) return 0;
	}
	return 0;
}

} // namespace

BidiClass bidiClassOf(char32_t cp) noexcept
{
	if (isParagraphSeparator(cp)) return BidiClass::B;
	if (isFormattingControl(cp)) return BidiClass::BN;
	if (isHebrewOrArabic(cp)) return isArabicLetter(cp) ? BidiClass::AL : BidiClass::R;
	if (isArabicNumber(cp)) return BidiClass::AN;
	if (isNumber(cp)) return BidiClass::EN;
	if (isStrongLeft(cp)) return BidiClass::L;
	if (isWhitespace(cp)) return BidiClass::WS;
	if (cp == U',' || cp == U':' || cp == U'/' || cp == U'.') return BidiClass::CS;
	if (cp == U'+' || cp == U'-') return BidiClass::ES;
	if (cp == U'%' || cp == U'$' || cp == U'#' || cp == U'@') return BidiClass::ET;
	if (cp >= 0x0300u && cp <= 0x036fu) return BidiClass::NSM;
	return BidiClass::ON;
}

std::vector<std::uint8_t> resolveBidiLevels(std::u32string_view text, TextDirection base)
{
	std::vector<std::uint8_t> levels(text.size(), 0);
	std::size_t paragraphBegin = 0;
	while (paragraphBegin < text.size()) {
		std::size_t paragraphEnd = paragraphBegin;
		while (paragraphEnd < text.size() && !isParagraphSeparator(text[paragraphEnd])) {
			++paragraphEnd;
		}
		const std::uint8_t baseLevel = baseLevelFor(
			text.substr(paragraphBegin, paragraphEnd - paragraphBegin), base);
		for (std::size_t i = paragraphBegin; i < paragraphEnd; ++i) {
			levels[i] = baseLevel;
		}
		for (std::size_t i = paragraphBegin; i < paragraphEnd; ++i) {
			const BidiClass cls = bidiClassOf(text[i]);
			if (cls == BidiClass::R || cls == BidiClass::AL) {
				levels[i] = static_cast<std::uint8_t>(baseLevel | 1u);
			} else if (cls == BidiClass::L) {
				// A Latin run inside an RTL paragraph is embedded at level 2, so the
				// level-1 reversal moves the whole run without reversing its letters.
				levels[i] = static_cast<std::uint8_t>((baseLevel & 1u) ? baseLevel + 1u : baseLevel);
			} else if (cls == BidiClass::EN || cls == BidiClass::AN) {
				levels[i] = static_cast<std::uint8_t>((baseLevel & 1u) ? baseLevel + 2u : baseLevel);
			}
		}
		std::size_t index = paragraphBegin;
		while (index < paragraphEnd) {
			const BidiClass cls = bidiClassOf(text[index]);
			if (cls != BidiClass::ON && cls != BidiClass::WS && cls != BidiClass::CS
				&& cls != BidiClass::ES && cls != BidiClass::ET) {
				++index;
				continue;
			}
			const std::size_t begin = index;
			while (index < paragraphEnd) {
				const BidiClass current = bidiClassOf(text[index]);
				if (current != BidiClass::ON && current != BidiClass::WS
					&& current != BidiClass::CS && current != BidiClass::ES
					&& current != BidiClass::ET) {
					break;
				}
				++index;
			}
			const bool hasLeft = begin > paragraphBegin;
			const bool hasRight = index < paragraphEnd;
			if (hasLeft && hasRight) {
				const BidiClass left = bidiClassOf(text[begin - 1]);
				const BidiClass right = bidiClassOf(text[index]);
				const bool leftRtl = left == BidiClass::R || left == BidiClass::AL;
				const bool rightRtl = right == BidiClass::R || right == BidiClass::AL;
				const bool leftLtr = left == BidiClass::L || left == BidiClass::EN
					|| left == BidiClass::AN;
				const bool rightLtr = right == BidiClass::L || right == BidiClass::EN
					|| right == BidiClass::AN;
				if ((leftRtl && rightRtl) || (leftLtr && rightLtr)) {
					const std::uint8_t resolved = levels[begin - 1];
					for (std::size_t j = begin; j < index; ++j) levels[j] = resolved;
					continue;
				}
			}
			for (std::size_t j = begin; j < index; ++j) levels[j] = baseLevel;
		}
		if (paragraphEnd < text.size()) {
			levels[paragraphEnd] = baseLevel;
			++paragraphEnd;
		}
		paragraphBegin = paragraphEnd;
	}
	return levels;
}

std::vector<std::size_t> visualBidiOrder(std::u32string_view text, TextDirection base)
{
	const std::vector<std::uint8_t> levels = resolveBidiLevels(text, base);
	std::vector<std::size_t> order(text.size());
	for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
	std::size_t paragraphBegin = 0;
	while (paragraphBegin < order.size()) {
		std::size_t paragraphEnd = paragraphBegin;
		while (paragraphEnd < order.size() && !isParagraphSeparator(text[paragraphEnd])) {
			++paragraphEnd;
		}
		std::uint8_t maxLevel = 0;
		for (std::size_t i = paragraphBegin; i < paragraphEnd; ++i)
			maxLevel = std::max(maxLevel, levels[i]);
		for (std::uint8_t level = maxLevel; level > 0; --level) {
			std::size_t i = paragraphBegin;
			while (i < paragraphEnd) {
				if (levels[order[i]] < level) {
					++i;
					continue;
				}
				std::size_t j = i;
				while (j < paragraphEnd && levels[order[j]] >= level) ++j;
				std::reverse(order.begin() + static_cast<std::ptrdiff_t>(i),
					     order.begin() + static_cast<std::ptrdiff_t>(j));
				i = j;
			}
		}
		// Paragraph separators stay at their logical position; L2 never moves them.
		if (paragraphEnd < order.size()) {
			order[paragraphEnd] = paragraphEnd;
			++paragraphEnd;
		}
		paragraphBegin = paragraphEnd;
	}
	return order;
}

std::vector<BidiVisualRun> resolveBidiRuns(std::u32string_view text, TextDirection base)
{
	std::vector<BidiVisualRun> runs;
	const std::vector<std::uint8_t> levels = resolveBidiLevels(text, base);
	const std::vector<std::size_t> order = visualBidiOrder(text, base);
	std::size_t index = 0;
	while (index < order.size()) {
		const std::size_t logical = order[index];
		const std::uint8_t level = levels[logical];
		std::size_t end = index + 1;
		while (end < order.size() && levels[order[end]] == level
		       && (order[end] == order[end - 1] + 1 || order[end] + 1 == order[end - 1])) {
			++end;
		}
		const std::size_t lastLogical = order[end - 1];
		BidiVisualRun run;
		run.begin = std::min(logical, lastLogical);
		run.end = std::max(logical, lastLogical) + 1;
		run.level = level;
		runs.push_back(run);
		index = end;
	}
	return runs;
}

std::u32string visualBidiText(std::u32string_view text, TextDirection base)
{
	const std::vector<std::size_t> order = visualBidiOrder(text, base);
	std::u32string result;
	result.reserve(text.size());
	for (const std::size_t index : order) result.push_back(text[index]);
	return result;
}

bool containsRightToLeft(std::u32string_view text) noexcept
{
	for (const char32_t cp : text) {
		const BidiClass cls = bidiClassOf(cp);
		if (cls == BidiClass::R || cls == BidiClass::AL) return true;
	}
	return false;
}

} // namespace Text
} // namespace Lotte

