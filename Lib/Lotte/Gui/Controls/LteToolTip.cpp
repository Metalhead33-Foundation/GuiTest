#include "Lotte/Gui/Controls/LteToolTip.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <Lotte/Text/LteRichText.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <cmath>
#include <optional>

namespace Lotte {
namespace Gui {

namespace {

/** @brief The caption style: the tooltip element's own, then the tooltip role, then the fallback. */
Text::TextAttributes captionAttributes(const Theme* theme, const ToolTipStyle& style)
{
	Text::TextAttributes attributes;
	attributes.colour = style.text;
	if (theme != nullptr) {
		const WidgetState state = static_cast<WidgetState>(WidgetStateFlag::Enabled);
		if (const std::optional<Text::TextAttributes> element =
				theme->elementTextStyle(ThemeElement::ToolTip, state)) {
			return *element;
		}
		if (const std::optional<Text::TextAttributes> role =
				theme->textStyle(ThemeTextRole::ToolTip, state)) {
			return *role;
		}
	}
	return attributes;
}

/** @brief The title line uses the caption face, but bold and in its own colour. */
Text::TextAttributes titleAttributes(const Theme* theme, const ToolTipStyle& style)
{
	Text::TextAttributes attributes = captionAttributes(theme, style);
	attributes.colour = style.titleText;
	attributes.bold = true;
	return attributes;
}

/**
 * @brief Wraps @p text to @p maximumWidth pixels, breaking at spaces and then inside a word.
 * @param text Source, UTF-8; explicit newlines start a new paragraph.
 * @param measurer The host's text measurer; empty means "cannot wrap".
 * @param attributes Style the text will be drawn with.
 * @param maximumWidth Content width in pixels; zero disables wrapping.
 * @return Text with `\n` at every break, or the input when it cannot be wrapped.
 */
std::string wrapText(const std::string& text, const TextMeasurer& measurer,
					 const Text::TextAttributes& attributes, float maximumWidth)
{
	if (!measurer || maximumWidth <= 0.0f) {
		return text;
	}
	const auto fits = [&](const std::string& line) {
		return measurer(line, attributes).x <= maximumWidth + 0.5f;
	};
	std::string result;
	const auto appendBrokenWord = [&](const std::string& word) {
		std::string piece;
		for (char32_t codepoint : Lotte::Text::decodeUtf8(word)) {
			const std::string encoded = Lotte::Text::encodeUtf8(std::u32string(1, codepoint));
			if (!piece.empty() && !fits(piece + encoded)) {
				result += piece;
				result += '\n';
				piece.clear();
			}
			piece += encoded;
		}
		return piece;
	};
	std::size_t paragraphStart = 0;
	while (paragraphStart <= text.size()) {
		const std::size_t newline = text.find('\n', paragraphStart);
		const std::string paragraph = text.substr(paragraphStart,
			newline == std::string::npos ? std::string::npos : newline - paragraphStart);
		std::string line;
		std::size_t wordStart = 0;
		while (wordStart <= paragraph.size()) {
			const std::size_t space = paragraph.find(' ', wordStart);
			const std::string word = paragraph.substr(wordStart,
				space == std::string::npos ? std::string::npos : space - wordStart);
			if (!word.empty()) {
				const std::string candidate = line.empty() ? word : line + " " + word;
				if (fits(candidate)) {
					line = candidate;
				} else if (line.empty()) {
					line = appendBrokenWord(word);
				} else {
					result += line;
					result += '\n';
					line.clear();
					line = fits(word) ? word : appendBrokenWord(word);
				}
			}
			if (space == std::string::npos) {
				break;
			}
			wordStart = space + 1;
		}
		result += line;
		if (newline == std::string::npos) {
			break;
		}
		result += '\n';
		paragraphStart = newline + 1;
	}
	return result;
}

} // namespace

ToolTip::ToolTip()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

void ToolTip::setBounds(const glm::fvec2& topLeft, const glm::fvec2& bottomRight)
{
	boundPair[0] = glm::min(topLeft, bottomRight);
	boundPair[1] = glm::max(topLeft, bottomRight);
}

void ToolTip::hover(Widget* widget)
{
	if (widget == suppressedTarget) {
		// The hint for this widget already auto-popped; it stays away until the pointer leaves.
		return;
	}
	suppressedTarget = nullptr;
	if (widget == hoverTarget) {
		return;
	}
	if (phase != Phase::Idle) {
		hideInternal();
	}
	hoverTarget = widget;
	waitElapsed = 0.0f;
	if (widget == nullptr
		|| (!widget->hasError() && widget->toolTip().empty() && widget->toolTipTitle().empty())) {
		hoverTarget = nullptr;
		phase = Phase::Idle;
		return;
	}
	// Coming back to the same widget quickly earns the short reshow delay; a new widget waits the
	// full initial delay. Both are per-widget when the widget says so.
	const float reshow = widget->toolTipReshowDelay() >= 0.0f
		? widget->toolTipReshowDelay() : style.reshowDelay;
	const float initial = widget->toolTipInitialDelay() >= 0.0f
		? widget->toolTipInitialDelay() : style.initialDelay;
	waitLimit = (widget == lastTarget && cooling <= reshow) ? reshow : initial;
	phase = Phase::Waiting;
}

void ToolTip::tick(float deltaSeconds)
{
	if (deltaSeconds < 0.0f) {
		return;
	}
	switch (phase) {
	case Phase::Waiting:
		waitElapsed += deltaSeconds;
		if (waitElapsed >= waitLimit) {
			show();
		}
		return;
	case Phase::Shown:
		shownElapsed += deltaSeconds;
		if (!shownAlways && shownElapsed >= shownAutoPopDelay) {
			// Stay away from this widget until the pointer has left it: a hint that pops back while
			// the user is still there is covering the thing they are trying to read.
			suppressedTarget = hoverTarget;
			hideInternal();
		}
		return;
	case Phase::Idle:
		cooling += deltaSeconds;
		return;
	}
}

void ToolTip::hide()
{
	hideInternal();
	suppressedTarget = nullptr;
	lastTarget = nullptr;
}

void ToolTip::hideInternal()
{
	// Only a hint that actually *showed* counts as the "last" one for the reshow delay. Moving
	// from a shown hint through a second widget that never reached its delay and back must still
	// remember the first, or the quick return would pay the full initial delay again.
	if (hoverTarget != nullptr && phase == Phase::Shown) {
		lastTarget = hoverTarget;
	}
	hoverTarget = nullptr;
	phase = Phase::Idle;
	shownText.clear();
	shownTitle.clear();
	shownTitleHeight = 0.0f;
	shownTitleGap = 0.0f;
	shownAlways = false;
	shownIcon = ToolTipIcon::NoIcon;
	shownBalloon = false;
	shownBodyAbove = true;
	shownTailX = 0.0f;
	shownBodyHeight = 0.0f;
	shownAutoPopDelay = 0.0f;
	waitElapsed = 0.0f;
	shownElapsed = 0.0f;
	cooling = 0.0f;
	richCardActive_ = false;
	comparisonCard_.reset();
	primaryCardRect_ = {};
	comparisonCardRect_ = {};
}

namespace {

std::vector<Text::TextRun> parseCardBody(std::string_view mml,
					 const Text::MmlParser::ActionResolver& resolver,
					 const Text::TextAttributes& base)
{
	Text::RichTextProcessor processor(base);
	Text::MmlParser parser(&processor);
	if (resolver) {
		parser.setActionResolver(resolver);
	}
	parser.parse(mml);
	processor.flush();
	return processor.getRuns();
}

glm::fvec2 measureCardSize(const ToolTipCard& card, const ToolTipStyle& style,
			   const TextMeasurer& measurer,
			   const Text::TextAttributes& baseAttrs,
			   const Text::MmlParser::ActionResolver& resolver)
{
	const auto measure = [&](const std::string& text, const Text::TextAttributes& attrs) {
		if (measurer) {
			return measurer(text, attrs);
		}
		return glm::fvec2(float(text.size()) * (attrs.size * 0.55f), attrs.size * 1.25f);
	};

	const glm::fvec2 pad(std::max(style.padding.x, 0.0f), std::max(style.padding.y, 0.0f));
	float maxContentW = std::max(style.minimumWidth, 120.0f);
	float headerW = 0.0f;
	float headerH = 0.0f;
	if (card.headerIcon.texture != 0 && card.headerIconSize > 0.0f) {
		headerW += card.headerIconSize + style.iconGap;
		headerH = std::max(headerH, card.headerIconSize);
	}
	float titleColW = 0.0f;
	float titleColH = 0.0f;
	if (!card.title.empty()) {
		Text::TextAttributes ta = baseAttrs;
		ta.bold = true;
		ta.colour = card.titleColour;
		const glm::fvec2 sz = measure(card.title, ta);
		titleColW = std::max(titleColW, sz.x);
		titleColH += sz.y;
	}
	if (!card.subtitle.empty()) {
		Text::TextAttributes sa = baseAttrs;
		sa.size = std::max(10.0f, baseAttrs.size * 0.9f);
		sa.colour = card.subtitleColour;
		const glm::fvec2 sz = measure(card.subtitle, sa);
		titleColW = std::max(titleColW, sz.x);
		titleColH += sz.y + 2.0f;
	}
	headerW += titleColW;
	headerH = std::max(headerH, titleColH);
	maxContentW = std::max(maxContentW, headerW);

	float totalH = headerH;
	if (!card.stats.empty()) {
		if (totalH > 0.0f) totalH += 6.0f;
		for (const ToolTipStatRow& row : card.stats) {
			const glm::fvec2 ls = measure(row.label, baseAttrs);
			const glm::fvec2 vs = measure(row.value, baseAttrs);
			maxContentW = std::max(maxContentW, ls.x + 24.0f + vs.x);
			totalH += std::max(ls.y, vs.y) + 2.0f;
		}
	}
	if (!card.bodyMml.empty()) {
		if (totalH > 0.0f) totalH += 6.0f;
		const auto runs = parseCardBody(card.bodyMml, resolver, baseAttrs);
		std::u32string all;
		for (const Text::TextRun& run : runs) all += run.text;
		const std::string utf8 = Text::encodeUtf8(all);
		const float capW = style.maximumWidth > 0.0f
			? std::max(style.maximumWidth - pad.x * 2.0f, 80.0f) : 0.0f;
		const std::string wrapped = wrapText(utf8, measurer, baseAttrs, capW);
		const glm::fvec2 bs = measure(wrapped, baseAttrs);
		maxContentW = std::max(maxContentW, bs.x);
		totalH += bs.y;
	}
	if (!card.footer.empty()) {
		if (totalH > 0.0f) totalH += 6.0f;
		Text::TextAttributes fa = baseAttrs;
		fa.size = std::max(10.0f, baseAttrs.size * 0.88f);
		const glm::fvec2 fs = measure(card.footer, fa);
		maxContentW = std::max(maxContentW, fs.x);
		totalH += fs.y;
	}
	const float maxAllowed = style.maximumWidth > 0.0f
		? std::max(style.maximumWidth, style.minimumWidth) : 1.0e6f;
	const float width = std::min(maxContentW + pad.x * 2.0f, maxAllowed);
	const float height = std::max(style.minimumHeight, totalH + pad.y * 2.0f);
	return glm::fvec2(width, height);
}

void drawRichCard(GuiRenderer& renderer, const Theme* themedTheme, WidgetState state,
		  const ToolTipStyle& style, const TextPainter& textPainter,
		  const TextMeasurer& measurer,
		  const Text::MmlParser::ActionResolver& resolver,
		  const ToolTipCard& card, const Gfx::PixelRect& rect)
{
	const glm::fvec2 tl(rect.x, rect.y);
	const glm::fvec2 br(rect.right(), rect.bottom());
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}
	const auto flat = [&renderer](const glm::fvec2& a, const glm::fvec2& b, const glm::fvec4& c) {
		ColouredQuad q;
		q.topLeft = a;
		q.bottomRight = b;
		q.colour = c;
		renderer.render(q);
	};
	bool skinDrawn = false;
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin = themedTheme->skin(ThemeElement::ToolTip, state)) {
			if (skin->binding.texture != 0u) {
				drawSkin(renderer, *skin, tl, br, glm::fvec4(1.0f), clampedBorders(*skin, br - tl));
				skinDrawn = true;
			}
		}
	}
	if (!skinDrawn) {
		flat(tl, br, style.background);
		const float fw = std::max(style.frameWidth, 0.0f);
		if (fw > 0.0f) {
			flat(tl, glm::fvec2(tl.x + fw, br.y), style.frame);
			flat(glm::fvec2(br.x - fw, tl.y), br, style.frame);
			flat(tl, glm::fvec2(br.x, tl.y + fw), style.frame);
			flat(glm::fvec2(tl.x, br.y - fw), br, style.frame);
		}
	}
	if (!textPainter) {
		return;
	}
	const Text::TextAttributes base = captionAttributes(themedTheme, style);
	const auto measure = [&](const std::string& text, const Text::TextAttributes& attrs) {
		if (measurer) {
			return measurer(text, attrs);
		}
		return glm::fvec2(float(text.size()) * (attrs.size * 0.55f), attrs.size * 1.25f);
	};
	const glm::fvec2 pad(std::max(style.padding.x, 0.0f), std::max(style.padding.y, 0.0f));
	float y = tl.y + pad.y;
	float textX = tl.x + pad.x;
	const float rightX = br.x - pad.x;
	float headerH = 0.0f;

