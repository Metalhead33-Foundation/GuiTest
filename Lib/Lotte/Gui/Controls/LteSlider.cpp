#include "Lotte/Gui/Controls/LteSlider.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/** @brief Clamps one component into `[0, 1]`. */
using Elv::Util::clamp01;

} // namespace

Slider::Slider(SliderOrientation orientation) : sliderOrientation(orientation)
{
	// Like every other widget, a slider is usable the moment it exists: a caller that
	// wants a disabled control clears the bit itself.
	setFlag<WidgetStateFlag::Enabled>(true);
	// A native vertical slider should not stretch the horizontal slab; the script wrapper can
	// still override the parts with `setThemeElements()` after construction.
	if (sliderOrientation == SliderOrientation::Vertical) {
		trackElement = ThemeElement::SliderTrackVertical;
		drawFill = false;
	}
}

void Slider::setOrientation(SliderOrientation newOrientation) noexcept
{
	sliderOrientation = newOrientation;
}

glm::fvec2 Slider::thumbSize() const noexcept
{
	if (!drawThumb) {
		// Nothing to grab: the pointer maps across the whole track, and a zero thumb is exactly
		// what "the travel is the extent" means to `fractionAt()` and `thumbRect()`.
		return glm::fvec2(0.0f);
	}
	const glm::fvec2 extent = glm::max(size(), glm::fvec2(0.0f));
	const float shortSide = std::min(extent.x, extent.y);
	const float thumb = shortSide * std::max(style.thumbExtent, 0.0f);
	// The thumb never grows past the widget it sits in, however lopsided the row is.
	const float side = std::min(shortSide, thumb);
	return glm::fvec2(side);
}

void Slider::grooveRect(glm::fvec2& topLeft, glm::fvec2& bottomRight) const
{
	const glm::fvec2 origin = this->topLeft();
	const glm::fvec2 extent = glm::max(size(), glm::fvec2(0.0f));
	const float thickness = std::max(style.grooveThickness, 0.0f);
	if (sliderOrientation == SliderOrientation::Horizontal) {
		if (trackElement == ThemeElement::SliderTrackWedge) {
			// The wedge slab art encodes its own recessed groove (58..86% height, centred at 0.72)
			// and wedge headroom (12..58%), so stretch it across the full widget rect instead of
			// squashing it into a thin ribbon.
			topLeft = origin;
			bottomRight = origin + extent;
			return;
		}
		const float half = extent.y * thickness * 0.5f;
		const float mid = origin.y + extent.y * 0.5f;
		topLeft = glm::fvec2(origin.x, mid - half);
		bottomRight = glm::fvec2(origin.x + extent.x, mid + half);
		return;
	}
	const float half = extent.x * thickness * 0.5f;
	const float mid = origin.x + extent.x * 0.5f;
	topLeft = glm::fvec2(mid - half, origin.y);
	bottomRight = glm::fvec2(mid + half, origin.y + extent.y);
}

void Slider::thumbRect(glm::fvec2& topLeft, glm::fvec2& bottomRight) const
{
	const glm::fvec2 origin = this->topLeft();
	const glm::fvec2 extent = glm::max(size(), glm::fvec2(0.0f));
	const glm::fvec2 thumb = thumbSize();
	const float t = fraction();
	const float band = glm::clamp(thumbCentre, 0.0f, 1.0f);
	if (sliderOrientation == SliderOrientation::Horizontal) {
		const float travel = std::max(extent.x - thumb.x, 0.0f);
		const float x = origin.x + travel * t;
		// The short axis is a *placement*, not a centre: a fader whose groove sits low keeps its
		// thumb on the groove. Clamped so a band near either edge cannot push the thumb outside.
		const float y = origin.y + glm::clamp(extent.y * band - thumb.y * 0.5f, 0.0f,
											  std::max(extent.y - thumb.y, 0.0f));
		topLeft = glm::fvec2(x, y);
		bottomRight = glm::fvec2(x + thumb.x, y + thumb.y);
		return;
	}
	const float travel = std::max(extent.y - thumb.y, 0.0f);
	// A fader grows upwards; a scroll bar grows downwards. Both use the same value model.
	const float tPosition = verticalInverted ? t : 1.0f - t;
	const float y = origin.y + travel * tPosition;
	const float x = origin.x + glm::clamp(extent.x * band - thumb.x * 0.5f, 0.0f,
										  std::max(extent.x - thumb.x, 0.0f));
	topLeft = glm::fvec2(x, y);
	bottomRight = glm::fvec2(x + thumb.x, y + thumb.y);
}

