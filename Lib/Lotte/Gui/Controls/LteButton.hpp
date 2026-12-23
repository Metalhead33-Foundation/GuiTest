#ifndef LTEBUTTON_HPP
#define LTEBUTTON_HPP
/**
 * @file LteButton.hpp
 * @brief `AbstractButton` (the interaction machine) and `Button` (its first face).
 *
 * Almost everything the user can *act on* is a button. A check box is a button with a glyph and
 * a label, a radio button is a check box that clears its siblings, a combo box is a button that
 * opens a list, a spin box's arrows are buttons, and a tab is a button that shows a page. That
 * is why the interaction lives in an abstract base - press, release, click, hover, checkable,
 * exclusive - and the *look* is a virtual function: a subclass decides what a button's face is,
 * and every control above this line inherits the state machine instead of re-deriving where a
 * click counts.
 *
 * @section lte_button_states What the state bits mean here
 *
 * | `WidgetStateFlag` | Meaning on a button |
 * |---|---|
 * | `Enabled` | Accepts input and draws normally; a new button starts enabled |
 * | `Clicked` | The primary button is **held down** on this widget (`isDown()`) |
 * | `InMouseFocus` | The pointer is over it (`isHovered()`) |
 *
 * The check state is deliberately *not* one of those bits: a tri-state control cannot be
 * expressed in one bit, and "checked" has to survive a pointer leaving. It is
 * @ref Lotte::Gui::ButtonCheckState, with its own signal.
 *
 * @section lte_button_parts The three parts, each overridable
 *
 * 1. **`paintFace()`** - the background. Empty in `AbstractButton` (so a bare abstract button is
 *    a text-only button), a themed or flat quad in `Button`, a glyph box in `CheckBox`.
 * 2. **`paintContent()`** - the foreground. The default paints @ref Lotte::Gui::AbstractButton::caption; subclasses draw a
 *    glyph first and then call it.
 * 3. **@ref Lotte::Gui::AbstractButton::caption** - a real @ref Lotte::Gui::Label, owned by the button (composition, not a second text
 *    path). Its rectangle is recomputed from the button's on every render, so moving or resizing
 *    the button moves its text with no extra bookkeeping.
 *
 * @section lte_button_click When `clicked` is emitted
 *
 * On the **release**, and only when the release lands inside the widget - the desktop
 * convention, and the one that lets a user change their mind by dragging off. A checkable
 * button toggles *before* `clicked` is emitted, so a slot connected to either signal sees the
 * same state. `pressed`/`released` bracket the physical press for callers that want it.
 *
 * @section lte_button_flexibility The knobs the class exists for
 *
 * - **`setHoverHighlights(false)`** - the user's "not every button changes its texture when
 *   hovered". The hover signal still fires; only the *paint* stops reacting.
 * - **`setCheckable(true)`** - a button that keeps its state (a textless check box).
 * - **`setAutoExclusive(true)`** - checking it unchecks its siblings; @ref Lotte::Gui::RadioGroup drives
 *   this through the `toggled` signal rather than through a sibling list.
 * - **`setTristate(true)`** - Unchecked -> Checked -> PartiallyChecked -> Unchecked.
 * - **`setTheme(theme, element)`** - the face and the caption styling come from the theme when
 *   it answers, and from @ref Lotte::Gui::ButtonStyle when it does not (the rule `Slider` already follows).
 *
 * @section lte_button_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | geometry, visibility, hover/press bits | `Gui::Widget` | a second node base |
 * | the notifications | `Elv::Util::Signal` (`ElvSignal.hpp`) | another signal type |
 * | the face and glyph quads | `GuiRenderer::render(const ColouredQuad&)` / skins | a button-only draw path |
 * | the caption | `Gui::Label` (and its `TextPainter` seam) | a text field inside the button |
 * | the theme contract | `Theme`, `ThemeElement`, `ThemeSkin` | a private skin lookup |
 *
 * @section lte_button_todos Deferred, on purpose
 *
 * Keyboard activation (Space/Enter on a focused button) waits for the focus router, which does
 * not exist yet; the pointer path is complete. Animated state textures are the label/animation
 * TODO. A default button (the one Enter activates in a dialog) is a dialog concern.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>

namespace Lotte {
namespace Gui {

/** @brief Check state of a checkable button. */
enum class ButtonCheckState : std::uint8_t {
	Unchecked,       /**< Off. */
	Checked,         /**< On; the "clicked" state of a toggle. */
	PartiallyChecked /**< Mixed; only reachable when the button is tri-state. */
};