	if (card.headerIcon.texture != 0 && card.headerIconSize > 0.0f) {
		ColouredTexturedQuad icon;
		icon.topLeft = glm::fvec2(textX, y);
		icon.bottomRight = icon.topLeft + glm::fvec2(card.headerIconSize);
		icon.uv[0] = card.headerIconUv.first;
		icon.uv[1] = card.headerIconUv.second;
		icon.binding = card.headerIcon;
		renderer.render(icon);
		textX += card.headerIconSize + style.iconGap;
		headerH = card.headerIconSize;
	}
	float titleY = y;
	if (!card.title.empty()) {
		TextBlock tb;
		tb.text = card.title;
		tb.attributes = base;
		tb.attributes.bold = true;
		tb.attributes.colour = card.titleColour;
		const float h = measure(tb.text, tb.attributes).y;
		tb.topLeft = glm::fvec2(textX, titleY);
		tb.bottomRight = glm::fvec2(rightX, titleY + h);
		tb.align = LabelAlign::Left;
		textPainter(tb, renderer);
		titleY += h;
	}
	if (!card.subtitle.empty()) {
		TextBlock sb;
		sb.text = card.subtitle;
		sb.attributes = base;
		sb.attributes.size = std::max(10.0f, base.size * 0.9f);
		sb.attributes.colour = card.subtitleColour;
		const float h = measure(sb.text, sb.attributes).y;
		sb.topLeft = glm::fvec2(textX, titleY + 2.0f);
		sb.bottomRight = glm::fvec2(rightX, titleY + 2.0f + h);
		sb.align = LabelAlign::Left;
		textPainter(sb, renderer);
		titleY += h + 2.0f;
	}
	y = std::max(y + headerH, titleY);

