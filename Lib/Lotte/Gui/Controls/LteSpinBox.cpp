#include <Lotte/Gui/Controls/LteSpinBox.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <system_error>
#include <type_traits>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Clamps a `double` into a type's own range before the conversion.
template <typename T>
T clampToDomain(double value)
{
	const double low = static_cast<double>(std::numeric_limits<T>::lowest());
	const double high = static_cast<double>(std::numeric_limits<T>::max());
	if (!(value > low)) {
		return std::numeric_limits<T>::lowest();
	}
	if (!(value < high)) {
		return std::numeric_limits<T>::max();
	}
	return static_cast<T>(value);
}

/// @brief The model for an integral type: rounds, clamps, and prints in any radix.
template <typename T>
class IntegralSpinBoxValue final : public SpinBoxValue {
public:
	explicit IntegralSpinBoxValue(T initial) : stored(initial) {}

	std::shared_ptr<SpinBoxValue> clone() const override
	{
		return std::make_shared<IntegralSpinBoxValue<T>>(stored);
	}
	double toDouble() const override { return static_cast<double>(stored); }
	void fromDouble(double value) override
	{
		// Round to nearest first: `1.6` in an integer spin box is 2, not 1.
		stored = clampToDomain<T>(std::nearbyint(value));
	}
	std::string format(int radix) const override
	{
		char buffer[64];
		const auto result = std::to_chars(buffer, buffer + sizeof(buffer), stored, radix);
		if (result.ec != std::errc()) {
			return std::string();
		}
		std::string digits(buffer, result.ptr);
		// A hexadecimal spin box says so in its text; decimal is the unprefixed default.
		if (radix == 16) {
			if (!digits.empty() && digits.front() == '-') {
				return "-0x" + digits.substr(1);
			}
			return "0x" + digits;
		}
		return digits;
	}
	bool parse(std::string_view text, int radix) override
	{
		std::string_view digits = text;
		bool negative = false;
		if (!digits.empty() && (digits.front() == '-' || digits.front() == '+')) {
			negative = digits.front() == '-';
			digits.remove_prefix(1);
		}
		if (radix == 16 && digits.size() >= 2 && digits[0] == '0'
			&& (digits[1] == 'x' || digits[1] == 'X')) {
			digits.remove_prefix(2);
		}
		if (digits.empty()) {
			return false;
		}
		std::string normalized;
		if (negative) {
			normalized.push_back('-');
		}
		normalized.append(digits);
		T parsed {};
		const auto result = std::from_chars(normalized.data(),
			normalized.data() + normalized.size(), parsed, radix);
		if (result.ec != std::errc() || result.ptr != normalized.data() + normalized.size()) {
			return false;
		}
		stored = parsed;
		return true;
	}

private:
	/** @brief The stored value. */
	T stored;
};

/// @brief The model for a floating-point type: decimal text, no radix.
template <typename T>
class FloatingSpinBoxValue final : public SpinBoxValue {
public:
	explicit FloatingSpinBoxValue(T initial) : stored(initial) {}

	std::shared_ptr<SpinBoxValue> clone() const override
	{
		return std::make_shared<FloatingSpinBoxValue<T>>(stored);
	}
	double toDouble() const override { return static_cast<double>(stored); }
	void fromDouble(double value) override { stored = clampToDomain<T>(value); }
	std::string format(int radix) const override
	{
		(void)radix; // a floating-point value has no radix; see the header
		char buffer[64];
		const auto result = std::to_chars(buffer, buffer + sizeof(buffer), stored);
		return result.ec == std::errc() ? std::string(buffer, result.ptr) : std::string();
	}
	bool parse(std::string_view text, int radix) override
	{
		(void)radix;
		T parsed {};
		const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
		if (result.ec != std::errc() || result.ptr != text.data() + text.size()) {
			return false;
		}
		stored = parsed;
		return true;
	}
	bool allowsFraction() const noexcept override { return true; }

private:
	/** @brief The stored value. */
	T stored;
};

