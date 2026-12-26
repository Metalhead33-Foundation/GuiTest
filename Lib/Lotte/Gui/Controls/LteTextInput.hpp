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
 * @section lte_textinput_selection A selection is an anchor and a caret
 *
 * The selection is not a second pair of independent numbers. It is **the distance between an
 * anchor and the caret**: a plain move carries the anchor with the caret (so the range is empty),
 * and a Shift+move leaves the anchor where it was. `selectionStart()`/`selectionLength()` are
 * derived from that pair, so a range can shrink when the caret moves back over it - which is what
 * dragging over a selection does - and a caret is just the degenerate case.
 *
 * Three rules make it behave like an editor rather than like two carets:
 *
 * - **an edit replaces the selection.** Typing, Backspace, Delete, Cut and Paste all go through
 *   `replaceSelection()`, so a selection cannot survive an edit that should have consumed it;
 * - **plain movement collapses it.** Left collapses to the start and Right to the end (the two
 *   directions that would otherwise move *inside* the range), Home/End and the arrows move and
 *   drop it, and Escape leaves the field as before;
 * - **the pointer is a drag, not a second command.** A press maps to the nearest code-point
 *   boundary, Shift+press extends from the existing anchor, and motion while the field holds the
 *   press scrubs the range. The mapping needs glyph metrics, so it asks the host's
 *   @ref Lotte::Gui::TextMeasurer; without one the press keeps the historical
 *   "caret to the end" behaviour instead of guessing a width.
 *
 * Shift+arrows, Home/End and Up/Down extend the same way, and Control+A/C/X/V select all, copy,
 * cut and paste. The clipboard itself is a *host* service, like the painter and the measurer: the
 * field calls the two callbacks @ref Lotte::Gui::TextInput::setClipboard installs and never opens a
 * platform clipboard.
 *
 * @section lte_textinput_scroll Horizontal scroll
 *
 * A buffer wider than the field is shifted by `horizontalScroll()` pixels at paint time and clipped
 * to the content rectangle. `ensureCaretVisible()` runs before every paint: it scrolls left to the
 * caret when typing or moving would leave it outside, clamps to the widest line, and keeps the
 * logical `paintedBlock()` box (and therefore pointer hit-testing) in unshifted coordinates.
 * `setHorizontalScroll()` lets a host drive the same offset from a scrollbar.
 *
 * @section lte_textinput_deferred Deferred, on purpose
 *
 * - **The pointer cursor** changing over the field, and the right-click Copy/Paste menu.
 * - **A dictionary for scripts without spaces** (Thai, Lao, Khmer, Japanese): the range table gives
 *   letters/numbers/marks and treats a Han ideograph as one word, but it does not segment a run by
 *   language. Emoji ZWJ sequences are likewise code-point based, not grapheme clusters.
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
 * | a caret/selection span | `TextRange` (`LteLabel.hpp`) | a private begin/length pair with its own clamping |
 * | the text output | `TextPainter` / `TextBlock` (`LteLabel.hpp`) | a text renderer here |
 * | glyph metrics for a click | `TextMeasurer` (`LteTextMeasureCache.hpp`), the host's measure seam | a hard-coded character width |
 * | the text storage | `std::string` (UTF-8), the text pipeline's input boundary | a UTF-32 buffer |
 * | the frame skin | `Theme::skin(ThemeElement::TextBox)` | a private frame layout |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <Lotte/Gui/Models/LteBinding.hpp>
#include <Lotte/Gui/Core/LteDataObject.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Lotte/Gui/Controls/LtePopupHost.hpp>
#include <Lotte/Text/LteWordBreak.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The character set a field accepts, as a convenience over a custom filter. */
enum class TextInputMode : std::uint8_t {
	Text,        ///< Every printable character; the default.
	Integer,     ///< An optional sign and decimal digits.
	Decimal,     ///< An optional sign, digits and one decimal point.
	Hexadecimal  ///< An optional sign, an optional `0x`, and hexadecimal digits.
};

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
	/** @brief Selected-text plate while the field has the keyboard. */
	glm::fvec4 selection { 0.22f, 0.39f, 0.66f, 0.70f };
	/**
	 * @brief Selected-text plate while the field does not have the keyboard.
	 *
	 * A selection survives a focus change - it is still what the user marked - but it stops
	 * looking like the active one, the way every desktop editor dims it.
	 */
	glm::fvec4 selectionInactive { 0.46f, 0.48f, 0.53f, 0.38f };
	/** @brief Inner padding in pixels. */
	glm::fvec2 padding { 6.0f, 3.0f };

	/** @brief Returns a copy with inner padding scaled by @p factor. */
	[[nodiscard]] TextInputStyle scaled(float factor) const noexcept
	{
		const float k = factor > 0.0f ? factor : 1.0f;
		TextInputStyle out = *this;
		out.padding *= k;
		return out;
	}
};