	if (!card.stats.empty()) {
		y += 6.0f;
		for (const ToolTipStatRow& row : card.stats) {
			const float rh = std::max(measure(row.label, base).y, measure(row.value, base).y);
			TextBlock lb;
			lb.text = row.label;
			lb.attributes = base;
			lb.topLeft = glm::fvec2(tl.x + pad.x, y);
			lb.bottomRight = glm::fvec2(rightX, y + rh);
			lb.align = LabelAlign::Left;
			textPainter(lb, renderer);

			TextBlock vb;
			vb.text = row.value;
			vb.attributes = base;
			vb.attributes.colour = row.valueColour;
			vb.topLeft = glm::fvec2(tl.x + pad.x, y);
			vb.bottomRight = glm::fvec2(rightX, y + rh);
			vb.align = LabelAlign::Right;
			textPainter(vb, renderer);
			y += rh + 2.0f;
		}
	}

	if (!card.bodyMml.empty()) {
		y += 6.0f;
		const auto runs = parseCardBody(card.bodyMml, resolver, base);
		float runX = tl.x + pad.x;
		for (const Text::TextRun& run : runs) {
			const std::string utf8 = Text::encodeUtf8(run.text);
			if (utf8.empty()) continue;
			const glm::fvec2 sz = measure(utf8, run.attributes);
			TextBlock rb;
			rb.text = utf8;
			rb.attributes = run.attributes;
			rb.topLeft = glm::fvec2(runX, y);
			rb.bottomRight = glm::fvec2(rightX, y + sz.y);
			rb.align = LabelAlign::Left;
			textPainter(rb, renderer);
			runX += sz.x;
		}
		y += base.size * 1.25f;
	}

