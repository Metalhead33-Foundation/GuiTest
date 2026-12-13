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

} // namespace Gui
} // namespace Lotte
