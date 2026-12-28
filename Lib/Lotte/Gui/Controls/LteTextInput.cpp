#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Text/LteRichText.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <Lotte/Text/LteWordBreak.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/** @brief Edits kept on one undo stack; the oldest falls off beyond it. */
constexpr std::size_t UndoLimit = 100;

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
	// Other C0 control characters and DEL have no place in a text buffer; Tab is the one exception
	// a caller may legitimately paste.
	return (byte >= 0x20u && byte != 0x7fu) || byte == '\t';
}

/// @brief True when @p text is a prefix-valid number in @p radix.
///
/// "Prefix-valid" is the point: `-`, `0x` and a trailing `.` have to be typeable states on the
/// way to a complete number, while a letter in a decimal field is rejected immediately.
bool numericCandidate(std::string_view text, int radix, bool fraction) noexcept
{
	if (radix < 2 || radix > 36) return true;
	std::size_t index = 0;
	if (!text.empty() && (text.front() == '-' || text.front() == '+')) {
		++index;
	}
	if (radix == 16 && text.size() >= index + 2 && text[index] == '0'
		&& (text[index + 1] == 'x' || text[index + 1] == 'X')) {
		index += 2;
	}
	bool dotUsed = false;
	for (; index < text.size(); ++index) {
		const char character = text[index];
		if (fraction && character == '.' && !dotUsed) {
			dotUsed = true;
			continue;
		}
		const int digit = character >= '0' && character <= '9' ? character - '0'
			: character >= 'a' && character <= 'z' ? character - 'a' + 10
			: character >= 'A' && character <= 'Z' ? character - 'A' + 10
			: -1;
		if (digit < 0 || digit >= radix) {
			return false;
		}
	}
	return true;
}

} // namespace

TextInput::TextInput(bool multiline_)
	: multiline(multiline_)
{
	// Like a button, a new field is usable; `Widget` starts with every bit clear.
	setFlag(true, WidgetStateFlag::Enabled);
	setTheme(nullptr);
}

TextInput::~TextInput()
{
	contextLink.disconnect();
	if (contextHost != nullptr && contextMenu) {
		contextHost->closeContent(contextMenu.get());
	}
}

bool TextInput::showContextMenu(const glm::fvec2& offset)
{
	if (contextHost == nullptr) {
		return false;
	}
	if (!contextMenu) {
		contextMenu = std::make_shared<Menu>();
		contextLink = Elv::Util::ScopedConnection<Menu*, int>(
			contextMenu->triggered.connect([this](Menu*, int index) {
				if (index == 0) {
					cutSelection();
				} else if (index == 1) {
					copySelection();
				} else if (index == 2) {
					pasteFromClipboard();
				}
			}));
	}
	MenuItem cut;
	cut.text = "&Cut";
	cut.enabled = hasSelection() && !readOnly;
	MenuItem copy;
	copy.text = "&Copy";
	copy.enabled = hasSelection();
	MenuItem paste;
	paste.text = "&Paste";
	paste.enabled = !readOnly && clipboardService.canRead();
	contextMenu->setItems({ cut, copy, paste });
	contextMenu->setTextPainter(painter);
	contextMenu->setTextMeasurer(measurer);
	contextMenu->setTheme(themedTheme);
	contextMenu->setPopupHost(contextHost);

	const glm::fvec2 extent = contextMenu->preferredSize();
	const glm::fvec2 point = topLeft() + offset;
	float x = point.x;
	float y = point.y;
	if (const glm::fvec2* bounds = contextHost->bounds()) {
		x = std::clamp(x, bounds[0].x, std::max(bounds[0].x, bounds[1].x - extent.x));
		y = std::clamp(y, bounds[0].y, std::max(bounds[0].y, bounds[1].y - extent.y));
	}
	contextMenu->setPosition(glm::fvec2(x, y), glm::fvec2(x + extent.x, y + extent.y));
	contextMenu->setCurrentIndex(contextMenu->firstSelectableIndex());
	contextHost->open(contextMenu);
	return true;
}

