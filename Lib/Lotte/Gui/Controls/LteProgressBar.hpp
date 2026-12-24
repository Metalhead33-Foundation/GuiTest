#ifndef LTEPROGRESSBAR_HPP
#define LTEPROGRESSBAR_HPP
/**
 * @file LteProgressBar.hpp
 * @brief A display-only completion bar: a track, a fill and a fraction.
 *
 * The simplest control in the set, and deliberately not a `Slider`: a progress bar has no input,
 * no thumb and no drag, and giving it one would be the "second slider with the interaction
 * removed" that `docs/REUSE.md` warns about. What it does share with the slider is the *range
 * arithmetic* - a value in `[min, max]` and the fraction that places the fill - and the two
 * agree on the conventions that matter: a vertical bar fills **bottom-up**, exactly like a
 * vertical slider grows upward.
 *
 * @section lte_progressbar_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | geometry and visibility | `Gui::Widget` | a second node base |
 * | the track and fill quads | `GuiRenderer::render(const ColouredQuad&)` | a bar-specific draw call |
 * | the theme skins | `Theme::skin(ThemeElement::ProgressTrack/ProgressFill)` | a private skin table |
 * | the range clamp | the same `std::clamp` rule `Slider::setValue` documents | a second clamp with different edge cases |
 *
 * The percentage caption is *composed*, not built in: put a @ref Lotte::Gui::Label next to the bar and update
 * it from your own frame loop, or use the `Gfx::ColorGrading`-style "reference + test" approach
 * this tree uses for numbers. A progress bar that formatted its own text would own a number
 * format, and the spin box is the one control that may own that.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstdint>

namespace Lotte {
namespace Gui {

/** @brief Direction a @ref Lotte::Gui::ProgressBar fills in. */
enum class ProgressOrientation : std::uint8_t {
	Horizontal, /**< Fills left to right. */
	Vertical    /**< Fills bottom to top, like a level meter. */
};

/** @brief The look a progress bar falls back to when no theme skin covers it. */
struct ProgressBarStyle {
	/** @brief Track fill when unthemed. */
	glm::fvec4 track { 0.12f, 0.14f, 0.19f, 1.0f };
	/** @brief Filled portion when unthemed. */
	glm::fvec4 fill { 0.55f, 0.70f, 0.35f, 1.0f };
	/** @brief Width of the marquee band as a fraction of the track. */
	float marqueeWidth = 0.30f;
};

/** @brief A bar whose filled length is a fraction of its range. */
class MH_LOTTE_API ProgressBar : public Widget {
public:
	/** @brief Creates a bar over `[0, 1]` with the value at the minimum. */
	explicit ProgressBar(ProgressOrientation orientation = ProgressOrientation::Horizontal);

	/// @name Value
	///@{
	/** @brief Replaces the range and clamps the current value into it. */
	void setRange(float newMinimum, float newMaximum);
	/** @brief Value at fraction 0. */
	float minimum() const noexcept { return rangeMinimum; }
	/** @brief Value at fraction 1. */
	float maximum() const noexcept { return rangeMaximum; }
	/** @brief Sets the value, clamped into the range. */
	void setValue(float newValue);
	/** @brief The current value. */
	float value() const noexcept { return storedValue; }
	/** @brief Position of the fill's end in `[0, 1]`. */
	float fraction() const noexcept;
	/** @brief True when the bar shows a moving indeterminate band instead of a fraction. */
	bool marquee() const noexcept { return marqueeMode; }
	/** @brief Enables the marquee; the stored value is kept but not drawn. */
	void setMarquee(bool enabled) noexcept;
	/** @brief Marquee travel per second, in track widths. */
	float marqueeSpeed() const noexcept { return marqueeRate; }
	/** @brief Replaces the marquee speed; negative values clamp to zero. */
	void setMarqueeSpeed(float value) noexcept { marqueeRate = value > 0.0f ? value : 0.0f; }
	/** @brief Current marquee position in `[0, 1]`. */
	float marqueePhase() const noexcept { return marqueePosition; }
	/** @brief Advances the marquee by @p deltaSeconds (the host's frame clock). */
	void advance(float deltaSeconds) { timedUpdate(deltaSeconds); }
	///@}

	/// @name Appearance
	///@{
	/** @brief Direction the bar fills in. */
	ProgressOrientation orientation() const noexcept { return barOrientation; }
	/** @brief Replaces the direction. */
	void setOrientation(ProgressOrientation value) noexcept { barOrientation = value; }
	/** @brief The fallback colours. */
	const ProgressBarStyle& progressStyle() const noexcept { return style; }
	/** @brief Replaces the fallback colours. */
	void setProgressStyle(const ProgressBarStyle& value) noexcept { style = value; }
	/** @brief The theme the bar draws through, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	/** @brief Draws through a theme's track and fill skins; null restores @ref progressStyle. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	///@}

	/// @name Accessibility
	///@{
	/** @brief ProgressBar role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Fraction as a percentage value; Busy while the marquee runs. */
	AccessibleInfo accessibleInfo() const override;
	///@}

	/// @name Widget
	///@{
	/** @brief Display-only: a click is not consumed. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Draws the track and then the fill. */
	void render(GuiRenderer& renderer) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

protected:
	/** @brief No animation yet; an indeterminate/marquee mode is a later quality tier. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Value at fraction 0. */
	float rangeMinimum = 0.0f;
	/** @brief Value at fraction 1. */
	float rangeMaximum = 1.0f;
	/** @brief The stored, already clamped value. */
	float storedValue = 0.0f;
	/** @brief Direction the bar fills in. */
	ProgressOrientation barOrientation = ProgressOrientation::Horizontal;
	/** @brief True for the indeterminate marquee. */
	bool marqueeMode = false;
	/** @brief Marquee travel per second. */
	float marqueeRate = 0.35f;
	/** @brief Marquee position in `[0, 1]`. */
	float marqueePosition = 0.0f;
	/** @brief Fallback colours. */
	ProgressBarStyle style;
	/** @brief Theme the bar draws through, or null. */
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEPROGRESSBAR_HPP