/**
 * @brief The look a button falls back to when no theme skin covers it.
 *
 * A `drawFace` of false makes the button invisible except for its caption, which is the
 * clickable-text case - it keeps the whole interaction machine without pretending to be a
 * framed control.
 */
struct ButtonStyle {
	/** @brief Face fill when idle and enabled. */
	glm::fvec4 face { 0.20f, 0.22f, 0.28f, 1.0f };
	/** @brief Face fill while hovered. */
	glm::fvec4 faceHover { 0.26f, 0.29f, 0.36f, 1.0f };
	/** @brief Face fill while held down. */
	glm::fvec4 facePressed { 0.14f, 0.16f, 0.21f, 1.0f };
	/** @brief Face fill when checked. */
	glm::fvec4 faceChecked { 0.30f, 0.34f, 0.44f, 1.0f };
	/** @brief Face fill when disabled. */
	glm::fvec4 faceDisabled { 0.16f, 0.16f, 0.18f, 0.60f };
	/** @brief Caption colour when idle and enabled. */
	glm::fvec4 text { 0.92f, 0.93f, 0.95f, 1.0f };
	/** @brief Caption colour while hovered. */
	glm::fvec4 textHover { 1.0f, 1.0f, 1.0f, 1.0f };
	/** @brief Caption colour when disabled. */
	glm::fvec4 textDisabled { 0.55f, 0.55f, 0.58f, 1.0f };
	/** @brief Inner padding between the face and the caption, in pixels. */
	glm::fvec2 contentPadding { 6.0f, 2.0f };
	/** @brief Whether @ref Lotte::Gui::Button paints a face at all. */
	bool drawFace = true;
};

/**
 * @brief The interaction machine every clickable control inherits.
 *
 * Not copyable (the signals are not), like every other widget: hold a control through
 * `std::shared_ptr`, or by value in a container that never moves it.
 */
class MH_LOTTE_API AbstractButton : public Widget {
public:
	/** @brief Notification carrying the button. */
	using ButtonSignal = Elv::Util::Signal<AbstractButton*>;
	/** @brief Notification carrying the button and the new checked flag. */
	using ToggledSignal = Elv::Util::Signal<AbstractButton*, bool>;
	/** @brief Notification carrying the button and the new check state. */
	using CheckStateSignal = Elv::Util::Signal<AbstractButton*, ButtonCheckState>;

	/** @brief Creates an enabled, unchecked, non-checkable button. */
	explicit AbstractButton(ButtonStyle style = {});

	/// @name Interaction
	///@{
	/** @brief True while a press that started inside is still held. */
	bool isDown() const noexcept { return getFlag(WidgetStateFlag::Clicked); }
	/** @brief True while the pointer is over the button. */
	bool isHovered() const noexcept { return getFlag(WidgetStateFlag::InMouseFocus); }
	/** @brief True when the button accepts input. */
	bool isEnabled() const noexcept { return getFlag(WidgetStateFlag::Enabled); }
	/** @brief Enables or disables the button; a disabled one ignores clicks and paints dimmed. */
	void setEnabled(bool enabled);
	/** @brief Sets the hover bit and emits @ref hoverChanged when it actually changes. */
	void setHovered(bool hovered);
	/** @brief Whether the *paint* reacts to the hover bit (`false` keeps the idle face). */
	bool hoverHighlights() const noexcept { return hoverHighlighting; }
	/** @brief Turns the hover highlight off without disabling hover notification. */
	void setHoverHighlights(bool enabled) noexcept { hoverHighlighting = enabled; }
	///@}

