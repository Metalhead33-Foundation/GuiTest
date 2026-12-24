#ifndef LTESPINBOX_HPP
#define LTESPINBOX_HPP
/**
 * @file LteSpinBox.hpp
 * @brief A numeric editor: a type-erased value, an editable field and two step buttons.
 *
 * This is the composite the rest of the family was built for: **a spin box is a text field plus
 * two buttons** (@ref Lotte::Gui::TextInput + @ref Lotte::Gui::Button), and the only new thing is the *number* between
 * them. That number is the reason this header exists at all.
 *
 * @section lte_spinbox_one_class One spin box, not two
 *
 * Qt shipped `QSpinBox` (32-bit `int`) and `QDoubleSpinBox` (`double`), and the split is the
 * mistake this header refuses to copy: the *widget* is the same control, and only the value's
 * domain differs. A spin box therefore owns a @ref Lotte::Gui::SpinBoxValue - a type-erased number that
 * knows how to snap to its own domain, how to print itself in a radix and how to parse text back
 * - and `makeSpinBoxValue<T>()` covers every `T` the tree needs:
 *
 * | `T` | Domain notes |
 * |---|---|
 * | `std::uint8_t` ... `std::uint64_t` | integer, clamps and wraps the way the type does |
 * | `std::int8_t` ... `std::int64_t` | the same, signed |
 * | `float`, `double` | decimal; the radix is ignored for these |
 * | `Elv::Util::fixed_point<...>` | exact decimal text via `to_exact_string`/`from_exact_string` |
 *
 * A spin box never knows which one it holds - `value()`/`setValue()` speak `double`, and the
 * model is where the rounding to the real type happens. That is also how a spin box can drive an
 * `r128`-backed value later without a third widget class: a new @ref Lotte::Gui::SpinBoxValue subclass, not
 * a new control.
 *
 * @section lte_spinbox_editing Radix and editing
 *
 * `setRadix(10)` (the default) or `setRadix(16)` for hexadecimal, which is what an id or a flag
 * field wants. `setEditable(false)` makes the field read-only while leaving the step buttons
 * live, which is the "buttons only" variant; `setButtonOrientation()` moves the pair to the left,
 * right, top or bottom, which covers the horizontal -/+ arrangement and the ten-step variants
 * (a caller that wants +/-10 sets `setStep(10)`).
 *
 * @section lte_spinbox_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the editable field | `Gui::TextInput` (and its `KeyEvent` seam) | a second text buffer |
 * | the step arrows | `Gui::Button` | a second click handler |
 * | the numeric formatting | `std::to_chars`/`std::from_chars`, and `fixed_point::to_exact_string` | a hand-rolled number formatter |
 * | the type erasure | @ref Lotte::Gui::SpinBoxValue + `makeSpinBoxValue<T>()` | one widget class per arithmetic type |
 * | the value notification | `Elv::Util::Signal` | a callback list |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Math/ElvFixedPoint.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace Lotte {
namespace Gui {

/** @brief Where the two step buttons sit relative to the editable field. */
enum class SpinButtonOrientation : std::uint8_t {
	Right, /**< A column of two buttons on the right edge (the ordinary spin box). */
	Left,  /**< The same column on the left edge. */
	Top,   /**< A row of two buttons above the field. */
	Bottom /**< A row of two buttons below the field. */
};

/**
 * @brief A type-erased numeric value a @ref SpinBox edits.
 *
 * Implement this to give a spin box a numeric type the built-in models do not cover; the widget
 * only calls these five operations, so a domain with its own rounding rules stays inside the
 * model instead of leaking into the control.
 */
class SpinBoxValue {
public:
	/** @brief Releases the model through the interface. */
	virtual ~SpinBoxValue() = default;

	/** @brief Copies the model, so a spin box can be rebuilt without sharing state. */
	[[nodiscard]] virtual std::shared_ptr<SpinBoxValue> clone() const = 0;
	/** @brief The value as a `double`, for range checks and for the `valueChanged` signal. */
	[[nodiscard]] virtual double toDouble() const = 0;
	/** @brief Stores @p value, snapped to the domain and clamped to the type's range. */
	virtual void fromDouble(double value) = 0;
	/**
	 * @brief Formats the value.
	 * @param radix Numeric base, `2`-`36`; floating-point models print base 10 regardless.
	 */
	[[nodiscard]] virtual std::string format(int radix) const = 0;
	/**
	 * @brief Parses @p text into the value.
	 * @param text Digits, an optional sign, and (for decimal models) a fraction.
	 * @param radix Numeric base, `2`-`36`.
	 * @return False when nothing could be parsed; the model's value is then unchanged.
	 */
	virtual bool parse(std::string_view text, int radix) = 0;
	/** @brief True when the domain has a fractional part (a decimal point is meaningful). */
	[[nodiscard]] virtual bool allowsFraction() const noexcept { return false; }
};

/** @brief Shared-ownership handle of a @ref Lotte::Gui::SpinBoxValue. */
using SpinBoxValuePtr = std::shared_ptr<SpinBoxValue>;

/**
 * @brief Creates the model for a numeric type.
 * @tparam T `std::uint8_t`...`std::uint64_t`, `std::int8_t`...`std::int64_t`, `float`, `double`
 *         or `Elv::Util::fixed_point<...>`.
 * @param initial Value the model starts at.
 * @return The model, ready to hand to a @ref SpinBox.
 */
