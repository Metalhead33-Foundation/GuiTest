#include "Lotte/Gui/Controls/LteAbstractSlider.hpp"
#include <utility>

namespace Lotte {
namespace Gui {

void AbstractSlider::setRange(float newMinimum, float newMaximum, float newStep)
{
	const float before = range.value();
	range.setRange(newMinimum, newMaximum, newStep);
	if (range.value() != before) {
		valueChanged(range.value());
	}
}

void AbstractSlider::setValue(float newValue)
{
	if (range.setValue(newValue)) {
		valueChanged(range.value());
	}
}

void AbstractSlider::setStops(std::vector<float> values)
{
	const float before = range.value();
	range.setStops(std::move(values));
	if (range.value() != before) {
		valueChanged(range.value());
	}
}

void AbstractSlider::clearStops()
{
	const float before = range.value();
	range.clearStops();
	if (range.value() != before) {
		valueChanged(range.value());
	}
}

AccessibleRole AbstractSlider::accessibleRole() const noexcept
{
	return AccessibleRole::Slider;
}

AccessibleInfo AbstractSlider::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	info.value = std::to_string(value());
	info.actions.push_back(AccessibleAction::Increment);
	info.actions.push_back(AccessibleAction::Decrement);
	return info;
}

bool AbstractSlider::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)row;
	(void)column;
	if (action == AccessibleAction::Increment || action == AccessibleAction::Decrement) {
		// A continuous slider has no step of its own; one percent of the range is the increment
		// a screen reader's "raise" gesture can reasonably mean.
		const float delta = step() > 0.0f ? step() : (maximum() - minimum()) / 100.0f;
		setValue(action == AccessibleAction::Increment ? value() + delta : value() - delta);
		return true;
	}
	return Widget::performAccessibleAction(action, row, column);
}

} // namespace Gui
} // namespace Lotte
