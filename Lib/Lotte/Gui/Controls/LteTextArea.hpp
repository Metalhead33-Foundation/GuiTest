#ifndef LTETEXTAREA_HPP
#define LTETEXTAREA_HPP
/**
 * @file LteTextArea.hpp
 * @brief Multi-line editable text area with word wrap, scrollbars, selection and undo/redo.
 *
 * `TextArea` composes Lotte's existing multi-line `TextInput` (UTF-8 buffer, selection,
 * clipboard, undo/redo and IME composition) alongside vertical and horizontal `ScrollBar`s,
 * adding UAX#14 soft word wrapping (`Lotte::Text::isLineBreakAllowed`), vertical/horizontal
 * viewport scrolling, wheel scrolling, `PageUp`/`PageDown` caret movement, and scissor-clipped
 * rendering through `GuiRenderer::pushClip()`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Controls/LteScrollBar.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One wrapped visual line mapped onto byte offsets of the underlying UTF-8 buffer. */
struct VisualLine {
	/** @brief First byte of the line inside `TextArea::text()`. */
	std::size_t byteBegin = 0;
	/** @brief Past-the-end byte of the line (excluding the trailing `'\n'`). */
	std::size_t byteEnd = 0;
	/** @brief Zero-based logical paragraph index (number of preceding `'\n'` characters). */
	std::size_t logicalLine = 0;
	/** @brief Measured width of the visual line, in pixels. */
	float width = 0.0f;
};

/** @brief Fallback metrics and appearance of @ref TextArea. */
struct TextAreaStyle {
	/** @brief Scrollbar thickness in pixels. */
	float barThickness = 12.0f;
	/** @brief Inner padding around the text viewport, in pixels. */
	glm::fvec2 padding { 6.0f, 4.0f };
	/** @brief Line advance height in pixels when not overridden by text attributes. */
	float lineHeight = 18.0f;
	/** @brief Approximate character width used when no @ref TextMeasurer is installed. */
	float fallbackCharWidth = 8.0f;
	/** @brief Number of lines scrolled per wheel notch. */
	float wheelScrollLines = 3.0f;
	/** @brief Background fill when unfocused. */
	glm::fvec4 background { 0.10f, 0.11f, 0.14f, 1.0f };
	/** @brief Background fill while focused. */
	glm::fvec4 backgroundFocused { 0.13f, 0.15f, 0.19f, 1.0f };
	/** @brief Active selection highlight colour. */
	glm::fvec4 selection { 0.22f, 0.39f, 0.66f, 0.70f };
	/** @brief Inactive selection highlight colour. */
	glm::fvec4 selectionInactive { 0.46f, 0.48f, 0.53f, 0.38f };
	/** @brief Placeholder text colour. */
	glm::fvec4 placeholder { 0.55f, 0.57f, 0.62f, 1.0f };
};

/** @brief Multi-line text editor composing @ref TextInput with word wrap and scrollbars. */
class MH_LOTTE_API TextArea : public Widget {
public:
	/** @brief Creates an empty word-wrapped multi-line text area. */
	TextArea();

	/// @name Text and buffer state
	///@{
	/** @brief Underlying UTF-8 text buffer. */
	const std::string& text() const noexcept { return editor_.text(); }
	/** @brief Replaces the text buffer and invalidates visual wrapping. */
	void setText(std::string value);
	/** @brief Clears the text buffer. */
	void clear();
	/** @brief Maximum byte length (`0` means unlimited). */
	std::size_t maxLength() const noexcept { return editor_.maxLength(); }
	/** @brief Updates the maximum byte length. */
	void setMaxLength(std::size_t value);
	/** @brief Whether the control is read-only. */
	bool isReadOnly() const noexcept { return editor_.isReadOnly(); }
	/** @brief Sets read-only mode. */
	void setReadOnly(bool value) noexcept { editor_.setReadOnly(value); }
	/** @brief Direct access to the composed multi-line @ref TextInput. */
	TextInput& editor() noexcept { return editor_; }
	/** @brief Direct access to the composed multi-line @ref TextInput (const). */
	const TextInput& editor() const noexcept { return editor_; }
	///@}

