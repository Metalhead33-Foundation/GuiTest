#include <Lotte/Gui/LteProgressBar.hpp>
#include <Lotte/Gui/LteSkinDraw.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

ProgressBar::ProgressBar(ProgressOrientation orientation)
	: barOrientation(orientation)
{
}

void ProgressBar::setRange(float newMinimum, float newMaximum)
{
	rangeMinimum = std::min(newMinimum, newMaximum);
	rangeMaximum = std::max(newMinimum, newMaximum);
	setValue(storedValue);
}

void ProgressBar::setValue(float newValue)
{
	// A degenerate range collapses to its single value instead of dividing by zero in
	// `fraction()`; the same rule `Slider` documents.
	storedValue = rangeMaximum > rangeMinimum ? std::clamp(newValue, rangeMinimum, rangeMaximum)
											  : rangeMinimum;
}

float ProgressBar::fraction() const noexcept
{
	if (!(rangeMaximum > rangeMinimum)) {
		return 0.0f;
	}
	return (storedValue - rangeMinimum) / (rangeMaximum - rangeMinimum);
}

bool ProgressBar::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						  std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)state;
	(void)clicks;
	return false;
}

void ProgressBar::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float amount = std::clamp(fraction(), 0.0f, 1.0f);

	const auto draw = [&renderer](const glm::fvec2& quadTopLeft, const glm::fvec2& quadBottomRight,
								  const ThemeSkin& skin) {
		ColouredTexturedQuad quad;
		quad.topLeft = quadTopLeft;
		quad.bottomRight = quadBottomRight;
		quad.uv[0] = skin.uv[0];
		quad.uv[1] = skin.uv[1];
		quad.binding = skin.binding;
		quad.colour = skin.tint;
		renderer.render(quad);
	};
	const auto flat = [&renderer](const glm::fvec2& quadTopLeft,
								  const glm::fvec2& quadBottomRight, const glm::fvec4& colour) {
		ColouredQuad quad;
		quad.topLeft = quadTopLeft;
		quad.bottomRight = quadBottomRight;
		quad.colour = colour;
		renderer.render(quad);
	};

	const auto track = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::ProgressTrack, state())
		: std::nullopt;
	const auto fill = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::ProgressFill, state())
		: std::nullopt;

	if (track.has_value() && track->binding.texture != 0u) {
		// The track is a frame in miniature: nine quads keep its ends twice the size of its middle,
		// which a bar drawn as one quad never does.
		drawSkin(renderer, *track, minimum, maximum);
	} else {
		flat(minimum, maximum, style.track);
	}

	glm::fvec2 fillTopLeft = minimum;
	glm::fvec2 fillBottomRight = maximum;
	if (barOrientation == ProgressOrientation::Horizontal) {
		fillBottomRight.x = minimum.x + (maximum.x - minimum.x) * amount;
	} else {
		// Bottom-up: the fill grows from the bottom edge, which is the pixel-space maximum y.
		fillTopLeft.y = maximum.y - (maximum.y - minimum.y) * amount;
	}
	if (fillBottomRight.x <= fillTopLeft.x || fillBottomRight.y <= fillTopLeft.y) {
		return;
	}
	if (fill) {
		draw(fillTopLeft, fillBottomRight, *fill);
	} else {
		flat(fillTopLeft, fillBottomRight, style.fill);
	}
}

void ProgressBar::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void ProgressBar::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

void ProgressBar::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
	// TODO(indeterminate bars): a marquee mode is a quality tier, and it needs the frame clock the
	// GUI loop does not own yet.
}

} // namespace Gui
} // namespace Lotte