/** @brief An editable single-line or multi-line text field. */
class MH_LOTTE_API TextInput : public Widget {
public:
	/**
	 * @brief Creates an empty field.
	 * @param multiline True for a multi-line editor (Enter inserts a newline).
	 */
	explicit TextInput(bool multiline = false);
	/** @brief Closes the editor's context menu if the shared host still holds it. */
	~TextInput() override;

	/// @name Context menu
	///@{
	/** @brief Installs the pop-up surface the right-click menu opens on; null disables it. */
	void setPopupHost(PopupHost* host) noexcept { contextHost = host; }
	/** @brief The pop-up surface in force, or null. */
	PopupHost* popupHost() const noexcept { return contextHost; }
	/** @brief Opens the Cut/Copy/Paste menu at a widget-local point; false without a host. */
	bool showContextMenu(const glm::fvec2& offset);
	///@}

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
	/** @brief Text is edited with an I-beam, even when read-only (selection still works). */
	PointerCursor pointerCursor() const noexcept override { return PointerCursor::Text; }
	/**
	 * @brief Binds @ref text to an observable string, in both directions.
	 *
	 * Installing the binding pushes the source's value into the field; a later edit pushes the
	 * field's buffer back. `setText()` and an edit both go through the same `textChanged` signal,
	 * so the two directions cannot disagree about what "the current text" is.
	 */
	void bindText(std::shared_ptr<BindingValue<std::string>> value);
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
	/** @brief Horizontal scroll offset, in pixels, kept in sync with the caret at paint time. */
	float horizontalScroll() const noexcept { return scrollOffset; }
	/** @brief Sets the horizontal offset, clamped to the widest line; useful for a host scrollbar. */
	void setHorizontalScroll(float offset);
	///@}

	/// @name Selection
	///@{
	/**
	 * @brief The selected range, in bytes.
	 *
	 * Derived from the anchor and the caret, so it is empty when they coincide. The ends are
	 * always UTF-8 code-point boundaries.
	 */
	TextRange selection() const noexcept { return TextRange::between(selectionAnchor, caretOffset); }
	/** @brief First selected byte, or the caret when nothing is selected. */
	std::size_t selectionStart() const noexcept { return selection().begin; }
	/** @brief Number of selected bytes; zero when nothing is selected. */
	std::size_t selectionLength() const noexcept { return selection().length(); }
	/** @brief The selected bytes, or an empty string. */
	std::string selectedText() const;
	/** @brief True when more than a caret is selected. */
	bool hasSelection() const noexcept { return selectionAnchor != caretOffset; }
	/**
	 * @brief Selects a range and puts the caret at its end.
	 * @param start First byte; clamped to the buffer and snapped to a code-point boundary.
	 * @param length Number of bytes; clamped so the range stays inside the buffer.
	 *
	 * A length of zero is a caret position, not an error - it is how a caller says
	 * "put the caret here and select nothing".
	 */
	void setSelection(std::size_t start, std::size_t length);
	/** @brief Selects the whole buffer; the caret goes to its end. */
	void selectAll();
	/**
	 * @brief Drops the selection, keeping its start as the caret.
	 *
	 * Setting the length to zero in an editor leaves the caret where the selection began, so a
	 * collapsed range and a cleared selection are the same position rather than two.
	 */
	void clearSelection();
	///@}

	/// @name Undo
	///@{
	/** @brief Restores the buffer and the selection before the last edit. */
	bool undo();
	/** @brief Re-applies the edit @ref undo took back. */
	bool redo();
	/** @brief True when there is an edit to undo and the field is editable. */
	bool canUndo() const noexcept { return !readOnly && !undoHistory.empty(); }
	/** @brief True when there is an undone edit to redo. */
	bool canRedo() const noexcept { return !readOnly && !redoHistory.empty(); }
	/** @brief Number of edits on the undo stack. */
	std::size_t undoDepth() const noexcept { return undoHistory.size(); }
	/** @brief Drops both histories; a programmatic text change starts a new baseline. */
	void clearHistory() noexcept;

