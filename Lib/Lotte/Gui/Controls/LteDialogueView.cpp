#include <Lotte/Gui/Controls/LteDialogueView.hpp>
#include <Lotte/Text/LteRichText.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

std::vector<Text::TextRun> parseMmlRuns(std::string_view mml,
					const Text::MmlParser::ActionResolver& resolver,
					const Text::TextAttributes& baseAttrs)
{
	Text::RichTextProcessor processor(baseAttrs);
	Text::MmlParser parser(&processor);
	if (resolver) {
		parser.setActionResolver(resolver);
	}
	parser.parse(mml);
	processor.flush();
	return processor.getRuns();
}

std::string flattenRunsUtf8(const std::vector<Text::TextRun>& runs, std::size_t maxCodepoints)
{
	std::u32string out;
	std::size_t remaining = maxCodepoints;
	for (const Text::TextRun& run : runs) {
		if (remaining == 0) {
			break;
		}
		const std::size_t take = std::min(remaining, run.text.size());
		out.append(run.text.data(), take);
		remaining -= take;
	}
	return Text::encodeUtf8(out);
}

} // namespace

void LogView::setMaxEntries(std::size_t maxEntries)
{
	maxEntries_ = std::max<std::size_t>(1, maxEntries);
	if (entries_.size() > maxEntries_) {
		const std::size_t drop = entries_.size() - maxEntries_;
		entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(drop));
	}
	if (pinnedToBottom_) {
		scrollToBottom();
	} else {
		scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScrollOffset());
	}
}

void LogView::addEntry(LogEntry entry)
{
	entries_.push_back(std::move(entry));
	if (entries_.size() > maxEntries_) {
		entries_.erase(entries_.begin());
	}
	if (pinnedToBottom_) {
		scrollToBottom();
	}
}

void LogView::clearEntries() noexcept
{
	entries_.clear();
	scrollOffset_ = 0.0f;
	pinnedToBottom_ = true;
}

std::vector<const LogEntry*> LogView::visibleEntries() const
{
	std::vector<const LogEntry*> out;
	out.reserve(entries_.size());
	for (const LogEntry& entry : entries_) {
		if (isChannelEnabled(entry.channel)) {
			out.push_back(&entry);
		}
	}
	return out;
}

void LogView::setChannelEnabled(std::string_view channel, bool enabled)
{
	if (enabled) {
		disabledChannels_.erase(std::string(channel));
	} else {
		disabledChannels_.insert(std::string(channel));
	}
	if (pinnedToBottom_) {
		scrollToBottom();
	} else {
		scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScrollOffset());
	}
}

bool LogView::isChannelEnabled(std::string_view channel) const noexcept
{
	return disabledChannels_.find(std::string(channel)) == disabledChannels_.end();
}

void LogView::clearChannelFilter() noexcept
{
	disabledChannels_.clear();
	if (pinnedToBottom_) {
		scrollToBottom();
	}
}

float LogView::maxScrollOffset() const noexcept
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float viewH = std::max(0.0f, (br.y - tl.y) - style_.padding * 2.0f);
	std::size_t visCount = 0;
	for (const LogEntry& entry : entries_) {
		if (isChannelEnabled(entry.channel)) {
			++visCount;
		}
	}
	if (visCount == 0) {
		return 0.0f;
	}
	const float totalH = float(visCount) * style_.lineHeight
		+ float(visCount - 1) * style_.entryGap;
	return std::max(0.0f, totalH - viewH);
}

void LogView::scrollToBottom() noexcept
{
	scrollOffset_ = maxScrollOffset();
	pinnedToBottom_ = true;
}

void LogView::scrollBy(float deltaPixels) noexcept
{
	const float maxOff = maxScrollOffset();
	scrollOffset_ = std::clamp(scrollOffset_ + deltaPixels, 0.0f, maxOff);
	pinnedToBottom_ = (scrollOffset_ >= maxOff - 0.5f);
}

bool LogView::onWheel(float notches, const glm::fvec2&)
{
	if (!getFlag(WidgetStateFlag::Enabled) || std::abs(notches) <= 1e-6f) {
		return false;
	}
	scrollBy(-notches * style_.wheelStep);
	return true;
}