/// @brief The model for a fixed-point type: exact decimal text, the reason the port happened.
template <typename container_t, container_t fraction_bits>
class FixedSpinBoxValue final
	: public SpinBoxValue {
	using value_type = Elv::Util::fixed_point<container_t, fraction_bits>;

public:
	// The raw container is stored, not the `fixed_point`: the type is a thin wrapper over its bits
	// and `from_raw` is the one constructor a caller can always rely on.
	explicit FixedSpinBoxValue(container_t raw) : stored(raw) {}

	std::shared_ptr<SpinBoxValue> clone() const override
	{
		return std::make_shared<FixedSpinBoxValue<container_t, fraction_bits>>(stored);
	}
	double toDouble() const override { return value_type::from_raw(stored).to_double(); }
	void fromDouble(double value) override
	{
		stored = value_type::from_double(value).to_raw();
	}
	std::string format(int radix) const override
	{
		(void)radix; // the exact expansion is base 10 by construction
		return value_type::from_raw(stored).to_exact_string();
	}
	bool parse(std::string_view text, int radix) override
	{
		(void)radix;
		// `from_exact_string` has no failure state: a string without digits is zero, which is the
		// documented behaviour of the conversion itself.
		stored = value_type::from_exact_string(text).to_raw();
		return true;
	}
	bool allowsFraction() const noexcept override { return true; }

private:
	/** @brief The stored value, as raw bits. */
	container_t stored;
};

} // namespace

template <typename T>
SpinBoxValuePtr makeSpinBoxValue(T initial)
{
	if constexpr (std::is_integral_v<T>) {
		return std::make_shared<IntegralSpinBoxValue<T>>(initial);
	} else if constexpr (std::is_floating_point_v<T>) {
		return std::make_shared<FloatingSpinBoxValue<T>>(initial);
	} else {
		return std::make_shared<FixedSpinBoxValue<typename T::container_type,
												  T::fraction_shifter>>(initial.to_raw());
	}
}

// The models are `detail` types in this translation unit; the factory is instantiated for the
// types the tree promises, which is what keeps the header free of the implementations.
template SpinBoxValuePtr makeSpinBoxValue<std::uint8_t>(std::uint8_t);
template SpinBoxValuePtr makeSpinBoxValue<std::int8_t>(std::int8_t);
template SpinBoxValuePtr makeSpinBoxValue<std::uint16_t>(std::uint16_t);
template SpinBoxValuePtr makeSpinBoxValue<std::int16_t>(std::int16_t);
template SpinBoxValuePtr makeSpinBoxValue<std::uint32_t>(std::uint32_t);
template SpinBoxValuePtr makeSpinBoxValue<std::int32_t>(std::int32_t);
template SpinBoxValuePtr makeSpinBoxValue<std::uint64_t>(std::uint64_t);
template SpinBoxValuePtr makeSpinBoxValue<std::int64_t>(std::int64_t);
template SpinBoxValuePtr makeSpinBoxValue<float>(float);
template SpinBoxValuePtr makeSpinBoxValue<double>(double);
template SpinBoxValuePtr makeSpinBoxValue<Elv::Util::fixed16>(Elv::Util::fixed16);
template SpinBoxValuePtr makeSpinBoxValue<Elv::Util::fixed32>(Elv::Util::fixed32);
template SpinBoxValuePtr makeSpinBoxValue<Elv::Util::fixed64>(Elv::Util::fixed64);

SpinBox::SpinBox(SpinBoxValuePtr model_)
	: model(std::move(model_))
{
	setFlag(true, WidgetStateFlag::Enabled);
	if (!model) {
		model = makeSpinBoxValue<int>(0);
	}
	stepUpButton.setCaptionText("+");
	stepDownButton.setCaptionText("-");
	// The frame is not a stop and neither are its buttons: the editor inside it is, which is the one
	// place a user can type. Three stops on one control would be three presses of Tab for one value.
	stepUpButton.setTabStop(false);
	stepDownButton.setTabStop(false);
	stepUpButton.clicked.connect([this](AbstractButton*) { stepUp(); });
	stepDownButton.clicked.connect([this](AbstractButton*) { stepDown(); });
	editorField.textChanged.connect([this](TextInput*, const std::string&) {
		commitFromEditor();
	});
	updateEditorFilter();
	refreshEditor();
}