	if (!card.footer.empty()) {
		y += 6.0f;
		TextBlock fb;
		fb.text = card.footer;
		fb.attributes = base;
		fb.attributes.size = std::max(10.0f, base.size * 0.88f);
		fb.attributes.colour = card.footerColour;
		fb.topLeft = glm::fvec2(tl.x + pad.x, y);
		fb.bottomRight = glm::fvec2(rightX, br.y - pad.y);
		fb.align = LabelAlign::Left;
		textPainter(fb, renderer);
	}
}

} // namespace

void ToolTip::showCard(const ToolTipCard& primary,
		       const glm::fvec2& anchorTopLeft,
		       const glm::fvec2& anchorBottomRight,
		       const std::optional<ToolTipCard>& comparison)
{
	hideInternal();
	primaryCard_ = primary;
	comparisonCard_ = comparison;
	richCardActive_ = true;
	shownAlways = true;
	phase = Phase::Shown;

	const Text::TextAttributes base = captionAttributes(themedTheme, style);
	const glm::fvec2 pSize = measureCardSize(primaryCard_, style, measurer, base, actionResolver_);
	const float gap = std::max(0.0f, style.offset);
	const bool hasBounds = (boundPair[1].x > boundPair[0].x && boundPair[1].y > boundPair[0].y);

	float px = anchorTopLeft.x;
	float py = anchorTopLeft.y - pSize.y - gap;
	if (hasBounds) {
		if (py < boundPair[0].y) {
			py = anchorBottomRight.y + gap;
		}
		px = std::clamp(px, boundPair[0].x, std::max(boundPair[0].x, boundPair[1].x - pSize.x));
		py = std::clamp(py, boundPair[0].y, std::max(boundPair[0].y, boundPair[1].y - pSize.y));
	}
	primaryCardRect_ = Gfx::PixelRect{ px, py, pSize.x, pSize.y };

	if (comparisonCard_.has_value()) {
		const glm::fvec2 cSize = measureCardSize(*comparisonCard_, style, measurer, base, actionResolver_);
		float cx = primaryCardRect_.right() + gap;
		float cy = primaryCardRect_.y;
		if (hasBounds) {
			if (cx + cSize.x > boundPair[1].x && primaryCardRect_.x - gap - cSize.x >= boundPair[0].x) {
				cx = primaryCardRect_.x - gap - cSize.x;
			}
			cx = std::clamp(cx, boundPair[0].x, std::max(boundPair[0].x, boundPair[1].x - cSize.x));
			cy = std::clamp(cy, boundPair[0].y, std::max(boundPair[0].y, boundPair[1].y - cSize.y));
		}
		comparisonCardRect_ = Gfx::PixelRect{ cx, cy, cSize.x, cSize.y };
		setPosition(
			glm::fvec2(std::min(primaryCardRect_.x, comparisonCardRect_.x),
				   std::min(primaryCardRect_.y, comparisonCardRect_.y)),
			glm::fvec2(std::max(primaryCardRect_.right(), comparisonCardRect_.right()),
				   std::max(primaryCardRect_.bottom(), comparisonCardRect_.bottom())));
	} else {
		comparisonCardRect_ = {};
		setPosition(glm::fvec2(primaryCardRect_.x, primaryCardRect_.y),
			    glm::fvec2(primaryCardRect_.right(), primaryCardRect_.bottom()));
	}
}