bool LogView::keyPress(const KeyEvent& event)
{
	if (!getFlag(WidgetStateFlag::Enabled) || !event.pressed) {
		return false;
	}
	const float page = std::max(style_.lineHeight,
		(bottomRight().y - topLeft().y) - style_.padding * 2.0f);
	switch (event.code) {
	case KeyCode::PageUp:   scrollBy(-page); return true;
	case KeyCode::PageDown: scrollBy(page); return true;
	case KeyCode::Home:     scrollBy(-maxScrollOffset()); return true;
	case KeyCode::End:      scrollToBottom(); return true;
	default:                return false;
	}
}

void LogView::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}
	SdfRect frame;
	frame.topLeft = tl;
	frame.bottomRight = br;
	frame.fillColour = style_.background;
	frame.borderWidth = 1.0f;
	frame.borderColour = style_.border;
	renderer.render(frame);

	if (!textPainter_) {
		return;
	}
	const float pad = std::max(0.0f, style_.padding);
	const bool clipped = renderer.supportsClipping();
	if (clipped) {
		renderer.pushClip(Gfx::PixelRect{
			tl.x + pad, tl.y + pad,
			std::max(0.0f, br.x - tl.x - pad * 2.0f),
			std::max(0.0f, br.y - tl.y - pad * 2.0f)
		});
	}

	const std::vector<const LogEntry*> vis = visibleEntries();
	float y = tl.y + pad - scrollOffset_;
	for (const LogEntry* entry : vis) {
		if (y + style_.lineHeight >= tl.y + pad && y <= br.y - pad) {
			Text::TextAttributes base;
			base.colour = entry->colour;
			base.size = 13.0f;
			const std::vector<Text::TextRun> runs =
				parseMmlRuns(entry->mmlText, actionResolver_, base);
			std::string line;
			if (showTimestamps_ && !entry->timestamp.empty()) {
				line += "[" + entry->timestamp + "] ";
			}
			line += flattenRunsUtf8(runs, std::size_t(-1));

			TextBlock block;
			block.text = std::move(line);
			block.attributes = base;
			block.topLeft = glm::fvec2(tl.x + pad, y);
			block.bottomRight = glm::fvec2(br.x - pad, y + style_.lineHeight);
			block.align = LabelAlign::Left;
			textPainter_(block, renderer);
		}
		y += style_.lineHeight + style_.entryGap;
	}

	if (clipped) {
		renderer.popClip();
	}
}

DialogueView::DialogueView()
{
	setFlag(true, WidgetStateFlag::Enabled);
}

void DialogueView::setSpeaker(std::string name, GuiTextureBinding portrait, TextureCoordDuo portraitUv)
{
	speakerName_ = std::move(name);
	portrait_ = portrait;
	portraitUv_ = portraitUv;
}

void DialogueView::reparseBody()
{
	Text::TextAttributes base;
	base.colour = style_.bodyColour;
	base.size = 14.0f;
	parsedRuns_ = parseMmlRuns(bodyMml_, actionResolver_, base);
	totalCodepoints_ = 0;
	for (const Text::TextRun& run : parsedRuns_) {
		totalCodepoints_ += run.text.size();
	}
}

void DialogueView::setBodyMml(std::string mmlText, bool startTypewriter)
{
	bodyMml_ = std::move(mmlText);
	reparseBody();
	revealAccumulator_ = 0.0f;
	if (!startTypewriter || typewriterSpeed_ <= 0.0f) {
		revealedCodepoints_ = totalCodepoints_;
		revealCompletedEmitted_ = true;
	} else {
		revealedCodepoints_ = 0;
		revealCompletedEmitted_ = (totalCodepoints_ == 0);
	}
}

void DialogueView::setActionResolver(Text::MmlParser::ActionResolver resolver)
{
	actionResolver_ = std::move(resolver);
	reparseBody();
}

void DialogueView::setReplies(std::vector<DialogueReply> replies)
{
	replies_ = std::move(replies);
	hoveredReplyIndex_ = -1;
	selectedReplyIndex_ = -1;
	for (std::size_t i = 0; i < replies_.size(); ++i) {
		if (replies_[i].enabled) {
			selectedReplyIndex_ = static_cast<int>(i);
			break;
		}
	}
}