	/// @name Measuring and clipboard
	///@{
	/**
	 * @brief Installs the measurer a pointer press uses to find a caret position.
	 *
	 * The field does not own a font, and a click cannot be turned into a byte offset without one.
	 * The measurer is the same host callback a label uses (see @ref Lotte::Gui::TextMeasurer), and
	 * it must measure the attributes the painter draws with. Without one, a press keeps the old
	 * behaviour: the caret goes to the end of the buffer rather than to an invented position.
	 */
	void setTextMeasurer(TextMeasurer value) noexcept { measurer = std::move(value); }
	/** @brief The measurer, empty when the field cannot map a pointer to a caret. */
	const TextMeasurer& textMeasurer() const noexcept { return measurer; }
	/** @brief True when @p text is a prefix-valid number in @p radix (and optional fraction). */
	static bool isNumericCandidate(std::string_view text, int radix, bool fraction) noexcept;
	/**
	 * @brief Installs a filter for the text an edit would leave behind.
	 *
	 * The filter sees the whole candidate buffer, not one character, so a mode can allow a
	 * transient `-`, `0x` or `.` while still rejecting a letter. A rejected edit leaves the buffer,
	 * caret and undo history untouched. Programmatic `setText()` is not filtered.
	 */
	using InputFilter = std::function<bool(std::string_view)>;
	void setInputFilter(InputFilter value) { inputFilter = std::move(value); mode = TextInputMode::Text; }
	/** @brief The filter in force, empty when every printable character is accepted. */
	const InputFilter& filter() const noexcept { return inputFilter; }
	/** @brief Applies one of the built-in numeric modes; `Text` clears the filter. */
	void setInputMode(TextInputMode value);
	/** @brief The built-in mode last installed, or `Text` after a custom filter. */
	TextInputMode inputMode() const noexcept { return mode; }
	/**
	 * @brief Installs a host dictionary segmenter for Ctrl+arrow and double-click.
	 *
	 * The callback answers "where does the run containing this byte start/end" for a language the
	 * built-in Unicode ranges cannot segment (Thai, Lao, Khmer, Japanese). Without one the field uses
	 * the range table and Han-per-ideograph stepping. The field never owns a dictionary.
	 */
	void setWordSegmenter(Lotte::Text::WordSegmenter value) noexcept
	{
		wordSegmenter = std::move(value);
	}
	/** @brief The dictionary segmenter, empty when none is installed. */
	const Lotte::Text::WordSegmenter& segmenter() const noexcept { return wordSegmenter; }
	/** @brief Copies the selection into the host through its writer, if one is installed. */
	void copySelection() const;
	/** @brief Copies and then removes the selection; a read-only field copies only. */
	void cutSelection();
	/** @brief Replaces the selection (or the caret) with the host's clipboard text. */
	void pasteFromClipboard();
	/**
	 * @brief Installs the host's clipboard service as a multi-format data-object pair.
	 *
	 * The field deliberately has no platform clipboard: Lotte has no windowing dependency, and a
	 * clipboard is a service the application owns exactly like its text renderer. Copy and cut
	 * write a single @ref DataFormats::Text entry; paste reads the offered object and takes the
	 * same format, so a multi-format clipboard holding rich text and an image still yields its
	 * plain text. Passing empty callbacks turns the chords off while leaving them consumed, so
	 * Control+C cannot fall through to the page.
	 */
	void setClipboard(Clipboard value) noexcept { clipboardService = std::move(value); }
	/// @name Rich text
	///@{
	/// @brief Enables MML clipboard output/input alongside plain text.
	void setRichText(bool enabled) noexcept { richTextMode = enabled; }
	/// @brief True when MML clipboard formats are produced and preferred.
	[[nodiscard]] bool isRichText() const noexcept { return richTextMode; }
	/// @brief Attributes used when copying as MML.
	void setRichTextAttributes(const Lotte::Text::TextAttributes& attributes)
	{
		richTextAttributes = attributes;
	}
	/// @brief Attributes used when copying as MML.
	[[nodiscard]] const Lotte::Text::TextAttributes& richTextAttributesValue() const noexcept
	{
		return richTextAttributes;
	}
	///@}
	/**
	 * @brief Installs the text-only clipboard pair (wrapped in a @ref DataFormats::Text object).
	 * @param read Returns the clipboard's current text; may be empty.
	 * @param write Stores text on the clipboard.
	 */
	void setClipboard(std::function<std::string()> read,
					  std::function<void(std::string_view)> write);
	/** @brief The clipboard service in force. */
	const Clipboard& clipboard() const noexcept { return clipboardService; }
	///@}

