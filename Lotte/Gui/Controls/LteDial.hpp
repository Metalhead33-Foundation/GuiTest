#ifndef LTEDIAL_HPP
#define LTEDIAL_HPP
/**
 * @file LteDial.hpp
 * @brief A rotary range control: an angle in, a value out.
 *
 * The dial is the second control built on @ref Lotte::Gui::RangeValue (the slider is the first),
 * and the only one whose input is an *angle* rather than a distance. Everything else is the
 * pattern the family shares: a value inside a range, a press that sets the value and starts a
 * drag, `onPointerMove` that keeps following, a `valueChanged` signal that only fires on a real
 * change, and a fallback look that a theme skin replaces.
 *
 * @section lte_dial_angles Angles are screen angles
 *
 * `DialStyle::startAngle` and `DialStyle::endAngle` are radians in **screen space**: `0` points
 * right and the angle grows clockwise, because the pixel `y` axis points down. The default is a
 * 270-degree sweep from 7:30 to 4:30 (135 to 405 degrees), which leaves the usual 90-degree gap
 * at the bottom. A pointer in the gap snaps to the nearer end instead of jumping across the
 * circle, so dragging past an end never flips the value.
 *
 * @section lte_dial_geometry What the fallback draws
 *
 * A face quad (the theme's `ThemeElement::Dial` skin is what makes it round), an optional fallback
 * ring, tick lines and a needle from the centre. Nothing is invented: ticks, ring and needle are
 * `ColouredLine`s, which the GUI renderer already batches.
 *
 * @section lte_dial_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the clamp/snap model | `RangeValue` (`LteRangeValue.hpp`) | a third copy of the rounding rule |
 * | the notifications | `Elv::Util::Signal` | another observer |
 * | the geometry vocabulary | `GuiRenderer::render(const ColouredQuad&)` / `(const ColouredLine&)` | a polygon type |
 * | geometry and state | `Gui::Widget` | a second widget base |
 * | the skin | `Theme::skin(ThemeElement::Dial, state)` | a private lookup |
 *
 * @section lte_dial_todos Deferred
 *
 * Wrap-around dials (a compass that keeps turning), a knob grab that follows angular velocity,
 * and labels under the ticks (they need the painter seam and a layout the dial does not own).
 * None of them is structural.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteRangeValue.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The look a dial falls back to when no theme skin covers it. */
struct DialStyle {
	/** @brief Face fill when idle. */
	glm::fvec4 face { 0.16f, 0.18f, 0.23f, 1.0f };
	/** @brief Face fill while hovered. */
	glm::fvec4 faceHover { 0.21f, 0.24f, 0.30f, 1.0f };
	/** @brief Face fill when disabled. */
	glm::fvec4 faceDisabled { 0.15f, 0.15f, 0.16f, 0.60f };
	/** @brief Tick line colour. */
	glm::fvec4 ticks { 0.55f, 0.58f, 0.62f, 1.0f };
	/** @brief Needle colour. */
	glm::fvec4 pointer { 0.95f, 0.90f, 0.75f, 1.0f };
	/** @brief Angle of the minimum, radians in screen space (`0` right, clockwise positive). */
	float startAngle = 2.3561945f; // 135 degrees, 7:30
	/** @brief Angle of the maximum; larger than @ref startAngle to travel clockwise. */
	float endAngle = 7.0685835f; // 405 degrees, 4:30
	/** @brief Where the needle starts, as a fraction of the radius. */
	float pointerInset = 0.15f;
	/** @brief Where the needle ends, as a fraction of the radius. */
	float pointerLength = 0.80f;
	/** @brief Needle width in pixels. */
	float pointerThickness = 3.0f;
	/** @brief Radius of the tick ring, as a fraction of the shorter half-extent. */
	float tickRadius = 0.92f;
	/** @brief Tick length, as a fraction of the radius. */
	float tickLength = 0.09f;
	/** @brief Number of tick lines; `0` draws none. With explicit stops, one tick per stop. */
	int tickCount = 9;
	/** @brief Tick width in pixels. */
	float tickThickness = 1.0f;
	/**
	 * @brief Fallback ring colour.
	 *
	 * The ring is what makes an unthemed or gem-faced dial read as a rotary control; a theme
	 * still owns the face art. Set @ref ringSegments to `0` to omit it.
	 */
	glm::fvec4 ring { 0.55f, 0.58f, 0.62f, 0.55f };
	/** @brief Ring radius, as a fraction of the dial radius. */
	float ringRadius = 0.98f;
	/** @brief Ring line thickness in pixels. */
	float ringThickness = 1.0f;
	/** @brief Number of line segments in the fallback ring; `0` omits it. */
	int ringSegments = 48;
};

