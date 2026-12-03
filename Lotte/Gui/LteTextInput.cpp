#include <Lotte/Gui/LteTextInput.hpp>
#include <Lotte/Gui/LteSkinDraw.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief True when @p byte is a UTF-8 continuation byte (`0b10xxxxxx`).
bool isContinuation(unsigned char byte) noexcept
{
	return (byte & 0xC0u) == 0x80u;
}

/// @brief True when @p character may enter the buffer.
bool acceptsCharacter(char character, bool multiline) noexcept
{
	const unsigned char byte = static_cast<unsigned char>(character);
	if (byte == '\r' || byte == 0) {
		return false;
	}
	if (byte == '\n') {
		return multiline;
	}
	// Other C0 control characters have no place in a text buffer; Tab is the one exception a
	// caller may legitimately paste.
	return byte >= 0x20u || byte == '\t';
}

} // namespace

TextInput::TextInput(bool multiline_)
	: multiline(multiline_)
{
	// Like a button, a new field is usable; `Widget` starts with every bit clear.
	setFlag(true, WidgetStateFlag::Enabled);
	setTheme(nullptr);
}

void TextInput::setText(std::string value)
{
	const TextRange before = selection();
	// Place the caret before the signal, not after it: a handler that inspects the field during
	// `textChanged` must see the state the new buffer implies.
	caretOffset = value.size();
	selectionAnchor = caretOffset;
	assign(std::move(value));
	notifySelection(before);
}

void TextInput::clear()
{
	const TextRange before = selection();
	caretOffset = 0;
	selectionAnchor = 0;
	assign(std::string());
	notifySelection(before);
}

void TextInput::truncateToLimit(std::string& text) const
{
	if (maximumLength == 0 || text.size() <= maximumLength) {
		return;
	}
	std::size_t limit = maximumLength;
	// Never cut a code point in half: back up to the last boundary.
	while (limit > 0 && limit < text.size()
		   && isContinuation(static_cast<unsigned char>(text[limit]))) {
		--limit;
	}
	text.resize(limit);
}

void TextInput::setMaxLength(std::size_t value)
{
	maximumLength = value;
	if (value > 0 && buffer.size() > value) {
		const TextRange before = selection();
		std::string truncated = buffer;
		truncateToLimit(truncated);
		assign(std::move(truncated));
		notifySelection(before);
	}
}

void TextInput::setCaret(std::size_t offset)
{
	setCaretInternal(offset, false);
}

std::size_t TextInput::snapForward(std::size_t offset) const
{
	offset = std::min(offset, buffer.size());
	while (offset < buffer.size()
		   && isContinuation(static_cast<unsigned char>(buffer[offset]))) {
		++offset;
	}
	return offset;
}

void TextInput::setCaretInternal(std::size_t offset, bool extend)
{
	const TextRange before = selection();
	caretOffset = snapForward(offset);
	if (!extend) {
		selectionAnchor = caretOffset;
	}
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
}

void TextInput::notifySelection(const TextRange& before)
{
	// Emit last, and only when the range really moved: a host may rebuild the form in the handler,
	// so nothing here touches a member afterwards. Two empty ranges are the same answer - a
	// selection signal is about selected bytes, not about where the caret sits when none are.
	const TextRange after = selection();
	const bool unchanged = (before.empty() && after.empty()) || before == after;
	if (!unchanged) {
		selectionChanged(this);
	}
}

void TextInput::setFocus(bool value)
{
	setFocused(value);
}

void TextInput::onFocusChanged(bool value)
{
	Widget::onFocusChanged(value);
	// Every focus change restarts the blink, so the caret is visible the moment the field is entered.
	caretShown = true;
	blinkPhase = 0.0f;
	// A drag cannot outlive the focus: the release that would have ended it may never arrive.
	setFlag<WidgetStateFlag::Clicked>(false);
	focusChanged(this, value);
	if (!value) {
		editingFinished(this);
	}
}

void TextInput::assign(std::string value)
{
	caretOffset = std::min(caretOffset, value.size());
	selectionAnchor = std::min(selectionAnchor, value.size());
	const bool changed = value != buffer;
	buffer = std::move(value);
	caretOffset = std::min(caretOffset, buffer.size());
	selectionAnchor = std::min(selectionAnchor, buffer.size());
	if (changed) {
		textChanged(this, buffer);
	}
}

