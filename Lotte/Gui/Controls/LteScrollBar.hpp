#ifndef LTESCROLLBAR_HPP
#define LTESCROLLBAR_HPP
/**
 * @file LteScrollBar.hpp
 * @brief A slider with a scroll bar's gesture: drag the thumb, page the groove.
 *
 * A scroll bar *is* a slider - the same groove, the same thumb, the same value model - with two
 * differences, and both are small enough to be a subclass rather than a second control:
 *
 * - its parts come from `ThemeElement::ScrollTrack` / `ScrollThumb` (one `setThemeElements` call),
 *   and
 * - a press on the **groove** pages towards the pointer instead of teleporting the thumb there;
 *   only a press on the thumb itself starts a drag. That is the one behaviour a user expects
 *   from a scroll bar and not from a volume slider.
 *
 * The bar owns no content and does not know what it scrolls: a @ref Lotte::Gui::ScrollArea binds
 * its range to the hidden extent and its value to the offset, exactly as it would with a slider.
 *
 * @section lte_scroll_bar_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the groove, thumb, drag and value model | `Slider` | a second scrollbar implementation |
 * | the clamp/snap arithmetic | `RangeValue` (`LteRangeValue.hpp`) | another rounding rule |
 * | the skins | `ThemeElement::ScrollTrack`/`ScrollThumb` | a private skin table |
 * | the page gesture | `Slider::fractionAt` + `thumbSizePixels` | a private copy of the mapping |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
#include <cstdint>

namespace Lotte {
namespace Gui {

/** @brief A scroll bar: a slider whose groove press pages. */
class MH_LOTTE_API ScrollBar : public Slider {
public:
	/** @brief A scroll bar reports the scroll-bar role over the slider value. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Creates a scroll bar, vertical by default (the usual case). */
	explicit ScrollBar(SliderOrientation orientation = SliderOrientation::Vertical);

	/**
	 * @brief Sets how much of the range one page covers.
	 * @param fraction Page size as a fraction of the range, clamped to `(0, 1]`.
	 *
	 * A `ScrollArea` sets this to `viewport / content`, which is what makes a page click move
	 * exactly one screenful.
	 */
	void setPageFraction(float fraction) noexcept;
	/** @brief Page size as a fraction of the range. */
	float pageFraction() const noexcept { return page; }

	/** @brief Moves towards the minimum by one page (a vertical bar's thumb goes up). */
	void pageUp();
	/** @brief Moves towards the maximum by one page. */
	void pageDown();

	/**
	 * @brief A press on the groove pages; a press on the thumb drags.
	 * @param offset Pointer position relative to @ref topLeft().
	 * @param button Backend mouse-button index; unused.
	 * @param state Zero for a release, non-zero for a press.
	 * @param clicks Click count of the event; unused.
	 * @return Always true: a scroll bar consumes the event.
	 */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;

private:
	/** @brief Length of the thumb along the track, as a fraction of the track. */
	float thumbFraction() const noexcept;

	/** @brief Page size as a fraction of the range. */
	float page = 0.9f;
	/** @brief True while a press that paged is still held, so its release does not jump. */
	bool paging = false;
};

} // namespace Gui
} // namespace Lotte

#endif // LTESCROLLBAR_HPP
