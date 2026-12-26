#include "Lotte/Gui/Controls/LteToolTip.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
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