void ToolTip::clearCard()
{
	hide();
}

void ToolTip::show()
{
	if (hoverTarget == nullptr) {
		hideInternal();
		return;
	}
	// An invalid field's error message is the hint the user needs right now; the widget's regular
	// tooltip is what it would have said while the value was acceptable.
	const std::string text = hoverTarget->hasError() ? hoverTarget->errorText() : hoverTarget->toolTip();
	const std::string title = hoverTarget->toolTipTitle();
	if (text.empty() && title.empty()) {
		hideInternal();
		return;
	}
	const Text::TextAttributes attributes = captionAttributes(themedTheme, style);
	const Text::TextAttributes titleStyle = titleAttributes(themedTheme, style);
	glm::fvec4 bands(std::max(style.frameWidth, 0.0f));
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin = themedTheme->skin(ThemeElement::ToolTip,
																   state())) {
			if (skin->binding.texture != 0u) {
				bands = clampedBorders(*skin, glm::fvec2(1.0e6f));
			}
		}
	}
	const glm::fvec2 padding(std::max(style.padding.x, 0.0f), std::max(style.padding.y, 0.0f));
	const ToolTipIcon icon = hoverTarget->toolTipIcon();
	const bool iconVisible = icon != ToolTipIcon::NoIcon;
	const float iconColumn = iconVisible
		? std::max(style.iconSize, 0.0f) + std::max(style.iconGap, 0.0f) : 0.0f;
	const float contentMaximum = style.maximumWidth > 0.0f
		? std::max(style.maximumWidth - 2.0f * padding.x - bands.x - bands.z - iconColumn, 1.0f)
		: 0.0f;
	const std::string wrappedTitle = wrapText(title, measurer, titleStyle, contentMaximum);
	const std::string wrappedText = wrapText(text, measurer, attributes, contentMaximum);
	glm::fvec2 measuredTitle(0.0f);
	glm::fvec2 measuredText(0.0f);
	if (measurer) {
		if (!wrappedTitle.empty()) {
			measuredTitle = measurer(wrappedTitle, titleStyle);
		}
		if (!wrappedText.empty()) {
			measuredText = measurer(wrappedText, attributes);
		}
	}
	// A host with no measurer still gets a readable title line, sized by the face request rather
	// than collapsing the row to zero.
	const float titleHeight = wrappedTitle.empty() ? 0.0f
		: std::max(measuredTitle.y, titleStyle.size);
	const float textHeight = wrappedText.empty() ? 0.0f
		: std::max(measuredText.y, attributes.size);
	const float titleGap = (!wrappedTitle.empty() && !wrappedText.empty())
		? std::max(style.titleGap, 0.0f) : 0.0f;
	const float width = std::max(style.minimumWidth,
		iconColumn + std::max(measuredTitle.x, measuredText.x) + 2.0f * padding.x + bands.x
			+ bands.z);
	const float contentHeight = std::max(titleHeight + titleGap + textHeight,
		iconVisible ? std::max(style.iconSize, 0.0f) : 0.0f);
	const float bodyHeight = std::max(style.minimumHeight,
		contentHeight + 2.0f * padding.y + bands.y + bands.w);
	const float tail = style.balloon ? std::max(style.tailHeight, 0.0f) : 0.0f;
	const float height = bodyHeight + tail;

	// Above the widget by default, below it when there is no room above, and clamped in both axes.
	const glm::fvec2 targetMinimum = glm::min(hoverTarget->topLeft(), hoverTarget->bottomRight());
	const glm::fvec2 targetMaximum = glm::max(hoverTarget->topLeft(), hoverTarget->bottomRight());
	float x = targetMinimum.x + (targetMaximum.x - targetMinimum.x - width) * 0.5f;
	float above = targetMinimum.y - height - style.offset;
	bool bodyAbove = true;
	if (above < boundPair[0].y) {
		bodyAbove = false;
		above = targetMaximum.y + style.offset;
	}
	float y = above;
	x = std::clamp(x, boundPair[0].x, std::max(boundPair[0].x, boundPair[1].x - width));
	y = std::clamp(y, boundPair[0].y, std::max(boundPair[0].y, boundPair[1].y - height));
	setPosition(glm::fvec2(x, y), glm::fvec2(x + width, y + height));

	shownTitle = wrappedTitle;
	shownText = wrappedText;
	shownTitleHeight = titleHeight;
	shownTitleGap = titleGap;
	shownAlways = hoverTarget->showToolTipAlways();
	shownIcon = icon;
	shownAutoPopDelay = hoverTarget->toolTipAutoPopDelay() >= 0.0f
		? hoverTarget->toolTipAutoPopDelay() : style.autoPopDelay;
	shownBalloon = style.balloon && tail > 0.0f;
	shownBodyAbove = bodyAbove;
	shownBodyHeight = bodyHeight;
	const float targetCentre = (targetMinimum.x + targetMaximum.x) * 0.5f;
	const float halfTail = std::max(style.tailWidth, 0.0f) * 0.5f;
	shownTailX = width <= style.tailWidth
		? x + width * 0.5f
		: std::clamp(targetCentre, x + halfTail, x + width - halfTail);
	phase = Phase::Shown;
	shownElapsed = 0.0f;
}

