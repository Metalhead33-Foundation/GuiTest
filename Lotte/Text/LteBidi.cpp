#include "LteBidi.hpp"
#include <SheenBidi/SheenBidi.h>
#include <algorithm>
#include <numeric>
#include <utility>

namespace Lotte {
namespace Text {

namespace {

/** @brief Wraps a UTF-32 string in the sequence SheenBidi consumes. */
SBCodepointSequence makeSequence(std::u32string_view text) noexcept
{
	static_assert(sizeof(char32_t) == sizeof(SBCodepoint));
	SBCodepointSequence sequence;
	sequence.stringEncoding = SBStringEncodingUTF32;
	sequence.stringBuffer = text.data();
	sequence.stringLength = static_cast<SBUInteger>(text.size());
	return sequence;
}

/** @brief Maps a Lotte paragraph direction to the SheenBidi base level. */
SBLevel baseLevelFor(TextDirection base) noexcept
{
	switch (base) {
	case TextDirection::LeftToRight:
		return 0;
	case TextDirection::RightToLeft:
		return 1;
	case TextDirection::Auto:
	default:
		// SBLevelDefaultLTR still applies P2-P3 when the paragraph has a strong
		// character, and falls back to 0 for a neutral-only paragraph.
		return SBLevelDefaultLTR;
	}
}

/** @brief Maps a SheenBidi bidirectional type to Lotte's simpler class enum. */
BidiClass classFromType(SBBidiType type) noexcept
{
switch (type) {
case SBBidiTypeL:  return BidiClass::L;
case SBBidiTypeR:  return BidiClass::R;
case SBBidiTypeAL: return BidiClass::AL;
case SBBidiTypeEN: return BidiClass::EN;
case SBBidiTypeAN: return BidiClass::AN;
case SBBidiTypeWS: return BidiClass::WS;
case SBBidiTypeS:  return BidiClass::S;
case SBBidiTypeB:  return BidiClass::B;
case SBBidiTypeCS: return BidiClass::CS;
case SBBidiTypeES: return BidiClass::ES;
case SBBidiTypeET: return BidiClass::ET;
case SBBidiTypeNSM: return BidiClass::NSM;
case SBBidiTypeON: return BidiClass::ON;
default:           return BidiClass::BN;
}
}

} // namespace

BidiClass bidiClassOf(char32_t cp) noexcept
{
const auto value = static_cast<std::uint32_t>(cp);
if (value > SBCodepointMax) {
return BidiClass::ON;
}
return classFromType(SBCodepointGetBidiType(static_cast<SBCodepoint>(value)));
}

std::vector<std::uint8_t> resolveBidiLevels(std::u32string_view text, TextDirection base)
{
std::vector<std::uint8_t> levels(text.size(), 0);
if (text.empty()) {
return levels;
}
const SBCodepointSequence sequence = makeSequence(text);
SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
if (algorithm == nullptr) {
return levels;
}
const SBLevel baseLevel = baseLevelFor(base);
const SBUInteger total = static_cast<SBUInteger>(text.size());
SBUInteger offset = 0;
while (offset < total) {
SBUInteger actualLength = 0;
SBUInteger separatorLength = 0;
SBAlgorithmGetParagraphBoundary(algorithm, offset, total - offset,
&actualLength, &separatorLength);
if (actualLength == 0) {
break;
}
SBParagraphRef paragraph = SBAlgorithmCreateParagraph(algorithm, offset, actualLength, baseLevel);
if (paragraph != nullptr) {
const SBLevel* paragraphLevels = SBParagraphGetLevelsPtr(paragraph);
const SBUInteger paragraphLength = SBParagraphGetLength(paragraph);
for (SBUInteger i = 0; i < paragraphLength && offset + i < total; ++i) {
levels[offset + i] = paragraphLevels[i];
}
SBParagraphRelease(paragraph);
}
offset += actualLength;
}
SBAlgorithmRelease(algorithm);
return levels;
}

std::vector<std::size_t> visualBidiOrder(std::u32string_view text, TextDirection base)
{
std::vector<std::size_t> order(text.size());
std::iota(order.begin(), order.end(), std::size_t(0));
if (text.empty()) {
return order;
}
const SBCodepointSequence sequence = makeSequence(text);
SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
if (algorithm == nullptr) {
return order;
}
const SBLevel baseLevel = baseLevelFor(base);
const SBUInteger total = static_cast<SBUInteger>(text.size());
SBUInteger offset = 0;
std::size_t write = 0;
while (offset < total) {
SBUInteger actualLength = 0;
SBUInteger separatorLength = 0;
SBAlgorithmGetParagraphBoundary(algorithm, offset, total - offset,
&actualLength, &separatorLength);
if (actualLength == 0) {
break;
}
SBParagraphRef paragraph = SBAlgorithmCreateParagraph(algorithm, offset, actualLength, baseLevel);
if (paragraph != nullptr) {
SBLineRef line = SBParagraphCreateLine(paragraph, offset, actualLength);
if (line != nullptr) {
const SBUInteger runCount = SBLineGetRunCount(line);
const SBRun* runs = SBLineGetRunsPtr(line);
for (SBUInteger r = 0; r < runCount; ++r) {
const SBRun& run = runs[r];
for (SBUInteger i = 0; i < run.length; ++i) {
const std::size_t index = (run.level & 1u) != 0u
? static_cast<std::size_t>(run.offset + run.length - 1 - i)
: static_cast<std::size_t>(run.offset + i);
if (write < order.size()) {
order[write++] = index;
}
}
}
SBLineRelease(line);
}
SBParagraphRelease(paragraph);
}
offset += actualLength;
}
SBAlgorithmRelease(algorithm);
return order;
}

std::vector<BidiVisualRun> resolveBidiRuns(std::u32string_view text, TextDirection base)
{
std::vector<BidiVisualRun> runs;
if (text.empty()) {
return runs;
}
const SBCodepointSequence sequence = makeSequence(text);
SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
if (algorithm == nullptr) {
return runs;
}
const SBLevel baseLevel = baseLevelFor(base);
const SBUInteger total = static_cast<SBUInteger>(text.size());
SBUInteger offset = 0;
while (offset < total) {
SBUInteger actualLength = 0;
SBUInteger separatorLength = 0;
SBAlgorithmGetParagraphBoundary(algorithm, offset, total - offset,
&actualLength, &separatorLength);
if (actualLength == 0) {
break;
}
SBParagraphRef paragraph = SBAlgorithmCreateParagraph(algorithm, offset, actualLength, baseLevel);
if (paragraph != nullptr) {
SBLineRef line = SBParagraphCreateLine(paragraph, offset, actualLength);
if (line != nullptr) {
const SBUInteger runCount = SBLineGetRunCount(line);
const SBRun* lineRuns = SBLineGetRunsPtr(line);
for (SBUInteger r = 0; r < runCount; ++r) {
BidiVisualRun run;
run.begin = static_cast<std::size_t>(lineRuns[r].offset);
run.end = static_cast<std::size_t>(lineRuns[r].offset + lineRuns[r].length);
run.level = lineRuns[r].level;
runs.push_back(run);
}
SBLineRelease(line);
}
SBParagraphRelease(paragraph);
}
offset += actualLength;
}
SBAlgorithmRelease(algorithm);
return runs;
}

std::u32string visualBidiText(std::u32string_view text, TextDirection base)
{
const std::vector<std::size_t> order = visualBidiOrder(text, base);
std::u32string result;
result.reserve(text.size());
for (const std::size_t index : order) {
result.push_back(text[index]);
}
return result;
}

bool containsRightToLeft(std::u32string_view text) noexcept
{
for (const char32_t cp : text) {
const auto value = static_cast<std::uint32_t>(cp);
if (value > SBCodepointMax) {
continue;
}
const SBBidiType type = SBCodepointGetBidiType(static_cast<SBCodepoint>(value));
if (type == SBBidiTypeR || type == SBBidiTypeAL) {
return true;
}
}
return false;
}

} // namespace Text
} // namespace Lotte
