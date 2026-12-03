#ifndef LTETEXTINPUT_HPP
#define LTETEXTINPUT_HPP
/**
 * @file LteTextInput.hpp
 * @brief The editable text field: a buffer, a caret and the keyboard seam.
 *
 * This is the one interactive control that is *not* a button, and the only one that needs input
 * the pointer cannot provide. Lotte has no windowing dependency, so the keyboard arrives through
 * the seam @ref Lotte::Gui::KeyEvent describes (`LteKeyEvent.hpp`): the application maps its backend's key
 * events into `keyPress()` and its text events into `insertText()`. That split is not a
 * simplification - a key code cannot carry a composed character, so SDL, Win32 and Wayland all
 * have the same two paths.
 *
 * @section lte_textinput_shapes Single-line and multi-line
 *
 * One class, one flag. `multiline` changes exactly three things: Enter inserts a newline instead
 * of committing, Up/Down move by line instead of being ignored, and the caret may sit past the
 * first line. Everything else - insertion, deletion, Home/End, clamping, the byte-oriented caret -
 * is shared, which is why there is no `TextEdit` subclass duplicating the buffer logic.
 *
 * @section lte_textinput_utf8 The caret is a byte offset
 *
 * `text()` and `caret()` are UTF-8 bytes and a byte offset. A caret is therefore never allowed to
 * land inside a multi-byte sequence: `setCaret()` snaps forward to the next code-point boundary,
 * and the editing keys step by whole code points. That keeps the buffer a plain `std::string` (the
 * type the text pipeline's input boundary already uses) without a second string type.
 *
 * @section lte_textinput_deferred Deferred, on purpose
 *
 * - **Selection and clipboard** (drag-select, Shift+arrows, Ctrl+A/C/X/V) - a selection needs a
 *   second caret and a painter that can draw highlight spans.
 * - **The pointer cursor** changing over the field, and the right-click Copy/Paste menu.
 * - **Blinking**: `timedUpdate()` toggles `caretVisible()`, but nothing schedules it yet; the
 *   painter draws what the block says, so a host that never calls `timedUpdate()` gets a solid
 *   caret instead of a blinking one.
 *
 * @section lte_textinput_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | geometry, hover/press bits | `Gui::Widget` | a second node base |
 * | the keyboard vocabulary | `KeyCode`, `KeyModifiers`, `KeyEvent` (`LteKeyEvent.hpp`) | SDL key codes inside Lotte |
 * | the text output | `TextPainter` / `TextBlock` (`LteLabel.hpp`) | a text renderer here |
 * | the text storage | `std::string` (UTF-8), the text pipeline's input boundary | a UTF-32 buffer |
 * | the frame skin | `Theme::skin(ThemeElement::TextBox)` | a private frame layout |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/LteGuiRenderer.hpp>
#include <Lotte/Gui/LteKeyEvent.hpp>
#include <Lotte/Gui/LteLabel.hpp>
#include <Lotte/Gui/LteTheme.hpp>
#include <Lotte/Gui/LteWidget.hpp>
#include <Elvavena/Util/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Lotte {
namespace Gui {

/** @brief The look an editable field falls back to when no theme skin covers it. */
struct TextInputStyle {
	/** @brief Field fill when unfocused. */
	glm::fvec4 background { 0.10f, 0.11f, 0.14f, 1.0f };
	/** @brief Field fill while focused. */
	glm::fvec4 backgroundFocused { 0.13f, 0.15f, 0.19f, 1.0f };
	/** @brief Field fill when disabled. */
	glm::fvec4 backgroundDisabled { 0.12f, 0.12f, 0.13f, 0.60f };
	/** @brief Placeholder text colour. */
	glm::fvec4 placeholder { 0.55f, 0.57f, 0.62f, 1.0f };
	/** @brief Inner padding in pixels. */
	glm::fvec2 padding { 6.0f, 3.0f };
};