	/// @name Caret, selection and history
	///@{
	/** @brief Current caret offset in UTF-8 bytes. */
	std::size_t caret() const noexcept { return editor_.caret(); }
	/** @brief Moves the caret and ensures it is visible. */
	void setCaret(std::size_t offset);
	/** @brief Selected byte range. */
	TextRange selection() const noexcept { return editor_.selection(); }
	/** @brief First selected byte. */
	std::size_t selectionStart() const noexcept { return editor_.selectionStart(); }
	/** @brief Selected byte count. */
	std::size_t selectionLength() const noexcept { return editor_.selectionLength(); }
	/** @brief Selected UTF-8 substring. */
	std::string selectedText() const { return editor_.selectedText(); }
	/** @brief True when a non-empty range is selected. */
	bool hasSelection() const noexcept { return editor_.hasSelection(); }
	/** @brief Selects `[start, start + length)` in bytes. */
	void setSelection(std::size_t start, std::size_t length);
	/** @brief Selects the entire buffer. */
	void selectAll();
	/** @brief Collapses any selection at its start. */
	void clearSelection();
	/** @brief Undoes the last edit. */
	bool undo();
	/** @brief Redoes the last undone edit. */
	bool redo();
	/** @brief Whether undo is available. */
	bool canUndo() const noexcept { return editor_.canUndo(); }
	/** @brief Whether redo is available. */
	bool canRedo() const noexcept { return editor_.canRedo(); }
	/** @brief Number of stored undo steps. */
	std::size_t undoDepth() const noexcept { return editor_.undoDepth(); }
	/** @brief Clears both undo and redo stacks. */
	void clearHistory() noexcept { editor_.clearHistory(); }
	///@}

	/// @name Clipboard, IME and services
	///@{
	/** @brief Copies the current selection through the installed clipboard service. */
	void copySelection() const { editor_.copySelection(); }
	/** @brief Cuts the current selection. */
	void cutSelection();
	/** @brief Pastes from the installed clipboard service. */
	void pasteFromClipboard();
	/** @brief Installs a multi-format clipboard service. */
	void setClipboard(Clipboard value) noexcept { editor_.setClipboard(std::move(value)); }
	/** @brief Installs a plain-text clipboard read/write pair. */
	void setClipboard(std::function<std::string()> read,
					  std::function<void(std::string_view)> write);
	/** @brief Installs the text painter used for lines, selection and caret. */
	void setPainter(TextPainter value) noexcept { editor_.setPainter(std::move(value)); }
	/** @brief Installs the text measurer used for wrapping and hit-testing. */
	void setTextMeasurer(TextMeasurer value) noexcept;
	/** @brief Current text attributes. */
	const Text::TextAttributes& attributes() const noexcept { return editor_.attributes(); }
	/** @brief Replaces text attributes and invalidates wrapping. */
	void setAttributes(const Text::TextAttributes& value) noexcept;
	/** @brief Placeholder text shown while empty. */
	const std::string& placeholder() const noexcept { return editor_.placeholder(); }
	/** @brief Replaces placeholder text. */
	void setPlaceholder(std::string value) { editor_.setPlaceholder(std::move(value)); }
	/** @brief Applies a theme to the frame and scrollbars. */
	void setTheme(const Theme* theme) noexcept;
	/** @brief Installs a popup host for the editor's context menu. */
	void setPopupHost(PopupHost* host) noexcept { editor_.setPopupHost(host); }
	/** @brief Shows pre-edit IME text. */
	void setCompositionText(std::string_view text, int cursorBytes = -1)
	{
		editor_.setCompositionText(text, cursorBytes);
	}
	/** @brief Commits IME composition. */
	void commitComposition(std::string_view committed);
	/** @brief Cancels IME composition. */
	void cancelComposition() { editor_.cancelComposition(); }
	/** @brief True while IME composition is active. */
	bool isComposing() const noexcept { return editor_.isComposing(); }
	///@}