bool ToolTip::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					  std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)state;
	(void)clicks;
	hide();
	// False is the contract: a tooltip is never allowed to eat the click that dismisses it.
	return false;
}

void ToolTip::render(GuiRenderer& renderer)
{
	if (!visible()) {
		return;
	}
	if (richCardActive_) {
		drawRichCard(renderer, themedTheme, state(), style, textPainter, measurer,
			     actionResolver_, primaryCard_, primaryCardRect_);
		if (comparisonCard_.has_value()) {
			drawRichCard(renderer, themedTheme, state(), style, textPainter, measurer,
				     actionResolver_, *comparisonCard_, comparisonCardRect_);
		}
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}
	glm::fvec2 bodyMin = minimum;
	glm::fvec2 bodyMax = maximum;
	const float tail = shownBalloon ? std::max(style.tailHeight, 0.0f) : 0.0f;
	if (shownBalloon && shownBodyAbove) {
		bodyMax.y -= tail;
	} else if (shownBalloon) {
		bodyMin.y += tail;
	}
	if (bodyMax.y <= bodyMin.y) {
		return;
	}
	const auto flat = [&renderer](const glm::fvec2& near, const glm::fvec2& far,
								  const glm::fvec4& colour) {
		ColouredQuad quad;
		quad.topLeft = near;
		quad.bottomRight = far;
		quad.colour = colour;
		renderer.render(quad);
	};
	glm::fvec4 bands(std::max(style.frameWidth, 0.0f));
	bool skinDrawn = false;
	std::optional<ThemeSkin> bodySkin;
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin = themedTheme->skin(ThemeElement::ToolTip, state())) {
			if (skin->binding.texture != 0u) {
				bodySkin = *skin;
				bands = clampedBorders(*skin, bodyMax - bodyMin);
				drawSkin(renderer, *skin, bodyMin, bodyMax, glm::fvec4(1.0f), bands);
				skinDrawn = true;
			}
		}
	}
	if (!skinDrawn) {
		flat(bodyMin, bodyMax, style.background);
		if (bands.x > 0.0f) {
			flat(bodyMin, glm::fvec2(bodyMin.x + bands.x, bodyMax.y), style.frame);
			flat(glm::fvec2(bodyMax.x - bands.z, bodyMin.y), bodyMax, style.frame);
			flat(glm::fvec2(bodyMin.x + bands.x, bodyMin.y),
				 glm::fvec2(bodyMax.x - bands.z, bodyMin.y + bands.y), style.frame);
			flat(glm::fvec2(bodyMin.x + bands.x, bodyMax.y - bands.w),
				 glm::fvec2(bodyMax.x - bands.z, bodyMax.y), style.frame);
		}
	}
	if (shownBalloon && tail > 0.0f) {
		const float halfTail = std::max(style.tailWidth, 0.0f) * 0.5f;
		if (bodySkin) {
			const float uCenter = (bodySkin->uv[0].x + bodySkin->uv[1].x) * 0.5f;
			const float uHalf = (bodySkin->uv[1].x - bodySkin->uv[0].x) * 0.08f;
			const float vBase = bodySkin->uv[0].y + (bodySkin->uv[1].y - bodySkin->uv[0].y) * 0.5f;
			if (renderer.supportsTexturedTriangles()) {
				ColouredTexturedTriangle pointer;
				if (shownBodyAbove) {
					pointer.position[0] = glm::fvec2(shownTailX - halfTail, bodyMax.y);
					pointer.position[1] = glm::fvec2(shownTailX + halfTail, bodyMax.y);
					pointer.position[2] = glm::fvec2(shownTailX, maximum.y);
				} else {
					pointer.position[0] = glm::fvec2(shownTailX - halfTail, bodyMin.y);
					pointer.position[1] = glm::fvec2(shownTailX + halfTail, bodyMin.y);
					pointer.position[2] = glm::fvec2(shownTailX, minimum.y);
				}
				pointer.uv[0] = glm::fvec2(uCenter - uHalf, vBase);
				pointer.uv[1] = glm::fvec2(uCenter + uHalf, vBase);
				pointer.uv[2] = glm::fvec2(uCenter, vBase);
				pointer.binding = bodySkin->binding;
				pointer.colour = bodySkin->tint;
				renderer.render(pointer);
			} else {
				// Fallback for recording renderers without textured triangles.
				const int rows = std::max(1, int(std::ceil(tail)));
				for (int row = 0; row < rows; ++row) {
					const float t0 = float(row) / float(rows);
					const float t1 = float(row + 1) / float(rows);
					const float wide = halfTail * (1.0f - t0);
					const float narrow = halfTail * (1.0f - t1);
					const float left = shownTailX - (wide + narrow) * 0.5f;
					const float right = shownTailX + (wide + narrow) * 0.5f;
					const float y = shownBodyAbove ? bodyMax.y + t0 * tail
												   : bodyMin.y - (row + 1) * (tail / float(rows));
					ColouredTexturedQuad pointer;
					pointer.topLeft = glm::fvec2(left, y);
					pointer.bottomRight = glm::fvec2(right, y + tail / float(rows));
					pointer.uv[0] = glm::fvec2(uCenter - uHalf, vBase);
					pointer.uv[1] = glm::fvec2(uCenter + uHalf, vBase);
					pointer.binding = bodySkin->binding;
					pointer.colour = bodySkin->tint;
					renderer.render(pointer);
				}
			}
		} else {
			ColouredTriangle pointer;
			if (shownBodyAbove) {
				pointer.position[0] = glm::fvec2(shownTailX - halfTail, bodyMax.y);
				pointer.position[1] = glm::fvec2(shownTailX + halfTail, bodyMax.y);
				pointer.position[2] = glm::fvec2(shownTailX, maximum.y);
			} else {
				pointer.position[0] = glm::fvec2(shownTailX - halfTail, bodyMin.y);
				pointer.position[1] = glm::fvec2(shownTailX + halfTail, bodyMin.y);
				pointer.position[2] = glm::fvec2(shownTailX, minimum.y);
			}
			pointer.colour = style.background;
			renderer.render(pointer);
		}
	}
	if (!textPainter) {
		return;
	}
	const glm::fvec2 padding(std::max(style.padding.x, 0.0f), std::max(style.padding.y, 0.0f));
	const glm::fvec2 contentTopLeft(bodyMin.x + bands.x + padding.x,
									 bodyMin.y + bands.y + padding.y);
	const glm::fvec2 contentBottomRight(bodyMax.x - bands.z - padding.x,
										 bodyMax.y - bands.w - padding.y);
	const bool clipped = renderer.supportsClipping();
	if (clipped) {
		renderer.pushClip(Gfx::PixelRect {
			contentTopLeft.x,
			contentTopLeft.y,
			std::max(contentBottomRight.x - contentTopLeft.x, 0.0f),
			std::max(contentBottomRight.y - contentTopLeft.y, 0.0f)
		});
	}
	float textLeft = contentTopLeft.x;
	if (shownIcon != ToolTipIcon::NoIcon) {
		const float iconSize = std::max(style.iconSize, 0.0f);
		if (iconSize > 0.0f) {
			const float iconTop = contentTopLeft.y
				+ std::max((contentBottomRight.y - contentTopLeft.y - iconSize) * 0.5f, 0.0f);
			ColouredQuad square;
			square.topLeft = glm::fvec2(contentTopLeft.x, iconTop);
			square.bottomRight = glm::fvec2(contentTopLeft.x + iconSize, iconTop + iconSize);
			square.colour = shownIcon == ToolTipIcon::Info ? style.infoColour
				: shownIcon == ToolTipIcon::Warning ? style.warningColour : style.errorColour;
			renderer.render(square);
			TextBlock glyph;
			glyph.text = shownIcon == ToolTipIcon::Info ? "i" : "!";
			glyph.attributes = captionAttributes(themedTheme, style);
			glyph.attributes.colour = style.iconText;
			glyph.attributes.size = std::max(iconSize * 0.8f, 1.0f);
			glyph.topLeft = square.topLeft;
			glyph.bottomRight = square.bottomRight;
			glyph.align = LabelAlign::Centre;
			textPainter(glyph, renderer);
			textLeft += iconSize + std::max(style.iconGap, 0.0f);
		}
	}
	float textTop = contentTopLeft.y;
	if (!shownTitle.empty()) {
		TextBlock titleBlock;
		titleBlock.text = shownTitle;
		titleBlock.attributes = titleAttributes(themedTheme, style);
		titleBlock.topLeft = glm::fvec2(textLeft, textTop);
		titleBlock.bottomRight = glm::fvec2(contentBottomRight.x,
											 textTop + shownTitleHeight);
		titleBlock.align = LabelAlign::Left;
		textPainter(titleBlock, renderer);
		textTop += shownTitleHeight + shownTitleGap;
	}
	if (!shownText.empty()) {
		TextBlock block;
		block.text = shownText;
		block.attributes = captionAttributes(themedTheme, style);
		block.topLeft = glm::fvec2(textLeft, textTop);
		block.bottomRight = contentBottomRight;
		block.align = LabelAlign::Left;
		textPainter(block, renderer);
	}
	if (clipped) {
		renderer.popClip();
	}
}

void ToolTip::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void ToolTip::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

AccessibleRole ToolTip::accessibleRole() const noexcept
{
	return AccessibleRole::ToolTip;
}

AccessibleInfo ToolTip::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	info.name = title().empty() ? text() : title();
	info.value = text();
	return info;
}

} // namespace Gui
} // namespace Lotte