/** @brief An editable single-line or multi-line text field. */
class MH_LOTTE_API TextInput : public Widget {
public:
	/**
	 * @brief Creates an empty field.
	 * @param multiline True for a multi-line editor (Enter inserts a newline).
	 */
	explicit TextInput(bool multiline = false);

	/// @name Text
	///@{
	/** @brief The buffer, UTF-8. */
	const std::string& text() const noexcept { return buffer; }
	/** @brief Replaces the buffer, clamps the caret and emits @ref textChanged. */
	void setText(std::string value);
	/** @brief Clears the buffer. */
	void clear();
	/** @brief Whether Enter inserts a newline instead of committing. */
	bool isMultiline() const noexcept { return multiline; }
	/** @brief Switches the shape; a multi-line buffer keeps its newlines either way. */
	void setMultiline(bool value) noexcept { multiline = value; }
	/** @brief Maximum byte length; `0` means unlimited. */
	std::size_t maxLength() const noexcept { return maximumLength; }
	/** @brief Replaces the limit, truncating the buffer when it is exceeded. */
	void setMaxLength(std::size_t value);
	/** @brief Whether the buffer can be edited at all. */
	bool isReadOnly() const noexcept { return readOnly; }
	/** @brief Makes the field read-only; a click still focuses it, so its text can be inspected. */
	void setReadOnly(bool value) noexcept { readOnly = value; }
	///@}

	/// @name Caret and focus
	///@{
	/** @brief Caret position, in bytes, always on a code-point boundary. */
	std::size_t caret() const noexcept { return caretOffset; }
	/** @brief Moves the caret, snapping forward to the next code-point boundary. */
	void setCaret(std::size_t offset);
	/** @brief Gives or takes the keyboard and resets the blink phase; the router's entry point. */
	void setFocus(bool value);
	/** @brief Whether the caret is in its visible blink phase. */
	bool caretVisible() const noexcept { return hasFocus() && caretShown; }
	/**
	 * @brief Advances the blink phase from outside.
	 * @param deltaSeconds Elapsed time since the previous call.
	 *
	 * A container that owns a text field (a spin box) drives its parts from its own
	 * `timedUpdate()`, which is protected on `Widget` and therefore not callable across objects;
	 * this is the public spelling of exactly that.
	 */
	void tick(float deltaSeconds) { timedUpdate(deltaSeconds); }
	/** @brief The block handed to the painter on the last @ref render, for tests and hosts. */
	const TextBlock& paintedBlock() const noexcept { return painted; }
	///@}

	/// @name Appearance
	///@{
	/** @brief The painter that draws the buffer; shared with the label vocabulary. */
	void setPainter(TextPainter value) noexcept { painter = std::move(value); }
	/** @brief The painter that draws the buffer, or an empty function. */
	const TextPainter& textPainter() const noexcept { return painter; }
	/** @brief Attributes the buffer is drawn with. */
	const Text::TextAttributes& attributes() const noexcept { return textAttributes; }
	/** @brief Replaces the buffer's attributes. */
	void setAttributes(const Text::TextAttributes& value) noexcept { textAttributes = value; }
	/** @brief Text drawn while the buffer is empty. */
	const std::string& placeholder() const noexcept { return placeholderText; }
	/** @brief Replaces the placeholder. */
	void setPlaceholder(std::string value) { placeholderText = std::move(value); }
	/** @brief The fallback look. */
	const TextInputStyle& textInputStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look. */
	void setTextInputStyle(const TextInputStyle& value) noexcept { style = value; }
	/** @brief The theme the field draws through, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	/** @brief Draws the frame through a `TextBox` skin; null restores @ref textInputStyle. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	///@}

	/// @name Keyboard seam
	///@{
	/**
	 * @brief Handles one key press or release.
	 * @param event Key event, in the vocabulary of `LteKeyEvent.hpp`.
	 * @return True when the field consumed the event.
	 *
	 * Returns false when the field is unfocused or read-only, for a release, and for keys the
	 * field deliberately does not own (`Tab`, which moves focus in the application).
	 */
	bool keyPress(const KeyEvent& event) override;
	/**
	 * @brief Inserts text at the caret.
	 * @param text UTF-8 text, as the backend's text event delivered it.
	 *
	 * A multi-line field accepts `\n`; a single-line one silently drops it and inserts the rest,
	 * so pasting a multi-line string into a single-line field keeps its first line's text.
	 */
	void insertText(std::string_view text);
	///@}