void TextInput::setText(std::string value)
{
	// A programmatic set is a new baseline, not an edit the user made: an undo that went back
	// through it would resurrect text the host replaced. A composition over the old buffer is
	// cancelled rather than committed over the new one.
	cancelComposition();
	clearHistory();
	const TextRange before = selection();
	// Place the caret before the signal, not after it: a handler that inspects the field during
	// `textChanged` must see the state the new buffer implies.
	caretOffset = value.size();
	selectionAnchor = caretOffset;
	assign(std::move(value));
	notifySelection(before);
}

void TextInput::bindText(std::shared_ptr<BindingValue<std::string>> value)
{
	textBindingLink.disconnect();
	textBinding.reset();
	if (!value) {
		return;
	}
	textBinding = std::make_shared<TwoWayBinding<std::string>>(
		std::move(value), [this] { return buffer; },
		[this](const std::string& next) { setText(next); });
	textBindingLink = Elv::Util::ScopedConnection<TextInput*, const std::string&>(
		textChanged.connect([this](TextInput*, const std::string&) {
			if (textBinding) {
				textBinding->push();
			}
		}));
}

void TextInput::clear()
{
	cancelComposition();
	clearHistory();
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
	// A limit change is a policy change: an old snapshot may hold text the new limit would reject,
	// so the history starts again rather than restoring something that has to be truncated.
	clearHistory();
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

void TextInput::setHorizontalScroll(float offset)
{
	const float maximum = maximumHorizontalScroll();
	scrollOffset = std::clamp(offset, 0.0f, maximum);
}

float TextInput::maximumHorizontalScroll() const
{
	if (!measurer || buffer.empty()) {
		return 0.0f;
	}
	const float contentWidth = std::max(size().x - 2.0f * std::max(style.padding.x, 0.0f),
										0.0f);
	float widest = 0.0f;
	std::size_t begin = 0;
	while (begin <= buffer.size()) {
		const std::size_t end = lineEnd(buffer, begin);
		widest = std::max(widest, measurer(buffer.substr(begin, end - begin), textAttributes).x);
		if (end >= buffer.size()) {
			break;
		}
		begin = end + 1;
	}
	return std::max(widest - contentWidth, 0.0f);
}

void TextInput::ensureCaretVisible(float contentWidth)
{
	if (!measurer || buffer.empty()) {
		scrollOffset = 0.0f;
		return;
	}
	const std::size_t begin = lineStart(buffer, caretOffset);
	const float caretX = measurer(buffer.substr(begin, caretOffset - begin), textAttributes).x;
	if (caretX < scrollOffset) {
		scrollOffset = caretX;
	} else if (contentWidth > 0.0f && caretX > scrollOffset + contentWidth) {
		scrollOffset = caretX - contentWidth;
	}
	scrollOffset = std::clamp(scrollOffset, 0.0f, maximumHorizontalScroll());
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

void TextInput::clearHistory() noexcept
{
	undoHistory.clear();
	redoHistory.clear();
}

void TextInput::pushHistory()
{
	undoHistory.push_back(Snapshot { buffer, caretOffset, selectionAnchor });
	if (undoHistory.size() > UndoLimit) {
		undoHistory.erase(undoHistory.begin());
	}
	redoHistory.clear();
}

void TextInput::restore(const Snapshot& snapshot)
{
	const TextRange before = selection();
	const bool changed = buffer != snapshot.text;
	buffer = snapshot.text;
	caretOffset = std::min(snapshot.caret, buffer.size());
	selectionAnchor = std::min(snapshot.anchor, buffer.size());
	caretShown = true;
	blinkPhase = 0.0f;
	if (changed) {
		textChanged(this, buffer);
	}
	notifySelection(before);
}

bool TextInput::undo()
{
	if (readOnly || undoHistory.empty()) {
		return false;
	}
	Snapshot current { buffer, caretOffset, selectionAnchor };
	const Snapshot previous = undoHistory.back();
	undoHistory.pop_back();
	redoHistory.push_back(std::move(current));
	restore(previous);
	return true;
}

bool TextInput::redo()
{
	if (readOnly || redoHistory.empty()) {
		return false;
	}
	Snapshot current { buffer, caretOffset, selectionAnchor };
	const Snapshot next = redoHistory.back();
	redoHistory.pop_back();
	undoHistory.push_back(std::move(current));
	if (undoHistory.size() > UndoLimit) {
		undoHistory.erase(undoHistory.begin());
	}
	restore(next);
	return true;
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
	pushHistory();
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
	// The filter sees the buffer the edit would leave behind. Rejecting here means the caret,
	// selection and undo history are exactly as they were before the key press.
	if (inputFilter && !inputFilter(edited)) {
		return;
	}
	pushHistory();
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
	pushHistory();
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
	pushHistory();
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
	// Typing over a pre-edit drops the composition first: the buffer must never keep a stale
	// pre-edit after an ordinary insertion.
	cancelComposition();
	replaceSelection(text);
}

bool TextInput::isNumericCandidate(std::string_view text, int radix, bool fraction) noexcept
{
	return numericCandidate(text, radix, fraction);
}

void TextInput::setInputMode(TextInputMode value)
{
	mode = value;
	switch (value) {
		case TextInputMode::Text:
			inputFilter = {};
			break;
		case TextInputMode::Integer:
			inputFilter = [](std::string_view text) {
				return numericCandidate(text, 10, false);
			};
			break;
		case TextInputMode::Decimal:
			inputFilter = [](std::string_view text) {
				return numericCandidate(text, 10, true);
			};
			break;
		case TextInputMode::Hexadecimal:
			inputFilter = [](std::string_view text) {
				return numericCandidate(text, 16, false);
			};
			break;
	}
}

bool TextInput::isWordCodePoint(char32_t codepoint) noexcept
{
	return Lotte::Text::isWordCodePoint(codepoint);
}

char32_t TextInput::codePointAt(const std::string& text, std::size_t index)
{
	if (index >= text.size()) {
		return 0;
	}
	const std::size_t next = std::min(nextCodePoint(text, index), text.size());
	const std::u32string decoded = Lotte::Text::decodeUtf8(text.substr(index, next - index));
	return decoded.empty() ? 0 : decoded.front();
}

std::size_t TextInput::nextWordBoundary(const std::string& text, std::size_t index) const
{
	std::size_t position = std::min(index, text.size());
	if (wordSegmenter) {
		const std::size_t boundary = wordSegmenter(text, position, 1);
		return snapForward(std::min(boundary, text.size()));
	}
	if (position < text.size()
		&& Lotte::Text::isIdeographic(codePointAt(text, position))) {
		// Without a dictionary, one Han ideograph is one word; a kana/Hangul run stays a run.
		return nextCodePoint(text, position);
	}
	// Skip the run the caret is in, then the next one; the result is the start of the following
	// word, which is where Control+Right stops.
	while (position < text.size() && !isWordCodePoint(codePointAt(text, position))) {
		position = nextCodePoint(text, position);
	}
	while (position < text.size() && isWordCodePoint(codePointAt(text, position))) {
		position = nextCodePoint(text, position);
	}
	return position;
}

std::size_t TextInput::previousWordBoundary(const std::string& text, std::size_t index) const
{
	std::size_t position = std::min(index, text.size());
	if (wordSegmenter) {
		const std::size_t boundary = wordSegmenter(text, position, -1);
		return snapForward(std::min(boundary, text.size()));
	}
	if (position > 0) {
		const std::size_t previous = previousCodePoint(text, position);
		if (Lotte::Text::isIdeographic(codePointAt(text, previous))) {
			return previous;
		}
	}
	while (position > 0) {
		const std::size_t previous = previousCodePoint(text, position);
		if (isWordCodePoint(codePointAt(text, previous))) {
			break;
		}
		position = previous;
	}
	while (position > 0) {
		const std::size_t previous = previousCodePoint(text, position);
		if (!isWordCodePoint(codePointAt(text, previous))) {
			break;
		}
		position = previous;
	}
	return position;
}

void TextInput::wordRangeAt(std::size_t index, std::size_t& begin, std::size_t& end) const
{
	begin = 0;
	end = 0;
	if (buffer.empty()) {
		return;
	}
	std::size_t position = std::min(index, buffer.size());
	if (position >= buffer.size()) {
		position = previousCodePoint(buffer, buffer.size());
	}
	if (wordSegmenter) {
		const std::size_t start = snapForward(
			std::min(wordSegmenter(buffer, position, -1), buffer.size()));
		const std::size_t finish = snapForward(
			std::min(wordSegmenter(buffer, position, 1), buffer.size()));
		begin = std::min(start, position);
		end = std::max(finish, position);
		return;
	}
	if (Lotte::Text::isIdeographic(codePointAt(buffer, position))) {
		begin = position;
		end = nextCodePoint(buffer, position);
		return;
	}
	const bool word = isWordCodePoint(codePointAt(buffer, position));
	begin = position;
	while (begin > 0) {
		const std::size_t previous = previousCodePoint(buffer, begin);
		if (isWordCodePoint(codePointAt(buffer, previous)) != word) {
			break;
		}
		begin = previous;
	}
	end = nextCodePoint(buffer, position);
	while (end < buffer.size() && isWordCodePoint(codePointAt(buffer, end)) == word) {
		end = nextCodePoint(buffer, end);
	}
}

void TextInput::deleteWordBeforeCaret()
{
	if (readOnly) {
		return;
	}
	if (deleteSelection()) {
		return;
	}
	if (caretOffset == 0) {
		return;
	}
	const std::size_t begin = previousWordBoundary(buffer, caretOffset);
	if (begin >= caretOffset) {
		return;
	}
	pushHistory();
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

void TextInput::deleteWordAfterCaret()
{
	if (readOnly) {
		return;
	}
	if (deleteSelection()) {
		return;
	}
	if (caretOffset >= buffer.size()) {
		return;
	}
	const std::size_t end = nextWordBoundary(buffer, caretOffset);
	if (end <= caretOffset) {
		return;
	}
	pushHistory();
	const TextRange before = selection();
	std::string edited = buffer;
	edited.erase(caretOffset, end - caretOffset);
	selectionAnchor = caretOffset;
	assign(std::move(edited));
	caretShown = true;
	blinkPhase = 0.0f;
	notifySelection(before);
}

void TextInput::setClipboard(std::function<std::string()> read,
	std::function<void(std::string_view)> write)
{
	Clipboard service;
	if (read) {
		service.read = [read = std::move(read)] {
			DataObject object;
			object.setText(read());
			return object;
		};
	}
	if (write) {
		service.write = [write = std::move(write)](const DataObject& object) {
			std::string text;
			if (object.text(DataFormats::Text, &text)) {
				write(text);
			}
		};
	}
	clipboardService = std::move(service);
}

void TextInput::copySelection() const
{
	if (clipboardService.canWrite() && hasSelection()) {
		DataObject object;
		object.setText(selectedText());
		if (richTextMode) {
			Lotte::Text::RichTextDocument document;
			document.append(Lotte::Text::decodeUtf8(selectedText()), richTextAttributes);
			object.addText(DataFormats::Mml, document.toMml());
		}
		clipboardService.write(object);
	}
}

void TextInput::cutSelection()
{
	// A cut is a clipboard operation first: the bytes go to the host, and only an editable field
	// also removes them. A read-only field therefore degrades to Copy instead of refusing, and a
	// field with no writer refuses the whole gesture - deleting without keeping would be a
	// destructive Delete wearing a Copy's name.
	if (!clipboardService.canWrite() || !hasSelection()) {
		return;
	}
	DataObject object;
	object.setText(selectedText());
	if (richTextMode) {
		Lotte::Text::RichTextDocument document;
		document.append(Lotte::Text::decodeUtf8(selectedText()), richTextAttributes);
		object.addText(DataFormats::Mml, document.toMml());
	}
	clipboardService.write(object);
	if (!readOnly) {
		deleteSelection();
	}
}

void TextInput::pasteFromClipboard()
{
	if (readOnly || !clipboardService.canRead()) {
		return;
	}
	const DataObject object = clipboardService.read();
	if (richTextMode && object.hasFormat(DataFormats::Mml)) {
		std::string mml;
		if (object.text(DataFormats::Mml, &mml)) {
			Lotte::Text::RichTextDocument document;
			document.setMml(mml);
			const std::string text = document.plainText();
			if (!text.empty())
				replaceSelection(text);
			return;
		}
	}
	// Plain text is the one format this field can render: a clipboard that also offers MML or an
	// image still pastes its text.
	const std::optional<std::string> format = object.bestFormat({ DataFormats::Text });
	if (!format.has_value()) {
		return;
	}
	std::string text;
	if (object.text(*format, &text) && !text.empty()) {
		replaceSelection(text);
	}
}

void TextInput::setCompositionText(std::string_view preedit, int cursorBytes)
{
	if (preedit.empty()) {
		// An empty pre-edit is the end of a composition that was not committed.
		cancelComposition();
		return;
	}
	if (!composing) {
		composing = true;
		// The anchor is the range the composition sits over: a selection is replaced by the
		// eventual commit, otherwise the pre-edit is inserted at the caret. Both stay untouched
		// until that commit.
		compositionBase = hasSelection() ? selection().begin : caretOffset;
		compositionReplaceLength = hasSelection() ? selection().length() : 0;
	}
	compositionTextValue.assign(preedit);
	int clamped = cursorBytes;
	if (clamped >= 0) {
		const int size = int(compositionTextValue.size());
		clamped = std::min(clamped, size);
		// A cursor inside a UTF-8 sequence snaps back to the sequence's start.
		while (clamped > 0 && clamped < size
			   && isContinuation(static_cast<unsigned char>(compositionTextValue[std::size_t(clamped)]))) {
			--clamped;
		}
	}
	compositionCursorBytes = clamped;
	compositionChanged(this);
}

void TextInput::cancelComposition()
{
	if (!composing) {
		return;
	}
	composing = false;
	compositionTextValue.clear();
	compositionCursorBytes = -1;
	compositionBase = 0;
	compositionReplaceLength = 0;
	compositionChanged(this);
}

void TextInput::commitComposition(std::string_view committed)
{
	if (!composing) {
		if (!committed.empty()) {
			insertText(committed);
		}
		return;
	}
	const std::size_t base = compositionBase;
	const std::size_t length = compositionReplaceLength;
	// Clear the pre-edit before the edit so textChanged listeners see a field that is no longer
	// composing; the compositionChanged notification follows the edit.
	composing = false;
	compositionTextValue.clear();
	compositionCursorBytes = -1;
	compositionBase = 0;
	compositionReplaceLength = 0;
	if (!committed.empty()) {
		replaceRange(base, length, committed);
	}
	compositionChanged(this);
}

bool TextInput::replaceRange(std::size_t begin, std::size_t count, std::string_view text)
{
	if (readOnly) {
		return false;
	}
	std::string filtered;
	filtered.reserve(text.size());
	for (const char character : text) {
		if (acceptsCharacter(character, multiline)) {
			filtered.push_back(character);
		}
	}
	if (filtered.empty()) {
		return false;
	}
	const std::size_t clampedBegin = std::min(begin, buffer.size());
	const std::size_t clampedCount = std::min(count, buffer.size() - clampedBegin);
	std::string edited = buffer;
	edited.replace(clampedBegin, clampedCount, filtered);
	truncateToLimit(edited);
	if (inputFilter && !inputFilter(edited)) {
		return false;
	}
	const TextRange before = selection();
	pushHistory();
	const std::size_t caretTarget = std::min(clampedBegin + filtered.size(), edited.size());
	selectionAnchor = caretTarget;
	caretOffset = caretTarget;
	caretShown = true;
	blinkPhase = 0.0f;
	assign(std::move(edited));
	notifySelection(before);
	return true;
}

bool TextInput::keyPress(const KeyEvent& event)
{
	if (!event.pressed || !hasFocus() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	if (keyHook_ && keyHook_(event)) {
		// A completion controller takes the keys it owns before the field sees them, so an
		// Escape that cancels a suggestion does not also drop the focus.
		return true;
	}
	const bool shift = hasModifier(event.modifiers, KeyModifier::Shift);
	const bool control = hasModifier(event.modifiers, KeyModifier::Control);
	if (control && event.character != 0) {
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
		case U'z':
		case U'Z':
			// Control+Shift+Z is the second redo spelling every editor accepts.
			if (shift) {
				redo();
			} else {
				undo();
			}
			return true;
		case U'y':
		case U'Y':
			redo();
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
		} else if (control) {
			setCaretInternal(previousWordBoundary(buffer, caretOffset), shift);
		} else {
			stepCaret(-1, shift);
		}
		return true;
	case KeyCode::Right:
		if (!shift && hasSelection()) {
			setCaretInternal(selection().end, false);
		} else if (control) {
			setCaretInternal(nextWordBoundary(buffer, caretOffset), shift);
		} else {
			stepCaret(1, shift);
		}
		return true;
	case KeyCode::Home:
		if (control) {
			setCaretInternal(0, shift);
		} else {
			moveCaretToLineEdge(false, shift);
		}
		return true;
	case KeyCode::End:
		if (control) {
			setCaretInternal(buffer.size(), shift);
		} else {
			moveCaretToLineEdge(true, shift);
		}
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
		if (control) {
			deleteWordBeforeCaret();
		} else {
			deleteBeforeCaret();
		}
		return true;
	case KeyCode::Delete:
		if (control) {
			deleteWordAfterCaret();
		} else {
			deleteAfterCaret();
		}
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
	// `offset` is widget-local, while `painted` and `topLeft()` are screen pixels. Convert once;
	// mixing the two spaces made a click at the right edge measure as a negative x and put the
	// caret at the start, so typing only ever prepended.
	const glm::fvec2 position = topLeft() + offset;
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
	int line = int(std::floor((position.y - textTop) / lineHeight));
	line = std::max(0, std::min(line, int(lineCount) - 1));
	std::size_t begin = 0;
	for (int index = 0; index < line; ++index) {
		begin = lineEnd(buffer, begin) + 1;
	}
	const std::size_t end = std::min(lineEnd(buffer, begin), buffer.size());
	const float x = position.x - boxMin.x + scrollOffset;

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
	(void)clicks;
	if (state == 0) {
		// The release belongs to the press that set the bit, even when it happened elsewhere.
		setFlag<WidgetStateFlag::Clicked>(false);
		return true;
	}
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	if (button == 1) {
		// Secondary press: focus without moving the caret and offer the clipboard menu.
		setFocus(true);
		showContextMenu(offset);
		return true;
	}
	// The press bit keeps the scene delivering motion while the button is held, which is what
	// turns a press and a drag into one range instead of two commands.
	setFlag<WidgetStateFlag::Clicked>(true);
	setFocus(true);
	if (clicks >= 2 && measurer) {
		// A double click marks the run under the pointer: a word, or the whitespace between two.
		std::size_t begin = 0;
		std::size_t end = 0;
		wordRangeAt(indexAtPoint(offset), begin, end);
		if (begin < end) {
			setSelection(begin, end - begin);
			return true;
		}
	}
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

	const float leftInset = std::min(bands.x + inset.x, std::max((extent.x - 1.0f) * 0.5f, 0.0f));
	const float rightInset = std::min(bands.z + inset.x, std::max((extent.x - 1.0f) * 0.5f, 0.0f));
	const float innerHeight = std::max(extent.y - bands.y - bands.w, 0.0f);
	const float innerPadY = std::min(inset.y, std::max((innerHeight - line) * 0.5f, 0.0f));
	painted.topLeft = glm::fvec2(minimum.x + leftInset, minimum.y + bands.y + innerPadY);
	painted.bottomRight = glm::max(
		glm::fvec2(maximum.x - rightInset, maximum.y - bands.w - innerPadY),
		painted.topLeft);
	painted.align = LabelAlign::Left;
	painted.caret = buffer.empty() ? TextBlock::NoCaret : caretOffset;
	// While composing, the pre-edit cursor is the visible caret and the pre-edit replaces the
	// selection plate; the logical caret and selection stay untouched underneath.
	painted.caretVisible = !composing && caretVisible();
	// The plate is only a report: the painter knows where the bytes land, so it draws the range and
	// the field only says which bytes and what colour. An empty range is the caret case.
	painted.selection = (!composing && hasSelection()) ? selection() : TextRange {};
	painted.selectionColour = hasFocus() ? style.selection : style.selectionInactive;
	if (composing) {
		painted.composition = compositionTextValue;
		painted.compositionOffset = compositionBase;
		painted.compositionCursor =
			compositionCursorBytes >= 0 ? std::size_t(compositionCursorBytes) : TextBlock::NoCaret;
	} else {
		painted.composition.clear();
		painted.compositionOffset = TextBlock::NoCaret;
		painted.compositionCursor = TextBlock::NoCaret;
	}
	ensureCaretVisible(painted.bottomRight.x - painted.topLeft.x);
	if (painter) {
		// The painted block keeps the logical (unscrolled) box so hit-testing can add the same
		// offset; the copy handed to the painter is shifted, and the content rectangle clips both
		// the glyphs and the selection plate at the frame's edge.
		TextBlock view = painted;
		view.topLeft.x -= scrollOffset;
		view.bottomRight.x -= scrollOffset;
		const Gfx::PixelRect clip { painted.topLeft.x, minimum.y + bands.y,
			std::max(painted.bottomRight.x - painted.topLeft.x, 0.0f),
			std::max(extent.y - bands.y - bands.w, 0.0f) };
		renderer.pushClip(clip);
		painter(view, renderer);
		renderer.popClip();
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

AccessibleRole TextInput::accessibleRole() const noexcept
{
	return AccessibleRole::TextInput;
}

AccessibleInfo TextInput::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	info.value = buffer;
	info.states |= readOnly ? AccessibleStateFlag::ReadOnly : AccessibleStateFlag::Editable;
	return info;
}

DropEffects TextInput::dragEnter(const DataObject& data, const glm::fvec2& point)
{
	(void)point;
	// A read-only or disabled field refuses the drag; a plain-text payload is accepted as Copy or
	// Move (the manager intersects this with what the source allows).
	if (readOnly || !getFlag(WidgetStateFlag::Enabled) || !data.hasFormat(DataFormats::Text)) {
		return 0;
	}
	return static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move);
}

DropEffects TextInput::dragOver(const DataObject& data, const glm::fvec2& point)
{
	return dragEnter(data, point);
}

DropEffects TextInput::drop(const DataObject& data, const glm::fvec2& point)
{
	(void)point;
	if (readOnly || !getFlag(WidgetStateFlag::Enabled)) {
		return 0;
	}
	std::string dropped;
	if (!data.text(DataFormats::Text, &dropped) || dropped.empty()) {
		return 0;
	}
	// Dropped text is an ordinary edit: it replaces the selection, is one undo step and clears a
	// pre-edit if one was showing.
	insertText(dropped);
	// Both accepted effects end up doing the same insertion; the manager's intersection with the
	// hover effect decides which one is reported as performed.
	return static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move);
}

} // namespace Gui
} // namespace Lotte