	/// @name Composition (IME)
	///@{
	/**
	 * @brief Shows an in-progress composition (pre-edit) without editing the buffer.
	 * @param text Pre-edit text, UTF-8; an empty string cancels the composition.
	 * @param cursorBytes Caret offset inside @p text in bytes, or `-1` when the system reports none.
	 *
	 * The first non-empty call records the anchor: the selection that is active then (or the
	 * caret when nothing is selected) is what a later commit replaces. Repeated calls replace the
	 * pre-edit wholesale and keep the anchor. While composing, the buffer, the selection and the
	 * caret are left exactly as they are; the pre-edit is drawn through the painted block.
	 */
	void setCompositionText(std::string_view text, int cursorBytes = -1);
	/**
	 * @brief Commits the composition, replacing the anchored range (or inserting at the caret).
	 * @param committed Final text, UTF-8; empty cancels the composition instead.
	 *
	 * The edit goes through the input filter, `maxLength` and `readOnly`, and is one undo step.
	 * A rejected edit (read-only or filter) leaves the buffer, selection and caret untouched.
	 * With no composition active this behaves exactly like @ref insertText.
	 */
	void commitComposition(std::string_view committed);
	/** @brief Ends the composition without touching the buffer, selection or caret. */
	void cancelComposition();
	/** @brief True while a pre-edit is shown. */
	bool isComposing() const noexcept { return composing; }
	/** @brief The pre-edit text, or an empty string when not composing. */
	const std::string& compositionText() const noexcept { return compositionTextValue; }
	/** @brief The pre-edit caret in bytes, or `-1` when the system reported none. */
	int compositionCursor() const noexcept { return compositionCursorBytes; }
	/** @brief Buffer byte offset where the pre-edit appears (the recorded anchor). */
	std::size_t compositionOffset() const noexcept { return compositionBase; }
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
	 * Returns false when the field is unfocused, for a release, and for keys the field
	 * deliberately does not own (`Tab`, which moves focus in the application). Shift extends the
	 * selection, and Control is read for the `A`/`C`/`X`/`V` chords through
	 * @ref Lotte::Gui::KeyEvent::character. A read-only field still navigates and copies; it just
	 * cannot replace the buffer.
	 */
	bool keyPress(const KeyEvent& event) override;
	/**
	 * @brief Inserts text at the caret, replacing the selection.
	 * @param text UTF-8 text, as the backend's text event delivered it.
	 *
	 * A multi-line field accepts `\n`; a single-line one silently drops it and inserts the rest,
	 * so pasting a multi-line string into a single-line field keeps its first line's text.
	 */
	void insertText(std::string_view text);
	/**
	 * @brief A hook that sees every key press before the field handles it.
	 *
	 * Returns true when the hook consumed the key. This is the seam a completion controller uses
	 * to take Up/Down/Enter/Escape while a suggestion is showing or an appended suffix is
	 * selected; the field itself owns no completion state, so the hook is empty by default and
	 * every key behaves exactly as before.
	 */
	using KeyHook = std::function<bool(const KeyEvent&)>;
	/** @brief Installs the key hook; empty removes it. */
	void setKeyHook(KeyHook value) { keyHook_ = std::move(value); }
	/** @brief The installed key hook, empty when none is set. */
	const KeyHook& keyHook() const noexcept { return keyHook_; }
	///@}

	/// @name Accessibility
	///@{
	/** @brief TextInput role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief TextInput role, buffer as value, Editable or ReadOnly. */
	AccessibleInfo accessibleInfo() const override;
	///@}