	/// @name Widget
	///@{
	/**
	 * @brief Restarts the blink and reports the change through @ref focusChanged.
	 *
	 * The base turns the state bit into a theme state; this adds the caret, which is the field's own
	 * answer to the same question, and the `editingFinished` notification a host wants when the
	 * keyboard leaves a buffer that has been edited.
	 */
	void onFocusChanged(bool value) override;
	/** @brief A click focuses the field and puts the caret at the end of the buffer. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Draws the frame and hands the buffer (or the placeholder) to the painter. */
	void render(GuiRenderer& renderer) override;
	/** @brief An editor answers the keys it owns, so it is a Tab stop. */
	bool selectable() const noexcept override { return true; }
	/** @brief The caret is the visible sign of focus; a ring around it would be a second one. */
	bool wantsFocusRing() const noexcept override { return false; }
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the new buffer whenever it changes. */
	Elv::Util::Signal<TextInput*, const std::string&> textChanged;
	/** @brief Emitted when Enter commits a single-line field. */
	Elv::Util::Signal<TextInput*> returnPressed;
	/** @brief Emitted when editing ends: Enter in a single-line field, Escape, or focus loss. */
	Elv::Util::Signal<TextInput*> editingFinished;
	/** @brief Emitted with the new focus flag. */
	Elv::Util::Signal<TextInput*, bool> focusChanged;

protected:
	/** @brief Advances the caret blink; a host calls it once per frame while the field is focused. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Replaces the buffer, clamps the caret and emits @ref textChanged. */
	void assign(std::string value);
	/** @brief Steps the caret by one code point; @p direction is `-1` or `+1`. */
	void stepCaret(int direction);
	/** @brief Moves the caret to the start or end of the current line. */
	void moveCaretToLineEdge(bool toEnd);
	/** @brief Moves the caret one line up or down, keeping the column where it can. */
	void moveCaretVertical(int delta);
	/** @brief Index just past the UTF-8 code point that starts at @p index. */
	static std::size_t nextCodePoint(const std::string& text, std::size_t index);
	/** @brief Index of the start of the code point ending at @p index. */
	static std::size_t previousCodePoint(const std::string& text, std::size_t index);
	/** @brief Start of the line containing @p index. */
	static std::size_t lineStart(const std::string& text, std::size_t index);
	/** @brief End of the line containing @p index (the `\n` or the buffer end). */
	static std::size_t lineEnd(const std::string& text, std::size_t index);
	/** @brief Deletes the code point before the caret. */
	void deleteBeforeCaret();
	/** @brief Deletes the code point after the caret. */
	void deleteAfterCaret();

	/** @brief The buffer. */
	std::string buffer;
	/** @brief Caret byte offset. */
	std::size_t caretOffset = 0;
	/** @brief Whether Enter inserts a newline. */
	bool multiline = false;
	/** @brief Whether the buffer can be edited. */
	bool readOnly = false;
	/** @brief Maximum byte length; `0` is unlimited. */
	std::size_t maximumLength = 0;
	/** @brief Whether the field owns the keyboard. */
	/** @brief Caret blink phase. */
	bool caretShown = true;
	/** @brief Seconds left in the current blink phase. */
	float blinkPhase = 0.0f;
	/** @brief Placeholder text. */
	std::string placeholderText;
	/** @brief Buffer attributes. */
	Text::TextAttributes textAttributes;
	/** @brief The painter that draws the buffer. */
	TextPainter painter;
	/** @brief Fallback look. */
	TextInputStyle style;
	/** @brief Theme the frame draws through, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief The block produced by the last render (see @ref paintedBlock). */
	TextBlock painted;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETEXTINPUT_HPP
