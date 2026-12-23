#include <Lotte/Text/LteRichText.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Lotte/Text/LteMml.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Lotte {
namespace Text {

void RichTextDocument::mergeAdjacent()
{
	TextRunList merged;
	for (TextRun& run : runList) {
		if (run.text.empty())
			continue;
		if (!merged.empty() && merged.back().attributes == run.attributes)
			merged.back().text += run.text;
		else
			merged.push_back(std::move(run));
	}
	runList = std::move(merged);
}

void RichTextDocument::setRuns(TextRunList runs)
{
	runList = std::move(runs);
	mergeAdjacent();
}

void RichTextDocument::clear()
{
	runList.clear();
}

std::string RichTextDocument::plainText() const
{
	std::string text;
	for (const TextRun& run : runList)
		text += encodeUtf8(run.text);
	return text;
}

void RichTextDocument::append(std::u32string text, const TextAttributes& attributes)
{
	if (text.empty())
		return;
	runList.push_back(TextRun { std::move(text), attributes });
	mergeAdjacent();
}

bool RichTextDocument::insertAt(std::size_t byteOffset, std::u32string text,
		const TextAttributes& attributes)
{
	const std::string plain = plainText();
	byteOffset = std::min(byteOffset, plain.size());
	TextRunList result;
	std::size_t cursor = 0;
	bool inserted = false;
	for (const TextRun& run : runList) {
		const std::string utf8 = encodeUtf8(run.text);
		const std::size_t start = cursor;
		const std::size_t end = cursor + utf8.size();
		if (!inserted && byteOffset <= end) {
			std::size_t local = byteOffset > start ? byteOffset - start : 0;
			local = std::min(local, utf8.size());
			while (local > 0 && local < utf8.size()
				&& (static_cast<unsigned char>(utf8[local]) & 0xC0u) == 0x80u)
				++local;
			const std::string left = utf8.substr(0, local);
			const std::string right = utf8.substr(local);
			if (!left.empty())
				result.push_back(TextRun { decodeUtf8(left), run.attributes });
			if (!text.empty())
				result.push_back(TextRun { text, attributes });
			if (!right.empty())
				result.push_back(TextRun { decodeUtf8(right), run.attributes });
			inserted = true;
		} else {
			result.push_back(run);
		}
		cursor = end;
	}
	if (!inserted && !text.empty())
		result.push_back(TextRun { std::move(text), attributes });
	runList = std::move(result);
	mergeAdjacent();
	return true;
}

bool RichTextDocument::eraseRange(std::size_t byteOffset, std::size_t byteLength)
{
	const std::string plain = plainText();
	std::size_t eraseBegin = std::min(byteOffset, plain.size());
	const std::size_t eraseEnd = std::min(eraseBegin + byteLength, plain.size());
	if (eraseBegin >= eraseEnd)
		return false;
	while (eraseBegin > 0 && eraseBegin < plain.size()
		&& (static_cast<unsigned char>(plain[eraseBegin]) & 0xC0u) == 0x80u)
		++eraseBegin;
	TextRunList result;
	std::size_t cursor = 0;
	for (const TextRun& run : runList) {
		const std::string utf8 = encodeUtf8(run.text);
		const std::size_t start = cursor;
		const std::size_t end = cursor + utf8.size();
		cursor = end;
		if (end <= eraseBegin || start >= eraseEnd) {
			result.push_back(run);
			continue;
		}
		std::size_t keepLeft = 0;
		if (eraseBegin > start)
			keepLeft = eraseBegin - start;
		std::size_t keepRightStart = utf8.size();
		if (eraseEnd < end)
			keepRightStart = eraseEnd - start;
		if (keepLeft > 0)
			result.push_back(TextRun { decodeUtf8(utf8.substr(0, keepLeft)), run.attributes });
		if (keepRightStart < utf8.size())
			result.push_back(TextRun { decodeUtf8(utf8.substr(keepRightStart)), run.attributes });
	}
	runList = std::move(result);
	mergeAdjacent();
	return true;
}

void RichTextDocument::setMml(std::string_view mml)
{
	RichTextProcessor processor;
	MmlParser parser(&processor);
	parser.parse(mml);
	processor.flush();
	runList = processor.getRuns();
	mergeAdjacent();
}

std::string RichTextDocument::toMml() const
{
	std::string out;
	for (const TextRun& run : runList) {
		const TextAttributes& attributes = run.attributes;
		std::string open;
		std::string close;
		if (attributes.bold || fontWeightIsBold(attributes.effectiveWeight())) {
			open += "[b]";
			close = "[/b]" + close;
		}
		if (attributes.italic) {
			open += "[i]";
			close = "[/i]" + close;
		}
		if (attributes.underline) {
			open += "[u]";
			close = "[/u]" + close;
		}
		if (attributes.size != 16.0f) {
			char buffer[32] {};
			std::snprintf(buffer, sizeof(buffer), "[size=%.0f]", attributes.size);
			open += buffer;
			close = "[/size]" + close;
		}
		const glm::fvec4& colour = attributes.colour;
		if (colour.r != 0.0f || colour.g != 0.0f || colour.b != 0.0f || colour.a != 1.0f) {
			const auto component = [](float value) {
				return static_cast<unsigned>(Elv::Util::toUnorm8(value));
			};
			char buffer[40] {};
			std::snprintf(buffer, sizeof(buffer), "[color=#%02x%02x%02x%02x]", component(colour.r),
				component(colour.g), component(colour.b), component(colour.a));
			open += buffer;
			close = "[/color]" + close;
		}
		out += open;
		out += encodeUtf8(run.text);
		out += close;
	}
	return out;
}

} // namespace Text
} // namespace Lotte