	/// @name Widget
	///@{
	/**
	 * @brief Restarts the blink and reports the change through @ref focusChanged.
	 *
	 * The base turns the state bit into a theme state; this adds the caret, which is the field's own
	 * answer to the same question, and the `editingFinished` notification a host wants when the
	 * keyboard leaves a buffer that has been edited. A selection is kept: it is still what the user
	 * marked, only its plate changes colour.
	 */
	void onFocusChanged(bool value) override;
	/**
	 * @brief Focuses the field and places (or extends) the selection at the press.
	 *
	 * With a measurer installed, the press lands on the nearest code-point boundary; Shift keeps
	 * the existing anchor, so a Shift+press extends the range. Without one the caret goes to the
	 * end of the buffer - the historical behaviour, and the honest one for a field that cannot
	 * know where a pixel is in its text. The press sets @ref Lotte::Gui::WidgetStateFlag::Clicked
	 * so the scene keeps delivering motion while the button is held, even outside the rectangle.
	 */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief While the field holds the press, moves the selection's caret end to the pointer. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Draws the frame and hands the buffer (or the placeholder) to the painter. */
	void render(GuiRenderer& renderer) override;
	/** @brief Accepts a plain-text drag (Copy or Move) while the field is editable. */
	DropEffects dragEnter(const DataObject& data, const glm::fvec2& point) override;
	/** @brief Same acceptance as @ref dragEnter while the drag moves over the field. */
	DropEffects dragOver(const DataObject& data, const glm::fvec2& point) override;
	/** @brief Inserts the dropped text through @ref insertText; returns Copy or Move. */
	DropEffects drop(const DataObject& data, const glm::fvec2& point) override;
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
	/**
	 * @brief Emitted when the selected range changes, including when it collapses.
	 *
	 * A host that shows "N selected", enables a Cut command, or opens a context menu needs the
	 * range, and so does a test that wants to pin which gesture moved it. The signal carries the
	 * widget and nothing else because @ref selection is the answer.
	 */
	Elv::Util::Signal<TextInput*> selectionChanged;
	/** @brief Emitted whenever the in-progress composition is set, committed or cancelled. */
	Elv::Util::Signal<TextInput*> compositionChanged;

protected:
	/** @brief Advances the caret blink; a host calls it once per frame while the field is focused. */
	void timedUpdate(float deltaSeconds) override;

private:
	bool richTextMode = false;
	Lotte::Text::TextAttributes richTextAttributes;
	/** @brief Replaces the buffer, clamps the caret and the anchor, and emits @ref textChanged. */
	void assign(std::string value);
	/** @brief Replaces the selection with @p text, or inserts it at the caret. */
	void replaceSelection(std::string_view text);
	/**
	 * @brief Replaces `[begin, begin + count)` with @p text as one undo step.
	 * @return True when the edit was applied; false when read-only, empty after filtering, or
	 *         refused by the input filter (in which case nothing changed).
	 */
	bool replaceRange(std::size_t begin, std::size_t count, std::string_view text);
	/** @brief Deletes the selected bytes; false when there was no selection. */
	bool deleteSelection();
	/** @brief Moves the caret; @p extend keeps @ref selectionAnchor where it is. */
	void setCaretInternal(std::size_t offset, bool extend);
	/** @brief Snaps forward out of the middle of a UTF-8 sequence. */
	std::size_t snapForward(std::size_t offset) const;
	/** @brief Truncates @p text to @ref maximumLength without cutting a code point. */
	void truncateToLimit(std::string& text) const;
	/** @brief Byte offset nearest to a widget-local pointer position. */
	std::size_t indexAtPoint(const glm::fvec2& offset) const;
	/** @brief Scrolls so the caret is inside @p contentWidth, clamped to the widest line. */
	void ensureCaretVisible(float contentWidth);
	/** @brief The largest horizontal offset the current text needs, in pixels. */
	float maximumHorizontalScroll() const;
	/** @brief Reports a selection change since @p before, if it changed. */
	void notifySelection(const TextRange& before);
	/** @brief Steps the caret by one code point; @p direction is `-1` or `+1`. */
	void stepCaret(int direction, bool extend);
	/** @brief Moves the caret to the start or end of the current line. */
	void moveCaretToLineEdge(bool toEnd, bool extend);
	/** @brief Moves the caret one line up or down, keeping the column where it can. */
	void moveCaretVertical(int delta, bool extend);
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
	/** @brief Deletes the word before the caret (Control+Backspace). */
	void deleteWordBeforeCaret();
	/** @brief Deletes the word after the caret (Control+Delete). */
	void deleteWordAfterCaret();
	/** @brief One undo step: the buffer and both ends of the selection. */
	struct Snapshot {
		std::string text;
		std::size_t caret = 0;
		std::size_t anchor = 0;
	};
	/** @brief Pushes the current state before an edit and clears the redo history. */
	void pushHistory();
	/** @brief Restores a snapshot, emitting the text and selection changes. */
	void restore(const Snapshot& snapshot);
	/** @brief True when @p codepoint counts as part of a word. */
	static bool isWordCodePoint(char32_t codepoint) noexcept;
	/** @brief The code point starting at @p index, or 0 at the end. */
	static char32_t codePointAt(const std::string& text, std::size_t index);
	/** @brief The start of the word (or non-word run) before @p index. */
	std::size_t previousWordBoundary(const std::string& text, std::size_t index) const;
	/** @brief The end of the word (or non-word run) after @p index. */
	std::size_t nextWordBoundary(const std::string& text, std::size_t index) const;
	/** @brief The run around @p index: the word for a double click. */
	void wordRangeAt(std::size_t index, std::size_t& begin, std::size_t& end) const;