float Slider::fractionAt(const glm::fvec2& offset) const
{
	const glm::fvec2 extent = glm::max(size(), glm::fvec2(0.0f));
	const glm::fvec2 thumb = thumbSize();
	if (sliderOrientation == SliderOrientation::Horizontal) {
		const float travel = std::max(extent.x - thumb.x, 0.0f);
		if (travel <= 0.0f) {
			return 0.0f;
		}
		// The pointer grabs the thumb's centre, so the first half thumb of travel is already
		// fraction zero instead of clamping early.
		const float centre = offset.x - thumb.x * 0.5f;
		return clamp01(centre / travel);
	}
	const float travel = std::max(extent.y - thumb.y, 0.0f);
	if (travel <= 0.0f) {
		return 0.0f;
	}
	// Vertical faders grow upwards; vertical scroll bars grow downwards. Both use the same
	// value model, so only the mapping differs.
	const float centre = offset.y - thumb.y * 0.5f;
	const float fraction = clamp01(centre / travel);
	return verticalInverted ? fraction : 1.0f - fraction;
}

float Slider::valueFromOffset(const glm::fvec2& offset) const
{
	return valueAtFraction(fractionAt(offset));
}

void Slider::setHovered(bool hovered)
{
	setFlag<WidgetStateFlag::InMouseFocus>(hovered);
}

void Slider::dragTo(const glm::fvec2& offset)
{
	if (!pressed() || !getFlag(WidgetStateFlag::Enabled)) {
		return;
	}
	setValue(valueFromOffset(offset));
}

bool Slider::onClick(const glm::fvec2& offset, std::uint8_t button,
					 std::uint8_t state, std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	const glm::fvec2 extent = size();
	const bool inside = offset.x >= 0.0f && offset.y >= 0.0f &&
						offset.x <= extent.x && offset.y <= extent.y;
	if (state != 0) {
		if (!inside) {
			return true;
		}
		setFlag<WidgetStateFlag::Clicked>(true);
		// Pressing the groove is a jump-and-drag, the same gesture a scrollbar has.
		setValue(valueFromOffset(offset));
		return true;
	}
	// A release ends the drag whether or not it landed inside: the thumb follows the
	// pointer, so it may well have been dragged past the edge and released there.
	if (pressed()) {
		setValue(valueFromOffset(offset));
	}
	setFlag<WidgetStateFlag::Clicked>(false);
	return true;
}

void Slider::onPointerMove(const glm::fvec2& offset)
{
	dragTo(offset);
}

glm::fvec4 Slider::thumbTint() const noexcept
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return style.thumb * glm::fvec4(0.55f, 0.55f, 0.55f, 0.70f);
	}
	if (pressed()) {
		return style.thumbActive;
	}
	if (getFlag(WidgetStateFlag::InMouseFocus)) {
		return style.thumbHover;
	}
	return style.thumb;
}