std::string TextInput::selectedText() const
{
	const TextRange range = selection();
	return range.empty() ? std::string() : buffer.substr(range.begin, range.length());
}

void TextInput::setSelection(std::size_t start, std::size_t length)
{
	const TextRange before = selection();
	const std::size_t clampedStart = std::min(start, buffer.size());
	const std::size_t clampedEnd =
		clampedStart + std::min(length, buffer.size() - clampedStart);
	selectionAnchor = snapForward(clampedStart);
	// The requested end snaps forward too: a half-character is not a shorter range, it is a
	// different one, so the whole code point enters the selection.
	caretOffset = std::max(selectionAnchor, snapForward(clampedEnd));
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
}

void TextInput::selectAll()
{
	setSelection(0, buffer.size());
}

void TextInput::clearSelection()
{
	if (!hasSelection()) {
		return;
	}
	setCaretInternal(selection().begin, false);
}

std::size_t TextInput::nextCodePoint(const std::string& text, std::size_t index)
{
	if (index >= text.size()) {
		return text.size();
	}
	++index;
	while (index < text.size() && isContinuation(static_cast<unsigned char>(text[index]))) {
		++index;
	}
	return index;
}

std::size_t TextInput::previousCodePoint(const std::string& text, std::size_t index)
{
	if (index == 0) {
		return 0;
	}
	--index;
	while (index > 0 && isContinuation(static_cast<unsigned char>(text[index]))) {
		--index;
	}
	return index;
}

std::size_t TextInput::lineStart(const std::string& text, std::size_t index)
{
	index = std::min(index, text.size());
	if (index == 0) {
		return 0;
	}
	const std::size_t newline = text.rfind('\n', index - 1);
	return newline == std::string::npos ? 0 : newline + 1;
}

std::size_t TextInput::lineEnd(const std::string& text, std::size_t index)
{
	index = std::min(index, text.size());
	const std::size_t newline = text.find('\n', index);
	return newline == std::string::npos ? text.size() : newline;
}

void TextInput::stepCaret(int direction, bool extend)
{
	const TextRange before = selection();
	caretOffset = direction < 0 ? previousCodePoint(buffer, caretOffset)
								: nextCodePoint(buffer, caretOffset);
	if (!extend) {
		selectionAnchor = caretOffset;
	}
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
}

void TextInput::moveCaretToLineEdge(bool toEnd, bool extend)
{
	const TextRange before = selection();
	caretOffset = toEnd ? lineEnd(buffer, caretOffset) : lineStart(buffer, caretOffset);
	if (!extend) {
		selectionAnchor = caretOffset;
	}
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
}

void TextInput::moveCaretVertical(int delta, bool extend)
{
	if (!multiline || delta == 0) {
		return;
	}
	const TextRange before = selection();
	const std::size_t start = lineStart(buffer, caretOffset);
	const std::size_t column = caretOffset - start;
	std::size_t targetStart = start;
	if (delta < 0) {
		if (start == 0) {
			return;
		}
		targetStart = lineStart(buffer, start - 1);
	} else {
		const std::size_t currentEnd = lineEnd(buffer, caretOffset);
		if (currentEnd >= buffer.size()) {
			return;
		}
		targetStart = currentEnd + 1;
	}
	caretOffset = std::min(targetStart + column, lineEnd(buffer, targetStart));
	if (!extend) {
		selectionAnchor = caretOffset;
	}
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
}

bool TextInput::deleteSelection()
{
	const TextRange range = selection();
	if (range.empty()) {
		return false;
	}
	const TextRange before = range;
	std::string edited = buffer;
	edited.erase(range.begin, range.length());
	selectionAnchor = range.begin;
	caretOffset = range.begin;
	assign(std::move(edited));
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
	return true;
}

