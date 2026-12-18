#include <Lotte/Gui/Controls/LteScrollBar.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

ScrollBar::ScrollBar(SliderOrientation orientation)
	: Slider(orientation)
{
	// The only visual difference from a slider: the theme's scrollbar parts.
	setThemeElements(ThemeElement::ScrollTrack, ThemeElement::ScrollThumb);
	// A vertical scroll bar grows downwards; a vertical volume fader grows upwards.
	if (orientation == SliderOrientation::Vertical) {
		setVerticalInverted(true);
	}
}

void ScrollBar::setPageFraction(float fraction) noexcept
{
	page = std::clamp(fraction, 0.01f, 1.0f);
}

float ScrollBar::thumbFraction() const noexcept
{
	const glm::fvec2 extent = glm::max(size(), glm::fvec2(1.0f));
	const glm::fvec2 thumb = thumbSizePixels();
	const float along = orientation() == SliderOrientation::Vertical ? thumb.y / extent.y
																	 : thumb.x / extent.x;
	return std::clamp(along, 0.0f, 1.0f);
}

void ScrollBar::pageUp()
{
	const float span = maximum() - minimum();
	setValue(value() - page * span);
}

void ScrollBar::pageDown()
{
	const float span = maximum() - minimum();
	setValue(value() + page * span);
}

bool ScrollBar::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						std::uint8_t clicks)
{
	if (state != 0 && !pressed() && getFlag(WidgetStateFlag::Enabled)) {
		// A press inside the thumb's band starts a drag (the base class does the jump); a press
		// anywhere else on the groove pages *towards* the pointer, which is the scrollbar gesture
		// and the reason this class exists.
		const float target = fractionAt(offset);
		if (std::abs(target - fraction()) > thumbFraction() * 0.5f) {
			paging = true;
			if (target > fraction()) {
				pageDown();
			} else {
				pageUp();
			}
			return true;
		}
		return Slider::onClick(offset, button, state, clicks);
	}
	if (paging) {
		// The release of a page press must not jump the thumb to where the pointer is; the page
		// scroll already happened on the press.
		paging = false;
		return true;
	}
	return Slider::onClick(offset, button, state, clicks);
}

AccessibleRole ScrollBar::accessibleRole() const noexcept
{
	return AccessibleRole::ScrollBar;
}

} // namespace Gui
} // namespace Lotte