template <typename T>
[[nodiscard]] SpinBoxValuePtr makeSpinBoxValue(T initial = T {});

/**
 * @brief A numeric editor: an editable field, two step buttons and a type-erased value.
 *
 * The parts are children (`iterateOverChildren()` yields them), so the render list draws them in
 * z-order and the application's hit test can address them directly; the spin box also forwards
 * clicks that reach *it* to whichever part contains them, so a scene that only knows the topmost
 * widget still works.
 */
class MH_LOTTE_API SpinBox : public Widget {
public:
	/**
	 * @brief Creates a spin box over an `int` value of zero unless a model is supplied.
	 * @param model Value model; null creates `makeSpinBoxValue<int>()`.
	 */
	explicit SpinBox(SpinBoxValuePtr model = nullptr);

	/// @name Value
	///@{
	/** @brief The value model. */
	const SpinBoxValuePtr& valueModel() const noexcept { return model; }
	/**
	 * @brief Replaces the model and refreshes the field.
	 * @param newModel Model to adopt; null is ignored.
	 */
	void setValueModel(SpinBoxValuePtr newModel);
	/** @brief The current value as a `double`. */
	[[nodiscard]] double value() const;
	/** @brief Sets the value, clamped to the range and snapped to the step. */
	void setValue(double newValue);
	/** @brief Lower bound; defaults to the model's own lowest value. */
	double minimum() const noexcept { return rangeMinimum; }
	/** @brief Upper bound. */
	double maximum() const noexcept { return rangeMaximum; }
	/** @brief Replaces the bounds and re-clamps the value. */
	void setRange(double newMinimum, double newMaximum);
	/** @brief Amount one step adds or removes. */
	double step() const noexcept { return stepSize; }
	/** @brief Replaces the step; zero keeps the value on whole units. */
	void setStep(double newStep) noexcept { stepSize = newStep; }
	/** @brief Adds one step and emits @ref valueChanged when the value moves. */
	void stepUp();
	/** @brief Removes one step. */
	void stepDown();
	///@}

	/// @name Accessibility
	///@{
	AccessibleRole accessibleRole() const noexcept override;
	AccessibleInfo accessibleInfo() const override;
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	///@}

	/// @name Input and digits
	///@{
	/** @brief The numeric base used to format and parse the text (`10` or `16`). */
	int radix() const noexcept { return numberRadix; }
	/** @brief Replaces the base, clamped into `[2, 36]`, and refreshes the field. */
	void setRadix(int newRadix);
	/** @brief Whether the field accepts typing; the step buttons stay live either way. */
	bool isEditable() const noexcept { return editable; }
	/** @brief Makes the field read-only (buttons-only mode) or editable again. */
	void setEditable(bool value);
	/** @brief Where the step buttons sit. */
	SpinButtonOrientation buttonOrientation() const noexcept { return orientation; }
	/** @brief Moves the step buttons. */
	void setButtonOrientation(SpinButtonOrientation value) noexcept { orientation = value; }
	///@}

	/// @name Parts
	///@{
	/** @brief The editable field, composed by the spin box. */
	TextInput& editor() noexcept { return editorField; }
	/** @brief The editable field. */
	const TextInput& editor() const noexcept { return editorField; }
	/** @brief The button that adds a step. */
	Button& upButton() noexcept { return stepUpButton; }
	/** @brief The button that removes a step. */
	Button& downButton() noexcept { return stepDownButton; }
	/** @brief Recomputes the parts' rectangles from the spin box's own rectangle. */
	void layoutParts();
	///@}

	/// @name Widget
	///@{
	/** @brief Forwards the click to the part under @p offset. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Finds the editor or a step button under a widget-local point. */
	Lotte::Gui::Widget* focusTargetAt(const glm::fvec2& point) override;
	/** @brief Lays the parts out; they draw themselves through the render list. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields the editor, the up button and the down button, in that order. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the editor, the up button and the down button, in that order. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the new value whenever it changes. */
	Elv::Util::Signal<SpinBox*, double> valueChanged;

protected:
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Clamps to the range, snaps to the step and stores through the model. */
	void commit(double candidate);
	/** @brief Parses the field's text into the value. */
	void commitFromEditor();
	/** @brief Installs the candidate filter that matches the radix and domain. */
	void updateEditorFilter();
	/** @brief Rewrites the field's text from the model. */
	void refreshEditor();
	/** @brief Whether the editor is currently typing (guards against feedback). */
	bool updatingFromEditor = false;

	/** @brief The value. */
	SpinBoxValuePtr model;
	/** @brief Composed editable field. */
	TextInput editorField;
	/** @brief Composed step-up button. */
	Button stepUpButton;
	/** @brief Composed step-down button. */
	Button stepDownButton;
	/** @brief Lower bound. */
	double rangeMinimum = 0.0;
	/** @brief Upper bound. */
	double rangeMaximum = 100.0;
	/** @brief Step amount. */
	double stepSize = 1.0;
	/** @brief Formatting base. */
	int numberRadix = 10;
	/** @brief Whether the field accepts typing. */
	bool editable = true;
	/** @brief Where the step buttons sit. */
	SpinButtonOrientation orientation = SpinButtonOrientation::Right;
};

} // namespace Gui
} // namespace Lotte

#endif // LTESPINBOX_HPP