void SpinBox::setValueModel(SpinBoxValuePtr newModel)
{
	if (!newModel) {
		return;
	}
	model = std::move(newModel);
	// The new domain may not share the old range, so the value is clamped into the range that is
	// currently in force rather than silently dropped.
	updateEditorFilter();
	commit(value());
	refreshEditor();
}

double SpinBox::value() const
{
	return model ? model->toDouble() : 0.0;
}

void SpinBox::setRange(double newMinimum, double newMaximum)
{
	rangeMinimum = std::min(newMinimum, newMaximum);
	rangeMaximum = std::max(newMinimum, newMaximum);
	commit(value());
	refreshEditor();
}

void SpinBox::setValue(double newValue)
{
	commit(newValue);
	refreshEditor();
}

void SpinBox::stepUp()
{
	commit(value() + (stepSize != 0.0 ? stepSize : 1.0));
	refreshEditor();
}

void SpinBox::stepDown()
{
	commit(value() - (stepSize != 0.0 ? stepSize : 1.0));
	refreshEditor();
}

void SpinBox::setRadix(int newRadix)
{
	numberRadix = std::clamp(newRadix, 2, 36);
	updateEditorFilter();
	refreshEditor();
}

void SpinBox::updateEditorFilter()
{
	const bool fraction = model && model->allowsFraction();
	// A floating-point model has no radix: its text stays decimal even if a caller asked for 16.
	const int radix = fraction ? 10 : numberRadix;
	editorField.setInputFilter([radix, fraction](std::string_view text) {
		return TextInput::isNumericCandidate(text, radix, fraction);
	});
}

void SpinBox::setEditable(bool value)
{
	editable = value;
	editorField.setReadOnly(!value);
}

void SpinBox::commit(double candidate)
{
	if (!model) {
		return;
	}
	double clamped = std::clamp(candidate, rangeMinimum, rangeMaximum);
	if (stepSize > 0.0) {
		// Snap to the grid that starts at the minimum, so `[0, 100]` with step 10 has 0, 10, ...
		const double steps = std::round((clamped - rangeMinimum) / stepSize);
		clamped = std::clamp(rangeMinimum + steps * stepSize, rangeMinimum, rangeMaximum);
	}
	const double before = model->toDouble();
	model->fromDouble(clamped);
	const double after = model->toDouble();
	if (after != before) {
		valueChanged(this, after);
	}
}

void SpinBox::commitFromEditor()
{
	if (updatingFromEditor || !model) {
		return;
	}
	if (!model->parse(editorField.text(), numberRadix)) {
		return;
	}
	// Re-run the range/step rules on the parsed value, but do not rewrite the text: the user may
	// still be typing, and replacing "007" with "7" under the caret is hostile. `commit()` is the
	// one place that emits `valueChanged`, so nothing is emitted twice.
	commit(model->toDouble());
}

void SpinBox::refreshEditor()
{
	if (!model) {
		return;
	}
	updatingFromEditor = true;
	editorField.setText(model->format(numberRadix));
	updatingFromEditor = false;
}

