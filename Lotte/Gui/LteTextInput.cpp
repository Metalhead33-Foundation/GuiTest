#include <Lotte/Gui/LteTextInput.hpp>
#include <algorithm>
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
	assign(std::move(value));
	caretOffset = buffer.size();
}

void TextInput::clear()
{
	assign(std::string());
	caretOffset = 0;
}

void TextInput::setMaxLength(std::size_t value)
{
	maximumLength = value;
	if (value > 0 && buffer.size() > value) {
		std::string truncated = buffer.substr(0, value);
		// Never cut a code point in half: back up to the last boundary.
		while (!truncated.empty()
			   && isContinuation(static_cast<unsigned char>(buffer[truncated.size()]))) {
			truncated.pop_back();
		}
		assign(std::move(truncated));
	}
}

void TextInput::setCaret(std::size_t offset)
{
	caretOffset = std::min(offset, buffer.size());
	// Snap forward out of the middle of a code point.
	while (caretOffset < buffer.size()
		   && isContinuation(static_cast<unsigned char>(buffer[caretOffset]))) {
		++caretOffset;
	}
	caretShown = true;
	blinkPhase = 0.0f;
}

void TextInput::setFocus(bool value)
{
	if (value == focused) {
		return;
	}
	focused = value;
	caretShown = true;
	blinkPhase = 0.0f;
	focusChanged(this, focused);
	if (!focused) {
		editingFinished(this);
	}
}

void TextInput::assign(std::string value)
{
	caretOffset = std::min(caretOffset, value.size());
	const bool changed = value != buffer;
	buffer = std::move(value);
	caretOffset = std::min(caretOffset, buffer.size());
	if (changed) {
		textChanged(this, buffer);
	}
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

void TextInput::stepCaret(int direction)
{
	caretOffset = direction < 0 ? previousCodePoint(buffer, caretOffset)
								: nextCodePoint(buffer, caretOffset);
	caretShown = true;
	blinkPhase = 0.0f;
}

void TextInput::moveCaretToLineEdge(bool toEnd)
{
	caretOffset = toEnd ? lineEnd(buffer, caretOffset) : lineStart(buffer, caretOffset);
	caretShown = true;
	blinkPhase = 0.0f;
}

void TextInput::moveCaretVertical(int delta)
{
	if (!multiline || delta == 0) {
		return;
	}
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
	caretShown = true;
	blinkPhase = 0.0f;
}

void TextInput::deleteBeforeCaret()
{
	if (readOnly || caretOffset == 0) {
		return;
	}
	const std::size_t begin = previousCodePoint(buffer, caretOffset);
	std::string edited = buffer;
	edited.erase(begin, caretOffset - begin);
	caretOffset = begin;
	assign(std::move(edited));
	caretShown = true;
	blinkPhase = 0.0f;
}

void TextInput::deleteAfterCaret()
{
	if (readOnly || caretOffset >= buffer.size()) {
		return;
	}
	const std::size_t end = nextCodePoint(buffer, caretOffset);
	std::string edited = buffer;
	edited.erase(caretOffset, end - caretOffset);
	assign(std::move(edited));
	caretShown = true;
	blinkPhase = 0.0f;
}

void TextInput::insertText(std::string_view text)
{
	if (readOnly || text.empty()) {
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
	std::string edited = buffer;
	edited.insert(caretOffset, filtered);
	if (maximumLength > 0 && edited.size() > maximumLength) {
		std::size_t limit = maximumLength;
		while (limit < edited.size()
			   && isContinuation(static_cast<unsigned char>(edited[limit]))) {
			--limit;
		}
		edited.resize(limit);
	}
	const std::size_t caretTarget = caretOffset + filtered.size();
	caretOffset = std::min(caretTarget, edited.size());
	assign(std::move(edited));
	caretShown = true;
	blinkPhase = 0.0f;
}

bool TextInput::keyPress(const KeyEvent& event)
{
	if (!event.pressed || !focused || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	switch (event.code) {
	case KeyCode::Left:
		stepCaret(-1);
		return true;
	case KeyCode::Right:
		stepCaret(1);
		return true;
	case KeyCode::Home:
		moveCaretToLineEdge(false);
		return true;
	case KeyCode::End:
		moveCaretToLineEdge(true);
		return true;
	case KeyCode::Up:
		if (!multiline) {
			return false;
		}
		moveCaretVertical(-1);
		return true;
	case KeyCode::Down:
		if (!multiline) {
			return false;
		}
		moveCaretVertical(1);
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

bool TextInput::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)clicks;
	if (state != 0) {
		setFocus(true);
		// A real editor maps the click to a caret position; that needs glyph metrics, which the
		// painter owns. Until then the caret goes to the end, which is what a form field does
		// when it is tabbed into.
		setCaret(buffer.size());
	}
	return true;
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
	if (skin) {
		ColouredTexturedQuad quad;
		quad.topLeft = minimum;
		quad.bottomRight = maximum;
		quad.uv[0] = skin->uv[0];
		quad.uv[1] = skin->uv[1];
		quad.binding = skin->binding;
		quad.colour = skin->tint;
		renderer.render(quad);
	} else {
		ColouredQuad quad;
		quad.topLeft = minimum;
		quad.bottomRight = maximum;
		quad.colour = !getFlag(WidgetStateFlag::Enabled) ? style.backgroundDisabled
								   : (focused ? style.backgroundFocused : style.background);
		renderer.render(quad);
	}

	glm::fvec2 inset = glm::max(style.padding, glm::fvec2(0.0f));
	glm::fvec2 border(0.0f);
	if (skin && skin->sourceSize.x > 0.0f && skin->sourceSize.y > 0.0f) {
		// A frame skin's border is painted *inside* the widget rectangle, so the text has to start
		// after it. The bands are source pixels, and the skin is stretched to the widget, so they
		// scale with it - the same proportion the art is drawn at.
		const glm::fvec2 extent = glm::max(maximum - minimum, glm::fvec2(1.0f));
		const glm::fvec2 scale = extent / skin->sourceSize;
		border = glm::fvec2(std::max(skin->slice.left, skin->slice.right) * scale.x,
							std::max(skin->slice.top, skin->slice.bottom) * scale.y);
	}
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
	painted.topLeft = minimum + glm::max(inset, border);
	painted.bottomRight = glm::max(maximum - glm::max(inset, border), painted.topLeft);
	painted.align = LabelAlign::Left;
	painted.caret = buffer.empty() ? TextBlock::NoCaret : caretOffset;
	painted.caretVisible = caretVisible();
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
	if (!focused) {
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
