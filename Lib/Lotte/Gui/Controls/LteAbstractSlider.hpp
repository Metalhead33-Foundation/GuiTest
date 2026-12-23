#ifndef LTEABSTRACTSLIDER_HPP
#define LTEABSTRACTSLIDER_HPP
/**
 * @file LteAbstractSlider.hpp
 * @brief The shared value model and change signal of every range control.
 *
 * `Slider` and `Dial` differ in their gesture and their painting, not in what a value is. This
 * base owns the one `RangeValue`, the clamp/snap/stop rules and the `valueChanged` signal; its
 * subclasses own the pointer mapping, the drag and the theme look. That is the split the
 * range-control family needed: a scroll bar can be a slider subclass, and a dial never has to
 * duplicate the stop arithmetic.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteRangeValue.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <cstddef>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief A widget whose value lives inside a @ref RangeValue. */
class MH_LOTTE_API AbstractSlider : public Widget {
public:
	/** @brief Releases the range model. */
	~AbstractSlider() override = default;

	/// @name Range and value
	///@{
	/** @brief Replaces the continuous range and clamps the current value. */
	void setRange(float newMinimum, float newMaximum, float newStep = 0.0f);
	/** @brief Value at fraction 0. */
	float minimum() const noexcept { return range.minimum; }
	/** @brief Value at fraction 1. */
	float maximum() const noexcept { return range.maximum; }
	/** @brief Snap granularity; `0` means continuous. */
	float step() const noexcept { return range.step; }
	/** @brief The shared clamp-and-snap model. */
	const RangeValue& rangeValue() const noexcept { return range; }
	/** @brief Sets the value; emits @ref valueChanged only on a real change. */
	void setValue(float newValue);
	/** @brief The current value. */
	float value() const noexcept { return range.value(); }
	/** @brief Position of the value in `[0, 1]`. */
	float fraction() const noexcept { return range.fraction(); }
	/** @brief The value at @p fraction, snapped like @ref setValue. */
	float valueAtFraction(float fractionOfValue) const
	{
		return range.valueAtFraction(fractionOfValue);
	}
	/** @brief Replaces the range with explicit stops; see @ref RangeValue::setStops. */
	void setStops(std::vector<float> values);
	/** @brief Removes explicit stops, keeping the current continuous range. */
	void clearStops();
	/** @brief True when the value may only land on an explicit stop. */
	bool discrete() const noexcept { return range.discrete(); }
	/** @brief Number of explicit stops; zero for a continuous range. */
	std::size_t stopCount() const noexcept { return range.stopCount(); }
	/** @brief The fraction of stop @p index. */
	float stopFraction(std::size_t index) const noexcept { return range.stopFraction(index); }
	///@}

	/// @name Accessibility
	///@{
	/** @brief Slider role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Slider role, value as text, Increment and Decrement. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief Increment and Decrement move the value by one @ref step(). */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	///@}

	/** @brief Emitted with the new value whenever it changes. */
	Elv::Util::Signal<float> valueChanged;

protected:
	/** @brief No direct construction; the subclasses own their widget state. */
	AbstractSlider() = default;
	/** @brief The shared range model, available to the gesture implementation. */
	RangeValue range;

private:
	/** @brief Clamps and snaps a candidate value. */
	float normalise(float candidate) const { return range.normalise(candidate); }
};

} // namespace Gui
} // namespace Lotte

#endif // LTEABSTRACTSLIDER_HPP