void TextInput::replaceSelection(std::string_view text)
{
	if (readOnly) {
		return;
	}
	std::string filtered;
	filtered.reserve(text.size());
	for (const char character : text) {
		if (acceptsCharacter(character, multiline)) {
			filtered.push_back(character);
		}
	}
	if (filtered.empty()) {
		return;
	}
	const TextRange before = selection();
	const TextRange range = before;
	std::string edited = buffer;
	edited.replace(range.begin, range.length(), filtered);
	truncateToLimit(edited);
	const std::size_t caretTarget =
		std::min(range.begin + filtered.size(), edited.size());
	// An edit leaves a caret, not a selection: the range it consumed is gone, and the bytes it
	// inserted are not selected (typing over a selection then typing again keeps both characters).
	selectionAnchor = caretTarget;
	caretOffset = caretTarget;
	caretShown = true;
	blinkPhase = 0.0f;
	assign(std::move(edited));
	notifySelection(before);
}

void TextInput::deleteBeforeCaret()
{
	if (readOnly) {
		return;
	}
	// The selection comes first: a range can leave the caret at offset 0 (Shift+Home) and
	// Backspace still has to delete it, even though there is no character *before* the caret.
	if (deleteSelection()) {
		return;
	}
	if (caretOffset == 0) {
		return;
	}
	const std::size_t begin = previousCodePoint(buffer, caretOffset);
	const TextRange before = selection();
	std::string edited = buffer;
	edited.erase(begin, caretOffset - begin);
	selectionAnchor = begin;
	caretOffset = begin;
	assign(std::move(edited));
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
}

void TextInput::deleteAfterCaret()
{
	if (readOnly) {
		return;
	}
	// Symmetric with Backspace: a selection can leave the caret at the buffer's end (select all),
	// and Delete must still consume the range.
	if (deleteSelection()) {
		return;
	}
	if (caretOffset >= buffer.size()) {
		return;
	}
	const std::size_t end = nextCodePoint(buffer, caretOffset);
	const TextRange before = selection();
	std::string edited = buffer;
	edited.erase(caretOffset, end - caretOffset);
	selectionAnchor = caretOffset;
	assign(std::move(edited));
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
}

void TextInput::insertText(std::string_view text)
{
	if (readOnly || text.empty()) {
		return;
	}
	replaceSelection(text);
}

void TextInput::copySelection() const
{
	if (clipboardWrite && hasSelection()) {
		clipboardWrite(selectedText());
	}
}

void TextInput::cutSelection()
{
	// A cut is a clipboard operation first: the bytes go to the host, and only an editable field
	// also removes them. A read-only field therefore degrades to Copy instead of refusing, and a
	// field with no writer refuses the whole gesture - deleting without keeping would be a
	// destructive Delete wearing a Copy's name.
	if (!clipboardWrite || !hasSelection()) {
		return;
	}
	clipboardWrite(selectedText());
	if (!readOnly) {
		deleteSelection();
	}
}

void TextInput::pasteFromClipboard()
{
	if (readOnly || !clipboardRead) {
		return;
	}
	const std::string text = clipboardRead();
	if (!text.empty()) {
		replaceSelection(text);
	}
}