/** @brief A rotary control: the pointer's angle around the centre selects the value. */
class MH_LOTTE_API Dial : public Widget {
public:
	/** @brief Creates a dial over `[0, 1]`, at the minimum, with the default look. */
	explicit Dial(DialStyle style = {});

	/// @name Range and value
	///@{
	/** @brief Replaces the range and snaps the current value into it. */
	void setRange(float newMinimum, float newMaximum, float newStep = 0.0f);
	/** @brief Value at fraction 0 (the minimum angle). */
	float minimum() const noexcept { return range.minimum; }
	/** @brief Value at fraction 1 (the maximum angle). */
	float maximum() const noexcept { return range.maximum; }
	/** @brief Snap granularity; `0` means continuous. */
	float step() const noexcept { return range.step; }
	/** @brief Sets the value, clamped and snapped; emits @ref valueChanged on a real change. */
	void setValue(float newValue);
	/** @brief The current value. */
	float value() const noexcept { return range.value(); }
	/** @brief Position of the needle in `[0, 1]`. */
	float fraction() const noexcept { return range.fraction(); }
	/** @brief The value at @p fraction, snapped like @ref setValue. */
	float valueAtFraction(float fractionOfValue) const
	{
		return range.valueAtFraction(fractionOfValue);
	}
	/** @brief The shared model, for a caller that wants it without the widget. */
	const RangeValue& rangeValue() const noexcept { return range; }
	/**
	 * @brief Replaces the continuous range with explicit stops.
	 * @param values Values in any order; sorted and de-duplicated by @ref RangeValue.
	 *
	 * The dial and the slider share this model: a stopped dial is the gear-like form, with its
	 * needle only on a permitted value and one tick at every stop. A theme can render the teeth,
	 * but the set of legal values stays in the value model.
	 */
	void setStops(std::vector<float> values);
	/** @brief Removes the explicit stops and returns to the current continuous range. */
	void clearStops();
	/** @brief True when the dial snaps to an explicit stop list. */
	bool discrete() const noexcept { return range.discrete(); }
	/** @brief Number of explicit stops; zero for a continuous dial. */
	std::size_t stopCount() const noexcept { return range.stopCount(); }
	/** @brief The fraction of stop @p index. */
	float stopFraction(std::size_t index) const noexcept { return range.stopFraction(index); }
	///@}

	/// @name Geometry
	///@{
	/** @brief True while a press that landed inside is still held (the drag is live). */
	bool isDown() const noexcept { return getFlag(WidgetStateFlag::Clicked); }
	/** @brief Centre of the dial in window pixels. */
	[[nodiscard]] glm::fvec2 centre() const noexcept;
	/** @brief Radius used by the needle and the tick ring, in pixels. */
	[[nodiscard]] float radius() const noexcept;
	/**
	 * @brief The fraction a pointer at @p offset selects.
	 * @param offset Pointer position relative to @ref topLeft().
	 * @return Position in `[0, 1]`; a pointer in the bottom gap snaps to the nearer end.
	 */
	[[nodiscard]] float fractionAt(const glm::fvec2& offset) const noexcept;
	/** @brief The needle's tip in window pixels. */
	[[nodiscard]] glm::fvec2 pointerTip() const noexcept;
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const DialStyle& dialStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look. */
	void setDialStyle(const DialStyle& value) noexcept { style = value; }
	/** @brief The theme the dial draws through, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	/** @brief Draws the face through a `Dial` skin; null restores @ref dialStyle. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	///@}

	/// @name Widget
	///@{
	/** @brief A press jumps to that angle and starts a drag. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Follows the pointer while the dial is held. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Draws the face, the ticks and the needle. */
	void render(GuiRenderer& renderer) override;
	/** @brief A dial answers the arrows, so it is a Tab stop. */
	bool selectable() const noexcept override { return true; }
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the new value whenever it changes. */
	Elv::Util::Signal<float> valueChanged;

protected:
	/** @brief No animation; a knob that eases to its value is a quality tier. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Screen angle of @p offset around the centre, radians in `[0, 2pi)`. */
	float angleAt(const glm::fvec2& offset) const noexcept;
	/** @brief The angle that corresponds to @p fraction. */
	float angleForFraction(float fractionOfValue) const noexcept;
	/** @brief Face colour for the current state. */
	glm::fvec4 faceColour() const noexcept;

	/** @brief The shared range model. */
	RangeValue range;
	/** @brief Fallback look. */
	DialStyle style;
	/** @brief Theme the dial draws through, or null. */
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEDIAL_HPP