void DialogueView::setTypewriterSpeed(float charsPerSecond) noexcept
{
	typewriterSpeed_ = std::max(0.0f, charsPerSecond);
	if (typewriterSpeed_ <= 0.0f) {
		skipTypewriter();
	}
}

bool DialogueView::isRevealComplete() const noexcept
{
	return revealedCodepoints_ >= totalCodepoints_;
}

void DialogueView::skipTypewriter()
{
	revealedCodepoints_ = totalCodepoints_;
	revealAccumulator_ = 0.0f;
	if (!revealCompletedEmitted_) {
		revealCompletedEmitted_ = true;
		typewriterCompleted.emit();
	}
}

std::string DialogueView::revealedPlainText() const
{
	return flattenRunsUtf8(parsedRuns_, revealedCodepoints_);
}

void DialogueView::timedUpdate(float deltaSeconds)
{
	if (isRevealComplete() || typewriterSpeed_ <= 0.0f || deltaSeconds <= 0.0f) {
		return;
	}
	revealAccumulator_ += typewriterSpeed_ * deltaSeconds;
	const std::size_t advanceChars = static_cast<std::size_t>(std::floor(revealAccumulator_));
	if (advanceChars > 0) {
		revealAccumulator_ -= float(advanceChars);
		revealedCodepoints_ = std::min(totalCodepoints_, revealedCodepoints_ + advanceChars);
		if (isRevealComplete() && !revealCompletedEmitted_) {
			revealCompletedEmitted_ = true;
			typewriterCompleted.emit();
		}
	}
}

int DialogueView::replyIndexAtPoint(const glm::fvec2& point) const noexcept
{
	if (replies_.empty()) {
		return -1;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float pad = std::max(0.0f, style_.padding);
	const float totalRepliesH = float(replies_.size()) * style_.replyRowHeight
		+ float(replies_.size() - 1) * style_.replyGap;
	float y = br.y - pad - totalRepliesH;
	if (point.x < tl.x + pad || point.x > br.x - pad) {
		return -1;
	}
	for (std::size_t i = 0; i < replies_.size(); ++i) {
		if (point.y >= y && point.y <= y + style_.replyRowHeight) {
			return static_cast<int>(i);
		}
		y += style_.replyRowHeight + style_.replyGap;
	}
	return -1;
}

bool DialogueView::stepReplySelection(int delta)
{
	if (replies_.empty() || delta == 0) {
		return false;
	}
	const int count = static_cast<int>(replies_.size());
	int start = selectedReplyIndex_;
	if (start < 0 || start >= count) {
		start = delta > 0 ? -1 : 0;
	}
	for (int step = 1; step <= count; ++step) {
		const int idx = ((start + (delta > 0 ? step : -step)) % count + count) % count;
		if (replies_[static_cast<std::size_t>(idx)].enabled) {
			selectedReplyIndex_ = idx;
			return true;
		}
	}
	return false;
}

bool DialogueView::selectReply(std::size_t index)
{
	if (index >= replies_.size() || !replies_[index].enabled) {
		return false;
	}
	replies_[index].visited = true;
	selectedReplyIndex_ = static_cast<int>(index);
	const DialogueReply copy = replies_[index];
	replySelected.emit(index, copy);
	return true;
}

bool DialogueView::onClick(const glm::fvec2& offset, std::uint8_t button,
			   std::uint8_t state, std::uint8_t clicks)
{
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled) || button != 1 || state == 0) {
		return false;
	}
	const int idx = replyIndexAtPoint(offset);
	if (idx >= 0) {
		return selectReply(static_cast<std::size_t>(idx));
	}
	if (!isRevealComplete()) {
		skipTypewriter();
		return true;
	}
	return contains(offset);
}

void DialogueView::onPointerMove(const glm::fvec2& offset)
{
	hoveredReplyIndex_ = replyIndexAtPoint(offset);
}