void SpinBox::layoutParts()
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec2 extent = maximum - minimum;
	// The button band is a fraction of the smaller side, clamped so it is still grabbable in a
	// 20 px row and does not eat the field in a tall one.
	const float band = std::clamp(std::min(extent.x, extent.y) * 0.28f, 10.0f,
								  std::max(extent.x, extent.y) * 0.5f);

	switch (orientation) {
	case SpinButtonOrientation::Right: {
		const float split = minimum.y + extent.y * 0.5f;
		editorField.setPosition(minimum, glm::fvec2(maximum.x - band, maximum.y));
		stepUpButton.setPosition(glm::fvec2(maximum.x - band, minimum.y),
								 glm::fvec2(maximum.x, split));
		stepDownButton.setPosition(glm::fvec2(maximum.x - band, split), maximum);
		break;
	}
	case SpinButtonOrientation::Left: {
		const float split = minimum.y + extent.y * 0.5f;
		editorField.setPosition(glm::fvec2(minimum.x + band, minimum.y), maximum);
		stepUpButton.setPosition(minimum, glm::fvec2(minimum.x + band, split));
		stepDownButton.setPosition(glm::fvec2(minimum.x, split),
								   glm::fvec2(minimum.x + band, maximum.y));
		break;
	}
	case SpinButtonOrientation::Top: {
		const float split = minimum.x + extent.x * 0.5f;
		editorField.setPosition(glm::fvec2(minimum.x, minimum.y + band), maximum);
		stepDownButton.setPosition(minimum, glm::fvec2(split, minimum.y + band));
		stepUpButton.setPosition(glm::fvec2(split, minimum.y),
								 glm::fvec2(maximum.x, minimum.y + band));
		break;
	}
	case SpinButtonOrientation::Bottom: {
		const float split = minimum.x + extent.x * 0.5f;
		editorField.setPosition(minimum, glm::fvec2(maximum.x, maximum.y - band));
		stepDownButton.setPosition(glm::fvec2(minimum.x, maximum.y - band),
								   glm::fvec2(split, maximum.y));
		stepUpButton.setPosition(glm::fvec2(split, maximum.y - band), maximum);
		break;
	}
	}
}

bool SpinBox::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					  std::uint8_t clicks)
{
	if (hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	layoutParts();
	const glm::fvec2 point = topLeft() + offset;
	for (Widget* part : { static_cast<Widget*>(&editorField), static_cast<Widget*>(&stepUpButton),
						  static_cast<Widget*>(&stepDownButton) }) {
		if (part->hidden() || !part->contains(point)) {
			continue;
		}
		return part->onClick(point - part->topLeft(), button, state, clicks);
	}
	return false;
}

Widget* SpinBox::focusTargetAt(const glm::fvec2& point)
{
	layoutParts();
	const glm::fvec2 position = topLeft() + point;
	for (Widget* part : { static_cast<Widget*>(&editorField), static_cast<Widget*>(&stepUpButton),
						  static_cast<Widget*>(&stepDownButton) }) {
		if (!part->hidden() && part->contains(position)) {
			if (Widget* target = part->focusTargetAt(position - part->topLeft())) {
				return target;
			}
		}
	}
	return nullptr;
}

void SpinBox::render(GuiRenderer& renderer)
{
	(void)renderer;
	if (hidden()) {
		return;
	}
	// The parts draw themselves (they are children of this node, so the render list visits them
	// after this call); all this has to do is keep their rectangles in sync with ours.
	layoutParts();
}

void SpinBox::iterateOverChildren(const ChildIterator& iterator)
{
	iterator(editorField);
	iterator(stepUpButton);
	iterator(stepDownButton);
}

void SpinBox::iterateOverChildren(const ConstChildIterator& iterator) const
{
	iterator(editorField);
	iterator(stepUpButton);
	iterator(stepDownButton);
}

void SpinBox::timedUpdate(float deltaSeconds)
{
	// The field blinks only while it has focus; forwarding every frame keeps it consistent with a
	// host that calls this once per frame.
	editorField.tick(deltaSeconds);
}

AccessibleRole SpinBox::accessibleRole() const noexcept
{
	return AccessibleRole::TextInput;
}

AccessibleInfo SpinBox::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	info.value = std::to_string(value());
	info.states |= editable ? AccessibleStateFlag::Editable : AccessibleStateFlag::ReadOnly;
	info.actions.push_back(AccessibleAction::Increment);
	info.actions.push_back(AccessibleAction::Decrement);
	return info;
}

bool SpinBox::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)row;
	(void)column;
	if (action == AccessibleAction::Increment) {
		stepUp();
		return true;
	}
	if (action == AccessibleAction::Decrement) {
		stepDown();
		return true;
	}
	return Widget::performAccessibleAction(action, row, column);
}

} // namespace Gui
} // namespace Lotte