bool TextInput::keyPress(const KeyEvent& event)
{
	if (!event.pressed || !hasFocus() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	const bool shift = hasModifier(event.modifiers, KeyModifier::Shift);
	if (hasModifier(event.modifiers, KeyModifier::Control) && event.character != 0) {
		// The chords a text field owns. The printable key arrives in the event because a Control
		// chord produces no text; anything else falls through to the application.
		switch (event.character) {
		case U'a':
		case U'A':
			selectAll();
			return true;
		case U'c':
		case U'C':
			copySelection();
			return true;
		case U'x':
		case U'X':
			cutSelection();
			return true;
		case U'v':
		case U'V':
			pasteFromClipboard();
			return true;
		default:
			break;
		}
	}
	switch (event.code) {
	case KeyCode::Left:
		// A plain arrow collapses the range before it moves: Left goes to its start, Right to
		// its end, which is the direction that would otherwise step *inside* the selection.
		if (!shift && hasSelection()) {
			setCaretInternal(selection().begin, false);
		} else {
			stepCaret(-1, shift);
		}
		return true;
	case KeyCode::Right:
		if (!shift && hasSelection()) {
			setCaretInternal(selection().end, false);
		} else {
			stepCaret(1, shift);
		}
		return true;
	case KeyCode::Home:
		moveCaretToLineEdge(false, shift);
		return true;
	case KeyCode::End:
		moveCaretToLineEdge(true, shift);
		return true;
	case KeyCode::Up:
		if (!multiline) {
			return false;
		}
		moveCaretVertical(-1, shift);
		return true;
	case KeyCode::Down:
		if (!multiline) {
			return false;
		}
		moveCaretVertical(1, shift);
		return true;
	case KeyCode::Backspace:
		deleteBeforeCaret();
		return true;
	case KeyCode::Delete:
		deleteAfterCaret();
		return true;
	case KeyCode::Enter:
		if (multiline) {
			insertText("\n");
		} else {
			returnPressed(this);
			editingFinished(this);
		}
		return true;
	case KeyCode::Escape:
		setFocus(false);
		return true;
	case KeyCode::Tab:
		// Focus traversal is the application's job; the field must not swallow the key.
		return false;
	case KeyCode::PageUp:
	case KeyCode::PageDown:
	case KeyCode::Unknown:
		return false;
	}
	return false;
}

std::size_t TextInput::indexAtPoint(const glm::fvec2& offset) const
{
	if (buffer.empty() || !measurer) {
		return buffer.size();
	}
	// The measurement uses the attributes the last paint used, because that is the line the user
	// clicked on; before the first paint the field's own attributes are the best available answer.
	const bool paintedOnce = painted.bottomRight.x > painted.topLeft.x;
	const Text::TextAttributes& attributes = paintedOnce ? painted.attributes : textAttributes;
	glm::fvec2 boxMin = paintedOnce ? glm::min(painted.topLeft, painted.bottomRight)
									: topLeft() + glm::max(style.padding, glm::fvec2(0.0f));
	glm::fvec2 boxMax = paintedOnce ? glm::max(painted.topLeft, painted.bottomRight)
									: bottomRight() - glm::max(style.padding, glm::fvec2(0.0f));
	if (boxMax.x < boxMin.x) {
		boxMax.x = boxMin.x;
	}
	if (boxMax.y < boxMin.y) {
		boxMax.y = boxMin.y;
	}

	std::size_t lineCount = 1;
	for (const char character : buffer) {
		if (character == '\n') {
			++lineCount;
		}
	}
	const glm::fvec2 measured = measurer(buffer, attributes);
	const float lineHeight = measured.y > 0.0f ? measured.y / float(lineCount) : 0.0f;
	if (lineHeight <= 0.0f) {
		return buffer.size();
	}
	// The painter centres the block vertically in its box (see `TextBlock`), so the first line
	// starts where the centring puts it - not at the box's top edge.
	const float textTop = boxMin.y + std::max((boxMax.y - boxMin.y - measured.y) * 0.5f, 0.0f);
	int line = int(std::floor((offset.y - textTop) / lineHeight));
	line = std::max(0, std::min(line, int(lineCount) - 1));
	std::size_t begin = 0;
	for (int index = 0; index < line; ++index) {
		begin = lineEnd(buffer, begin) + 1;
	}
	const std::size_t end = std::min(lineEnd(buffer, begin), buffer.size());
	const float x = offset.x - boxMin.x;

	// Nearest code-point boundary, measured from the line's start: clicking the left half of a
	// character puts the caret before it, the right half after it.
	std::size_t best = begin;
	float bestDistance = std::abs(x);
	for (std::size_t index = begin; index < end; index = nextCodePoint(buffer, index)) {
		const std::size_t next = nextCodePoint(buffer, index);
		const float width = measurer(buffer.substr(begin, next - begin), attributes).x;
		const float distance = std::abs(x - width);
		if (distance < bestDistance) {
			bestDistance = distance;
			best = next;
		}
	}
	return best;
}

bool TextInput::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (state == 0) {
		// The release belongs to the press that set the bit, even when it happened elsewhere.
		setFlag<WidgetStateFlag::Clicked>(false);
		return true;
	}
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	// The press bit keeps the scene delivering motion while the button is held, which is what
	// turns a press and a drag into one range instead of two commands.
	setFlag<WidgetStateFlag::Clicked>(true);
	setFocus(true);
	const bool extend = hasModifier(pointerModifiers(), KeyModifier::Shift);
	setCaretInternal(indexAtPoint(offset), extend);
	return true;
}