	/// @name Check state
	///@{
	/** @brief Whether the button keeps a state. */
	bool isCheckable() const noexcept { return checkable; }
	/** @brief Makes the button checkable; making it non-checkable clears the state. */
	void setCheckable(bool value);
	/** @brief Whether a third (partially checked) state is reachable. */
	bool isTristate() const noexcept { return tristate; }
	/** @brief Enables or disables the tri-state cycle. */
	void setTristate(bool value) noexcept;
	/** @brief Where the button currently is in its cycle. */
	ButtonCheckState checkState() const noexcept { return checkedState; }
	/** @brief Sets the state and emits @ref toggled / @ref checkStateChanged when it changes. */
	void setCheckState(ButtonCheckState value);
	/** @brief True only for @ref Lotte::Gui::ButtonCheckState::Checked. */
	bool isChecked() const noexcept { return checkedState == ButtonCheckState::Checked; }
	/** @brief `setCheckState(value ? Checked : Unchecked)`. */
	void setChecked(bool value) { setCheckState(value ? ButtonCheckState::Checked
													  : ButtonCheckState::Unchecked); }
	/** @brief `setCheckState(isChecked() ? Unchecked : Checked)`. */
	void toggle();
	/** @brief Marks the button exclusive; @ref Lotte::Gui::RadioGroup is what enforces it. */
	bool isAutoExclusive() const noexcept { return autoExclusive; }
	/** @brief Enables or disables exclusivity. */
	void setAutoExclusive(bool value) noexcept { autoExclusive = value; }
	///@}

	/// @name Appearance
	///@{
	/** @brief The caption label, composed rather than inherited by the button. */
	Label& caption() noexcept { return captionLabel; }
	/** @brief The caption label. */
	const Label& caption() const noexcept { return captionLabel; }
	/** @brief Convenience: `caption().setText(value)`. */
	void setCaptionText(std::string value);
	/** @brief Convenience: `caption().text()`. */
	const std::string& captionText() const noexcept { return captionLabel.text(); }
	/** @brief The painter a caption uses; shared with the label it forwards to. */
	void setCaptionPainter(TextPainter painter) { captionLabel.setPainter(std::move(painter)); }
	/// @name Sizing to the caption
	///@{
	/** @brief Installs the measurer auto sizing needs; the host owns it, like the painter. */
	void setCaptionMeasurer(TextMeasurer value) noexcept { captionLabel.setTextMeasurer(std::move(value)); }
	/** @brief The measurer, empty when the button cannot size itself. */
	const TextMeasurer& captionMeasurer() const noexcept { return captionLabel.textMeasurer(); }
	/** @brief Whether the button resizes itself to its caption. */
	bool autoSize() const noexcept { return sizesToContent; }
	/**
	 * @brief Turns auto sizing on or off.
	 *
	 * A plain measure-then-size: the caption plus the same insets `captionRect()` uses, so a button that
	 * sizes itself is exactly as tight around its text as one that was placed by hand.
	 */
	void setAutoSize(bool value);
	/** @brief The size this button wants, or its current size when it cannot measure. */
	glm::fvec2 preferredSize() const;
	/** @brief Resizes the button to @ref preferredSize, keeping its top-left corner. */
	void adjustSize();
	///@}
	/** @brief Horizontal placement of the caption. */
	LabelAlign captionAlign() const noexcept { return captionAlignment; }
	/** @brief Replaces the caption placement. */
	void setCaptionAlign(LabelAlign value) noexcept { captionAlignment = value; }
	/** @brief The fallback look. */
	const ButtonStyle& buttonStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look. */
	void setButtonStyle(const ButtonStyle& value) noexcept { style = value; }
	/** @brief The theme the button draws through, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	/** @brief The theme element the button asks for a face; defaults to `Button`. */
	ThemeElement themeElement() const noexcept { return themedElement; }
	/** @brief Draws through a theme; null restores @ref buttonStyle. */
	void setTheme(const Theme* theme, ThemeElement element = ThemeElement::Button) noexcept;
	///@}

	/// @name Accessibility
	///@{
	/** @brief CheckBox when checkable, else Button; RadioButton overrides it. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Caption as name, check state; Toggle when checkable, else Activate. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief Activate and Toggle go through @ref activate(). */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	///@}