	/** @brief The buffer. */
	std::string buffer;
	/** @brief The last edits, oldest first. */
	std::vector<Snapshot> undoHistory;
	/** @brief Edits undone but redoable, oldest first. */
	std::vector<Snapshot> redoHistory;
	/** @brief Caret byte offset; the moving end of the selection. */
	std::size_t caretOffset = 0;
	/** @brief Horizontal scroll offset in pixels; zero means the line starts at the box's left. */
	float scrollOffset = 0.0f;
	/**
	 * @brief The fixed end of the selection.
	 *
	 * Equal to @ref caretOffset when nothing is selected: a plain move carries the anchor with the
	 * caret, and a Shift+move or a drag leaves it behind. This is the whole selection state - the
	 * range is derived from the pair - which is what lets a range shrink as well as grow.
	 */
	std::size_t selectionAnchor = 0;
	/** @brief Whether Enter inserts a newline. */
	bool multiline = false;
	/** @brief Whether the buffer can be edited. */
	bool readOnly = false;
	/** @brief Maximum byte length; `0` is unlimited. */
	std::size_t maximumLength = 0;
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
	/** @brief Host measurer a pointer press needs to find a caret; may be empty. */
	TextMeasurer measurer;
	/** @brief Candidate-buffer filter for an edit; empty accepts everything. */
	InputFilter inputFilter;
	/** @brief Key hook called at the top of @ref keyPress; empty consumes nothing. */
	KeyHook keyHook_;
	/** @brief The built-in mode behind @ref inputFilter. */
	TextInputMode mode = TextInputMode::Text;
	/** @brief Host dictionary segmenter; empty uses the Unicode range table. */
	Lotte::Text::WordSegmenter wordSegmenter;
	/** @brief Host clipboard service; both directions may be empty. */
	Clipboard clipboardService;
	/** @brief True while a pre-edit composition is shown. */
	bool composing = false;
	/** @brief The pre-edit text currently shown. */
	std::string compositionTextValue;
	/** @brief Pre-edit caret offset in bytes, or `-1` when the system reported none. */
	int compositionCursorBytes = -1;
	/** @brief Buffer byte offset the composition was anchored at. */
	std::size_t compositionBase = 0;
	/** @brief Number of buffer bytes the composition anchor replaces. */
	std::size_t compositionReplaceLength = 0;
	/** @brief The pop-up surface the right-click menu opens on, or null. */
	PopupHost* contextHost = nullptr;
	/** @brief The Cut/Copy/Paste menu; created lazily and reused. */
	std::shared_ptr<Menu> contextMenu;
	/** @brief Routes the menu's commit to the field's clipboard operations. */
	Elv::Util::ScopedConnection<Menu*, int> contextLink;
	/** @brief Fallback look. */
	TextInputStyle style;
	/** @brief Theme the frame draws through, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief The block produced by the last render (see @ref paintedBlock). */
	TextBlock painted;
	/** @brief Optional two-way binding of @ref buffer. */
	std::shared_ptr<TwoWayBinding<std::string>> textBinding;
	/** @brief Forwards @ref textChanged into the binding. */
	Elv::Util::ScopedConnection<TextInput*, const std::string&> textBindingLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETEXTINPUT_HPP