void TextInput::onPointerMove(const glm::fvec2& offset)
{
	if (!getFlag(WidgetStateFlag::Clicked) || !hasFocus() || !measurer
		|| !getFlag(WidgetStateFlag::Enabled)) {
		return;
	}
	// Dragging moves the caret with the anchor fixed, so the range grows and shrinks under the
	// pointer; `setCaretInternal` clamps to the buffer as usual.
	setCaretInternal(indexAtPoint(offset), true);
}

void TextInput::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());

	const auto skin = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::TextBox, state())
		: std::nullopt;

	// The caption comes first, because the frame has to leave room for it: the painter lays a block
	// out *centred* in its box, so a box shorter than one line spills the glyphs over the frame's
	// bands - which is what "the text is on the border" looks like. The bands are fitted to the line
	// and then the same numbers place the frame and the text; the two cannot drift.
	painted.text = buffer.empty() ? placeholderText : buffer;
	painted.attributes = textAttributes;
	if (themedTheme != nullptr) {
		// The theme's own text for the field: the attribute default is black, which on a dark
		// field is *invisible* - the buffer was being drawn all along, in the colour of the
		// background, which is why typing looked like it did nothing.
		if (const std::optional<Lotte::Text::TextAttributes> styled =
				themedTheme->elementTextStyle(ThemeElement::TextBox, state())) {
			painted.attributes = *styled;
		}
	}
	if (buffer.empty()) {
		painted.attributes.colour = style.placeholder;
	}

	const glm::fvec2 extent = maximum - minimum;
	const glm::fvec2 inset = glm::max(style.padding, glm::fvec2(0.0f));
	const float line = std::max(painted.attributes.size, 1.0f);
	// The padding yields before the line does: a field too short for both keeps the text legible and
	// loses the breathing room, because text on the border is the worse of the two.
	const float verticalPadding = std::min(inset.y, std::max((extent.y - line) * 0.5f, 0.0f));
	glm::fvec4 bands(0.0f);
	if (skin.has_value() && skin->binding.texture != 0u) {
		bands = fittedBorders(*skin, extent, glm::fvec2(line, line + 2.0f * verticalPadding));
		// Nine quads with the fitted bands: the rim keeps its authored width whenever the field can
		// hold one line, and yields to the line when it cannot.
		drawSkin(renderer, *skin, minimum, maximum, glm::fvec4(1.0f), bands);
	} else {
		ColouredQuad quad;
		quad.topLeft = minimum;
		quad.bottomRight = maximum;
		quad.colour = !getFlag(WidgetStateFlag::Enabled) ? style.backgroundDisabled
						: (hasFocus() ? style.backgroundFocused : style.background);
		renderer.render(quad);
	}

	const glm::fvec2 contentInset(std::max(inset.x, bands.x), std::max(verticalPadding, bands.y));
	painted.topLeft = minimum + contentInset;
	painted.bottomRight = glm::max(maximum - contentInset, painted.topLeft);
	painted.align = LabelAlign::Left;
	painted.caret = buffer.empty() ? TextBlock::NoCaret : caretOffset;
	painted.caretVisible = caretVisible();
	// The plate is only a report: the painter knows where the bytes land, so it draws the range and
	// the field only says which bytes and what colour. An empty range is the caret case.
	painted.selection = hasSelection() ? selection() : TextRange {};
	painted.selectionColour = hasFocus() ? style.selection : style.selectionInactive;
	if (painter) {
		painter(painted, renderer);
	}
}

void TextInput::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void TextInput::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

void TextInput::timedUpdate(float deltaSeconds)
{
	if (!hasFocus()) {
		return;
	}
	blinkPhase += std::max(deltaSeconds, 0.0f);
	// Half a second on, half a second off; every edit resets the phase so the caret is visible for
	// a moment after a keystroke.
	while (blinkPhase >= 0.5f) {
		blinkPhase -= 0.5f;
		caretShown = !caretShown;
	}
}

} // namespace Gui
} // namespace Lotte