	/// @name Widget
	///@{
	/** @brief Press/release/click handling; see the file documentation for the order. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Updates the hover bit from the pointer position. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief A button is the canonical Tab stop. */
	bool selectable() const noexcept override { return true; }
	/**
	 * @brief Space and Enter do what a click does.
	 *
	 * The same order as the release path: a checkable button toggles first, then emits `clicked`.
	 */
	bool activate() override;
	/** @brief Paints the face, the content and the caption. */
	void render(GuiRenderer& renderer) override;
	/** @brief Leaves: the caption is a part, not a child node. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: the caption is a part, not a child node. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted on a completed click (press and release inside). */
	ButtonSignal clicked;
	/** @brief Emitted when a press that landed inside begins. */
	ButtonSignal pressed;
	/** @brief Emitted when the press ends, whether or not it completed a click. */
	ButtonSignal released;
	/** @brief Emitted when the checked flag changes. */
	ToggledSignal toggled;
	/** @brief Emitted when the check state changes, including into partially checked. */
	CheckStateSignal checkStateChanged;
	/** @brief Emitted when the hover bit changes. */
	Elv::Util::Signal<AbstractButton*, bool> hoverChanged;

protected:
	/** @brief The face; empty in the abstract base so a text-only button is expressible. */
	virtual void paintFace(GuiRenderer& renderer);
	/** @brief The foreground; the default paints the caption. */
	virtual void paintContent(GuiRenderer& renderer);
	/** @brief Paints @ref Lotte::Gui::AbstractButton::caption with the state's text colour. */
	void paintCaption(GuiRenderer& renderer);
	/** @brief Hook for a subclass's press logic; the base only sets the state bits. */
	virtual void onPress();
	/** @brief Hook for a subclass's click logic; the base toggles checkable buttons. */
	virtual void onClicked();
	/**
	 * @brief The inset between the face and the caption, in pixels.
	 *
	 * One number, asked twice: `captionRect()` insets the text by it, and `preferredSize()` grows the box
	 * by it on both sides. A control with a leading glyph adds the glyph to this instead of overriding
	 * the rectangle, so the two answers cannot drift.
	 */
	virtual glm::fvec2 captionInset() const noexcept;
	/** @brief The caption's rectangle; a glyph-bearing control shifts it to the right. */
	virtual void captionRect(glm::fvec2& topLeft, glm::fvec2& bottomRight) const noexcept;
	/** @brief Fill colour the face would use in the current state (used by subclasses too). */
	glm::fvec4 faceColour() const noexcept;
	/** @brief Colour the caption is drawn with in the current state. */
	glm::fvec4 captionColour() const noexcept;
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Fallback appearance. */
	ButtonStyle style;
	/** @brief Composed caption. */
	Label captionLabel;
	/** @brief Whether the box follows the caption. */
	bool sizesToContent = false;
	/** @brief Caption placement inside the button. */
	LabelAlign captionAlignment = LabelAlign::Centre;
	/** @brief Theme the button draws through, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief Element the theme is asked for. */
	ThemeElement themedElement = ThemeElement::Button;
	/** @brief Whether the button keeps a state. */
	bool checkable = false;
	/** @brief Whether the third state is reachable. */
	bool tristate = false;
	/** @brief Whether checking it imposes exclusivity (driven by @ref Lotte::Gui::RadioGroup). */
	bool autoExclusive = false;
	/** @brief Whether the paint reacts to the hover bit. */
	bool hoverHighlighting = true;
	/** @brief Current check state. */
	ButtonCheckState checkedState = ButtonCheckState::Unchecked;
};

/**
 * @brief A button that draws a face: the ordinary push button.
 *
 * `Button` adds nothing to the state machine; it fills in the two things a concrete control
 * needs - a default @ref ThemeElement::PushButton and a flat, state-coloured face when no theme
 * answers. Setting `buttonStyle().drawFace = false` turns it back into a text button.
 */
class MH_LOTTE_API Button : public AbstractButton {
public:
	/** @brief Creates a push button. */
	explicit Button(ButtonStyle style = {});

	/** @brief Draws the themed skin, or a flat state-coloured quad. */
	void paintFace(GuiRenderer& renderer) override;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEBUTTON_HPP
