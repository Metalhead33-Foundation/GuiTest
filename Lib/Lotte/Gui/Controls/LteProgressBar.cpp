#include <Lotte/Gui/Controls/LteProgressBar.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <algorithm>
#include <cmath>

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

void ProgressBar::setMarquee(bool enabled) noexcept
{
	marqueeMode = enabled;
	if (enabled) {
		marqueePosition = 0.0f;
	}
}

void ProgressBar::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float amount = std::clamp(fraction(), 0.0f, 1.0f);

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
	if (marqueeMode) {
		const float band = glm::clamp(style.marqueeWidth, 0.02f, 1.0f);
		if (barOrientation == ProgressOrientation::Horizontal) {
			const float travel = (maximum.x - minimum.x) * (1.0f - band);
			fillTopLeft.x = minimum.x + travel * marqueePosition;
			fillBottomRight.x = fillTopLeft.x + (maximum.x - minimum.x) * band;
		} else {
			const float travel = (maximum.y - minimum.y) * (1.0f - band);
			fillBottomRight.y = maximum.y - travel * marqueePosition;
			fillTopLeft.y = fillBottomRight.y - (maximum.y - minimum.y) * band;
		}
	} else if (barOrientation == ProgressOrientation::Horizontal) {
		fillBottomRight.x = minimum.x + (maximum.x - minimum.x) * amount;
	} else {
		// Bottom-up: the fill grows from the bottom edge, which is the pixel-space maximum y.
		fillTopLeft.y = maximum.y - (maximum.y - minimum.y) * amount;
	}
	if (fillBottomRight.x <= fillTopLeft.x || fillBottomRight.y <= fillTopLeft.y) {
		return;
	}
	if (fill) {
		// A fill skin may carry caps or a bevel; the shared slicer keeps those authored when the
		// destination grows, and a plain fill still draws exactly one quad.
		drawSkin(renderer, *fill, fillTopLeft, fillBottomRight);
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
	if (hidden() || !marqueeMode || marqueeRate <= 0.0f) {
		return;
	}
	marqueePosition = std::fmod(marqueePosition + deltaSeconds * marqueeRate, 1.0f);
}

AccessibleRole ProgressBar::accessibleRole() const noexcept
{
	return AccessibleRole::ProgressBar;
}

AccessibleInfo ProgressBar::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	const int percent = static_cast<int>(fraction() * 100.0f + 0.5f);
	info.value = std::to_string(percent) + "%";
	if (marquee()) {
		info.states |= AccessibleStateFlag::Busy;
	}
	return info;
}

} // namespace Gui
} // namespace Lotte