bool DialogueView::keyPress(const KeyEvent& event)
{
	if (!getFlag(WidgetStateFlag::Enabled) || !event.pressed) {
		return false;
	}
	if (event.character >= '1' && event.character <= '9') {
		const std::size_t idx = static_cast<std::size_t>(event.character - '1');
		return selectReply(idx);
	}
	switch (event.code) {
	case KeyCode::Up:    return stepReplySelection(-1);
	case KeyCode::Down:  return stepReplySelection(1);
	case KeyCode::Enter:
	case KeyCode::Space:
		if (!isRevealComplete()) {
			skipTypewriter();
			return true;
		}
		if (selectedReplyIndex_ >= 0) {
			return selectReply(static_cast<std::size_t>(selectedReplyIndex_));
		}
		return false;
	default:
		return false;
	}
}

void DialogueView::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}
	SdfRect frame;
	frame.topLeft = tl;
	frame.bottomRight = br;
	frame.fillColour = style_.background;
	frame.borderWidth = 1.5f;
	frame.borderColour = style_.border;
	renderer.render(frame);

	const float pad = std::max(0.0f, style_.padding);
	float textLeft = tl.x + pad;
	if (portrait_.texture != 0 && style_.portraitSize > 0.0f) {
		const float ps = style_.portraitSize;
		ColouredTexturedQuad port;
		port.topLeft = glm::fvec2(tl.x + pad, tl.y + pad);
		port.bottomRight = port.topLeft + glm::fvec2(ps);
		port.uv[0] = portraitUv_.first;
		port.uv[1] = portraitUv_.second;
		port.binding = portrait_;
		renderer.render(port);
		textLeft += ps + pad;
	}

	const float totalRepliesH = replies_.empty() ? 0.0f
		: (float(replies_.size()) * style_.replyRowHeight
		   + float(replies_.size() - 1) * style_.replyGap);
	const float bodyBottom = br.y - pad - (replies_.empty() ? 0.0f : (totalRepliesH + pad));

	if (textPainter_) {
		float y = tl.y + pad;
		if (!speakerName_.empty()) {
			TextBlock speaker;
			speaker.text = speakerName_;
			speaker.attributes.colour = style_.speakerColour;
			speaker.attributes.size = 16.0f;
			speaker.attributes.bold = true;
			speaker.topLeft = glm::fvec2(textLeft, y);
			speaker.bottomRight = glm::fvec2(br.x - pad, y + 22.0f);
			speaker.align = LabelAlign::Left;
			textPainter_(speaker, renderer);
			y += 24.0f;
		}
		if (bodyBottom > y) {
			TextBlock body;
			body.text = revealedPlainText();
			body.attributes.colour = style_.bodyColour;
			body.attributes.size = 14.0f;
			body.topLeft = glm::fvec2(textLeft, y);
			body.bottomRight = glm::fvec2(br.x - pad, bodyBottom);
			body.align = LabelAlign::Left;
			textPainter_(body, renderer);
		}
	}

	if (!replies_.empty()) {
		float y = br.y - pad - totalRepliesH;
		for (std::size_t i = 0; i < replies_.size(); ++i) {
			const DialogueReply& reply = replies_[i];
			const bool hovered = (static_cast<int>(i) == hoveredReplyIndex_);
			const bool selected = (static_cast<int>(i) == selectedReplyIndex_);
			if (hovered || selected) {
				ColouredQuad bg;
				bg.topLeft = glm::fvec2(tl.x + pad, y);
				bg.bottomRight = glm::fvec2(br.x - pad, y + style_.replyRowHeight);
				bg.colour = hovered ? style_.replyHoverColour : style_.replySelectedColour;
				renderer.render(bg);
			}
			if (textPainter_) {
				TextBlock row;
				row.text = std::to_string(i + 1) + ". " + reply.text;
				row.attributes.size = 13.5f;
				if (!reply.enabled) {
					row.attributes.colour = style_.replyDisabledColour;
				} else if (reply.visited) {
					row.attributes.colour = style_.replyVisitedColour;
				} else {
					row.attributes.colour = style_.replyColour;
				}
				row.topLeft = glm::fvec2(tl.x + pad + 6.0f, y);
				row.bottomRight = glm::fvec2(br.x - pad - 6.0f, y + style_.replyRowHeight);
				row.align = LabelAlign::Left;
				textPainter_(row, renderer);
			}
			y += style_.replyRowHeight + style_.replyGap;
		}
	}
}

} // namespace Gui
} // namespace Lotte