	/// @name Wrapping and scrolling
	///@{
	/** @brief Whether soft word wrapping is enabled. */
	bool isWordWrap() const noexcept { return wordWrap_; }
	/** @brief Enables or disables soft word wrapping. */
	void setWordWrap(bool enabled);
	/** @brief Current fallback metrics and colours. */
	const TextAreaStyle& textAreaStyle() const noexcept { return style_; }
	/** @brief Replaces fallback metrics and colours. */
	void setTextAreaStyle(const TextAreaStyle& value);
	/** @brief Wrapped visual lines covering the current text buffer. */
	const std::vector<VisualLine>& visualLines() const;
	/** @brief Number of wrapped visual lines (at least 1). */
	std::size_t visualLineCount() const { return visualLines().size(); }
	/** @brief Maps a byte offset to `(visualLineIndex, byteColumn)`. */
	std::pair<std::size_t, std::size_t> visualLineColumnOf(std::size_t byteOffset) const;
	/** @brief Maps `(visualLineIndex, byteColumn)` back to a clamped UTF-8 byte offset. */
	std::size_t byteOffsetAtVisual(std::size_t lineIndex, std::size_t byteColumn) const;
	/** @brief Current vertical scroll offset, in pixels. */
	float verticalScroll() const noexcept { return scrollOffset_.y; }
	/** @brief Sets the vertical scroll offset, clamped to valid range. */
	void setVerticalScroll(float pixels);
	/** @brief Current horizontal scroll offset, in pixels. */
	float horizontalScroll() const noexcept { return scrollOffset_.x; }
	/** @brief Sets the horizontal scroll offset, clamped to valid range. */
	void setHorizontalScroll(float pixels);
	/** @brief Maximum valid scroll offsets `(maxX, maxY)` in pixels. */
	glm::fvec2 maximumScrollOffset() const noexcept;
	/** @brief Adjusts scroll offsets by @p delta, clamped. */
	void scrollBy(glm::fvec2 delta);
	/** @brief Handles a mouse-wheel event (positive @p deltaLines scrolls up). */
	bool handleWheel(float deltaLines);
	/** @brief Scrolls the viewport so the caret's visual line is visible. */
	void ensureCaretVisible();
	/** @brief Effective text viewport rectangle (excluding padding and visible scrollbars). */
	Gfx::PixelRect viewportRect() const noexcept;
	/** @brief Effective line height in pixels. */
	float effectiveLineHeight() const noexcept;
	/** @brief Forwards keyboard text input directly to the composed editor. */
	void insertText(std::string_view text);
	///@}

	/// @name Accessibility
	///@{
	/** @brief TextInput role. */
	AccessibleRole accessibleRole() const noexcept override { return AccessibleRole::TextInput; }
	/** @brief Accessible snapshot mirroring the composed editor. */
	AccessibleInfo accessibleInfo() const override;
	///@}

	/// @name Widget
	///@{
	/** @brief I-beam pointer cursor. */
	PointerCursor pointerCursor() const noexcept override { return PointerCursor::Text; }
	/** @brief Keyboard focusable control. */
	bool selectable() const noexcept override { return true; }
	/** @brief Caret communicates focus instead of a dashed ring. */
	bool wantsFocusRing() const noexcept override { return false; }
	/** @brief Propagates focus to the composed editor. */
	void onFocusChanged(bool value) override;
	/** @brief Handles `PageUp`/`PageDown` over visual lines and forwards all other keys to @ref editor(). */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Routes scrollbar interaction first, then places/drags the caret in text space. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Forwards active scrollbar or selection drags. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Brackets wrapped text inside `GuiRenderer::pushClip(viewportRect())`. */
	bool rendersOwnChildren() const noexcept override { return true; }
	/** @brief Renders background, clipped visual lines, selection/caret and active scrollbars. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields visible scrollbars. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields visible scrollbars. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted when the buffer text changes. */
	Elv::Util::Signal<TextArea*, const std::string&> textChanged;
	/** @brief Emitted when the viewport scroll offset changes. */
	Elv::Util::Signal<TextArea*, glm::fvec2> scrollChanged;

protected:
	/** @brief Advances the caret blink phase. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Recomputes @ref visualLines_ when invalidated. */
	void ensureVisualLines() const;
	/** @brief Updates scrollbar visibility, bounds and ranges. */
	void updateLayout() const;
	/** @brief Measures one UTF-8 slice in pixels. */
	float measureSlice(std::string_view slice) const;
	/** @brief Moves the caret by @p lineDelta visual lines (used by PageUp/PageDown). */
	void moveCaretVisualLines(int lineDelta, bool extend);
	/** @brief Maps a widget-local point to the nearest byte offset inside @ref visualLines_. */
	std::size_t byteOffsetAtPoint(const glm::fvec2& point) const;
	/** @brief Applies clamping and emits @ref scrollChanged when offset changes. */
	void setScrollClamped(glm::fvec2 next);

	TextInput editor_;
	mutable ScrollBar verticalBar_;
	mutable ScrollBar horizontalBar_;
	TextAreaStyle style_;
	const Theme* themedTheme_ = nullptr;
	bool wordWrap_ = true;
	mutable bool visualLinesDirty_ = true;
	mutable float lastWrapWidth_ = -1.0f;
	mutable std::string lastWrappedText_;
	mutable std::vector<VisualLine> visualLines_;
	mutable float maxLineWidth_ = 0.0f;
	mutable glm::fvec2 scrollOffset_ { 0.0f };
	mutable glm::fvec2 maxScroll_ { 0.0f };
	mutable bool showVertical_ = false;
	mutable bool showHorizontal_ = false;
	mutable bool updatingBars_ = false;
	bool draggingText_ = false;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETEXTAREA_HPP