void Slider::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const bool enabled = getFlag(WidgetStateFlag::Enabled);
	glm::fvec2 grooveTopLeft;
	glm::fvec2 grooveBottomRight;
	grooveRect(grooveTopLeft, grooveBottomRight);
	glm::fvec2 thumbTopLeft;
	glm::fvec2 thumbBottomRight;
	thumbRect(thumbTopLeft, thumbBottomRight);

	const std::optional<ThemeSkin> trackSkin =
		themedTheme != nullptr ? themedTheme->skin(trackElement, state()) : std::nullopt;
	const std::optional<ThemeSkin> thumbSkin =
		themedTheme != nullptr ? themedTheme->skin(thumbElement, state()) : std::nullopt;
	const std::optional<ThemeSkin> fillSkin =
		themedTheme != nullptr ? themedTheme->skin(fillElement, state()) : std::nullopt;
	const std::optional<ThemeSkin> detentSkin = themedTheme != nullptr
		? themedTheme->skin(detentThemeElement(), state()) : std::nullopt;

	if (trackSkin.has_value() && trackSkin->binding.texture != 0) {
		// The groove is a frame in miniature: nine quads keep its rounded end caps the size they
		// were authored at, so a long fader does not smear them into the middle.
		const glm::fvec4 tint = enabled ? glm::fvec4(1.0f)
										: glm::fvec4(0.55f, 0.55f, 0.55f, 0.75f);
		drawSkin(renderer, *trackSkin, grooveTopLeft, grooveBottomRight, tint);
	} else {
		ColouredQuad quad;
		quad.topLeft = grooveTopLeft;
		quad.bottomRight = grooveBottomRight;
		quad.colour = enabled ? style.groove
							 : style.groove * glm::fvec4(0.55f, 0.55f, 0.55f, 0.75f);
		renderer.render(quad);
	}

	// Ticks are part of the groove's axis: they are drawn before the fill and the thumb so a live
	// thumb still covers the tick it sits on.
	if (tickStep > 0.0f && ticks != SliderTickStyle::NoTickMarks && !range.discrete()) {
		const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
		const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
		const float span = std::max(maximum.x - minimum.x, maximum.y - minimum.y);
		if (span > 0.0f) {
			const int count = int(std::floor((range.maximum - range.minimum) / tickStep));
			const auto drawTick = [&](float fraction, bool above) {
				ColouredLine line;
				line.colour = style.tick;
				line.thickness = 1.0f;
				if (sliderOrientation == SliderOrientation::Horizontal) {
					const float x = minimum.x + (maximum.x - minimum.x) * fraction;
					const float y = above ? grooveTopLeft.y : grooveBottomRight.y;
					line.position[0] = glm::fvec2(x, y);
					line.position[1] = glm::fvec2(x, y + (above ? -style.tickSize : style.tickSize));
				} else {
					const float y = maximum.y - (maximum.y - minimum.y) * fraction;
					const float x = above ? grooveTopLeft.x : grooveBottomRight.x;
					line.position[0] = glm::fvec2(x, y);
					line.position[1] = glm::fvec2(x + (above ? -style.tickSize : style.tickSize), y);
				}
				renderer.render(line);
			};
			for (int tick = 0; tick <= count; ++tick) {
				const float value = range.minimum + float(tick) * tickStep;
				const float denominator = range.maximum - range.minimum;
				const float fraction = denominator == 0.0f ? 0.0f
					: glm::clamp((value - range.minimum) / denominator, 0.0f, 1.0f);
				if (ticks == SliderTickStyle::AboveTick || ticks == SliderTickStyle::BothTicks) {
					drawTick(fraction, true);
				}
				if (ticks == SliderTickStyle::BelowTick || ticks == SliderTickStyle::BothTicks) {
					drawTick(fraction, false);
				}
			}
		}
	}

	// The fill sits between the groove and the thumb: it covers the groove's minimum end and the
	// thumb has to stay legible on top of it. The *UV window* is what shrinks, not the rectangle
	// scaling the art - a wedge revealed by copying would be a squashed wedge, not a rising level.
	if (drawFill && fillSkin.has_value() && fillSkin->binding.texture != 0) {
		const float amount = glm::clamp(fraction(), 0.0f, 1.0f);
		const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
		const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
		ColouredTexturedQuad fillQuad;
		fillQuad.topLeft = minimum;
		fillQuad.bottomRight = maximum;
		fillQuad.uv[0] = fillSkin->uv[0];
		fillQuad.uv[1] = fillSkin->uv[1];
		if (sliderOrientation == SliderOrientation::Horizontal) {
			fillQuad.bottomRight.x = minimum.x + (maximum.x - minimum.x) * amount;
			fillQuad.uv[1].x = fillSkin->uv[0].x + (fillSkin->uv[1].x - fillSkin->uv[0].x) * amount;
		} else {
			// Bottom-up, like a level meter: the minimum end is the pixel-space bottom edge.
			fillQuad.topLeft.y = maximum.y - (maximum.y - minimum.y) * amount;
			fillQuad.uv[0].y = fillSkin->uv[1].y - (fillSkin->uv[1].y - fillSkin->uv[0].y) * amount;
		}
		const bool degenerate = fillQuad.bottomRight.x <= fillQuad.topLeft.x ||
			fillQuad.bottomRight.y <= fillQuad.topLeft.y;
		if (!degenerate) {
			fillQuad.binding = fillSkin->binding;
			fillQuad.colour = fillSkin->tint;
			if (!enabled) {
				fillQuad.colour *= glm::fvec4(0.55f, 0.55f, 0.55f, 0.75f);
			}
			renderer.render(fillQuad);
		}
	}

	// A discrete range's stops are its teeth. They are painted after the fill so the segmentation
	// stays visible, and before the thumb so the thumb still reads as the selected tooth. The
	// marker follows the thumb's *centre* travel, not the raw track edges, so the gem sits on the
	// tooth it selected. This is only the fallback look: a theme owns the art, while the stops
	// remain a value-model fact.
	if (range.discrete()) {
		const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
		const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
		const glm::fvec2 thumb = thumbSize();
		const float overhang = std::max(style.detentOverhang, 0.0f)
			* std::min(maximum.x - minimum.x, maximum.y - minimum.y);
		ColouredLine tooth;
		tooth.colour = enabled ? style.detent
			: style.detent * glm::fvec4(0.55f, 0.55f, 0.55f, 0.75f);
		tooth.thickness = std::max(style.detentThickness, 0.0f);
		for (std::size_t index = 0; index < range.stopCount(); ++index) {
			const float t = range.stopFraction(index);
			if (sliderOrientation == SliderOrientation::Horizontal) {
				const float x = minimum.x + thumb.x * 0.5f
					+ std::max(maximum.x - minimum.x - thumb.x, 0.0f) * t;
				if (detentSkin.has_value() && detentSkin->binding.texture != 0) {
					const float half = std::max(style.detentWidth, 1.0f) * 0.5f;
					drawSkin(renderer, *detentSkin,
						glm::fvec2(x - half, grooveTopLeft.y - overhang),
						glm::fvec2(x + half, grooveBottomRight.y + overhang),
						enabled ? glm::fvec4(1.0f) : glm::fvec4(0.55f, 0.55f, 0.55f, 0.75f));
				} else {
					tooth.position[0] = glm::fvec2(x, grooveTopLeft.y - overhang);
					tooth.position[1] = glm::fvec2(x, grooveBottomRight.y + overhang);
					renderer.render(tooth);
				}
			} else {
				const float y = minimum.y + thumb.y * 0.5f
					+ std::max(maximum.y - minimum.y - thumb.y, 0.0f) * (1.0f - t);
				if (detentSkin.has_value() && detentSkin->binding.texture != 0) {
					const float half = std::max(style.detentWidth, 1.0f) * 0.5f;
					drawSkin(renderer, *detentSkin,
						glm::fvec2(grooveTopLeft.x - overhang, y - half),
						glm::fvec2(grooveBottomRight.x + overhang, y + half),
						enabled ? glm::fvec4(1.0f) : glm::fvec4(0.55f, 0.55f, 0.55f, 0.75f));
				} else {
					tooth.position[0] = glm::fvec2(grooveTopLeft.x - overhang, y);
					tooth.position[1] = glm::fvec2(grooveBottomRight.x + overhang, y);
					renderer.render(tooth);
				}
			}
		}
	}

	if (!drawThumb) {
		return;
	}
	if (thumbSkin.has_value() && thumbSkin->binding.texture != 0) {
		const glm::fvec4 tint = enabled ? glm::fvec4(1.0f)
									   : glm::fvec4(0.55f, 0.55f, 0.55f, 0.75f);
		drawSkin(renderer, *thumbSkin, thumbTopLeft, thumbBottomRight, tint);
	} else {
		ColouredQuad quad;
		quad.topLeft = thumbTopLeft;
		quad.bottomRight = thumbBottomRight;
		quad.colour = thumbTint();
		renderer.render(quad);
	}
}

void Slider::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void Slider::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

void Slider::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
}

} // namespace Gui
} // namespace Lotte
