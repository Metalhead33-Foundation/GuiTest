#include <Lotte/Gui/Controls/LteTextArea.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <Lotte/Text/LteWordBreak.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

std::size_t nextUtf8(std::string_view text, std::size_t index) noexcept
{
	if (index >= text.size()) {
		return text.size();
	}
	std::size_t next = index + 1;
	while (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xC0u) == 0x80u) {
		++next;
	}
	return next;
}

std::size_t countCodePoints(std::string_view slice) noexcept
{
	std::size_t count = 0;
	for (unsigned char ch : slice) {
		if ((ch & 0xC0u) != 0x80u) {
			++count;
		}
	}
	return count;
}

} // namespace

TextArea::TextArea()
	: editor_(true)
	, verticalBar_(SliderOrientation::Vertical)
	, horizontalBar_(SliderOrientation::Horizontal)
{
	setFlag(true, WidgetStateFlag::Enabled);
	verticalBar_.setHidden(true);
	horizontalBar_.setHidden(true);
	editor_.textChanged.connect([this](TextInput*, const std::string& value) {
		visualLinesDirty_ = true;
		textChanged.emit(this, value);
	});
	verticalBar_.valueChanged.connect([this](float value) {
		if (updatingBars_) {
			return;
		}
		setScrollClamped(glm::fvec2(scrollOffset_.x, value));
	});
	horizontalBar_.valueChanged.connect([this](float value) {
		if (updatingBars_) {
			return;
		}
		setScrollClamped(glm::fvec2(value, scrollOffset_.y));
	});
}

void TextArea::setText(std::string value)
{
	editor_.setText(std::move(value));
	visualLinesDirty_ = true;
	ensureVisualLines();
	updateLayout();
}

void TextArea::clear()
{
	editor_.clear();
	visualLinesDirty_ = true;
	setScrollClamped(glm::fvec2(0.0f));
}

void TextArea::setMaxLength(std::size_t value)
{
	editor_.setMaxLength(value);
	visualLinesDirty_ = true;
}

void TextArea::setCaret(std::size_t offset)
{
	editor_.setCaret(offset);
	ensureCaretVisible();
}

void TextArea::setSelection(std::size_t start, std::size_t length)
{
	editor_.setSelection(start, length);
	ensureCaretVisible();
}

void TextArea::selectAll()
{
	editor_.selectAll();
}

void TextArea::clearSelection()
{
	editor_.clearSelection();
}

bool TextArea::undo()
{
	const bool ok = editor_.undo();
	if (ok) {
		visualLinesDirty_ = true;
		ensureCaretVisible();
	}
	return ok;
}

bool TextArea::redo()
{
	const bool ok = editor_.redo();
	if (ok) {
		visualLinesDirty_ = true;
		ensureCaretVisible();
	}
	return ok;
}

void TextArea::cutSelection()
{
	editor_.cutSelection();
	visualLinesDirty_ = true;
	ensureCaretVisible();
}

void TextArea::pasteFromClipboard()
{
	editor_.pasteFromClipboard();
	visualLinesDirty_ = true;
	ensureCaretVisible();
}

void TextArea::setClipboard(std::function<std::string()> read,
							std::function<void(std::string_view)> write)
{
	editor_.setClipboard(std::move(read), std::move(write));
}

void TextArea::setTextMeasurer(TextMeasurer value) noexcept
{
	editor_.setTextMeasurer(std::move(value));
	visualLinesDirty_ = true;
}

void TextArea::setAttributes(const Text::TextAttributes& value) noexcept
{
	editor_.setAttributes(value);
	visualLinesDirty_ = true;
}

void TextArea::setTheme(const Theme* theme) noexcept
{
	themedTheme_ = theme;
	editor_.setTheme(theme);
	verticalBar_.setTheme(theme);
	horizontalBar_.setTheme(theme);
}

void TextArea::commitComposition(std::string_view committed)
{
	editor_.commitComposition(committed);
	visualLinesDirty_ = true;
	ensureCaretVisible();
}

void TextArea::setWordWrap(bool enabled)
{
	if (wordWrap_ == enabled) {
		return;
	}
	wordWrap_ = enabled;
	visualLinesDirty_ = true;
	if (wordWrap_) {
		scrollOffset_.x = 0.0f;
	}
	updateLayout();
}

void TextArea::setTextAreaStyle(const TextAreaStyle& value)
{
	style_ = value;
	style_.barThickness = std::max(4.0f, style_.barThickness);
	style_.lineHeight = std::max(6.0f, style_.lineHeight);
	style_.fallbackCharWidth = std::max(1.0f, style_.fallbackCharWidth);
	visualLinesDirty_ = true;
	updateLayout();
}

float TextArea::effectiveLineHeight() const noexcept
{
	const float fromAttr = editor_.attributes().size > 0.0f
		? editor_.attributes().size * 1.2f
		: 0.0f;
	return std::max(style_.lineHeight, fromAttr);
}

float TextArea::measureSlice(std::string_view slice) const
{
	if (slice.empty()) {
		return 0.0f;
	}
	if (const TextMeasurer& measurer = editor_.textMeasurer()) {
		return std::max(0.0f, measurer(std::string(slice), editor_.attributes()).x);
	}
	return static_cast<float>(countCodePoints(slice)) * style_.fallbackCharWidth;
}

Gfx::PixelRect TextArea::viewportRect() const noexcept
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float rightReserve = showVertical_ ? style_.barThickness : 0.0f;
	const float bottomReserve = showHorizontal_ ? style_.barThickness : 0.0f;
	const float left = tl.x + style_.padding.x;
	const float top = tl.y + style_.padding.y;
	const float right = br.x - rightReserve - style_.padding.x;
	const float bottom = br.y - bottomReserve - style_.padding.y;
	return Gfx::PixelRect { left, top, std::max(0.0f, right - left),
							std::max(0.0f, bottom - top) };
}

void TextArea::ensureVisualLines() const
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float approxWidth = std::max(0.0f, (br.x - tl.x) - style_.padding.x * 2.0f
		- (showVertical_ ? style_.barThickness : 0.0f));
	const std::string& buffer = editor_.text();
	if (!visualLinesDirty_ && buffer == lastWrappedText_
		&& std::abs(approxWidth - lastWrapWidth_) <= 0.5f) {
		return;
	}
	visualLinesDirty_ = false;
	lastWrapWidth_ = approxWidth;
	lastWrappedText_ = buffer;
	visualLines_.clear();
	maxLineWidth_ = 0.0f;

	std::size_t pos = 0;
	std::size_t logicalLine = 0;
	const bool wrap = wordWrap_ && approxWidth > 1.0f;
	while (true) {
		const std::size_t nl = buffer.find('\n', pos);
		const std::size_t lineEnd = nl == std::string::npos ? buffer.size() : nl;
		const std::string_view logical(buffer.data() + pos, lineEnd - pos);

		if (logical.empty()) {
			visualLines_.push_back(VisualLine { pos, pos, logicalLine, 0.0f });
		} else if (!wrap) {
			const float width = measureSlice(logical);
			visualLines_.push_back(VisualLine { pos, lineEnd, logicalLine, width });
			maxLineWidth_ = std::max(maxLineWidth_, width);
		} else {
			std::size_t start = 0;
			while (start < logical.size()) {
				std::size_t cursor = start;
				std::size_t lastFit = start;
				std::size_t lastBreak = start;
				bool foundBreak = false;
				char32_t prevCp = 0;
				while (cursor < logical.size()) {
					const std::size_t next = nextUtf8(logical, cursor);
					const std::string_view candidate = logical.substr(start, next - start);
					const float width = measureSlice(candidate);
					if (cursor > start && width > approxWidth + 1e-4f) {
						break;
					}
					const std::u32string cpVec = Text::decodeUtf8(logical.substr(cursor, next - cursor));
					const char32_t cp = cpVec.empty() ? char32_t(0) : cpVec[0];
					if (cursor > start && (Text::isLineBreakAllowed(prevCp, cp)
						|| prevCp == U' ' || prevCp == U'\t' || prevCp == U'-')) {
						lastBreak = cursor;
						foundBreak = true;
					}
					prevCp = cp;
					cursor = next;
					lastFit = cursor;
				}
				std::size_t end = cursor;
				if (cursor < logical.size()) {
					if (foundBreak && lastBreak > start) {
						end = lastBreak;
					} else if (lastFit > start) {
						end = lastFit;
					} else {
						end = nextUtf8(logical, start);
					}
				}
				const float width = measureSlice(logical.substr(start, end - start));
				visualLines_.push_back(VisualLine { pos + start, pos + end, logicalLine, width });
				maxLineWidth_ = std::max(maxLineWidth_, width);
				start = end;
			}
		}

		if (nl == std::string::npos) {
			break;
		}
		pos = nl + 1;
		++logicalLine;
	}
	if (visualLines_.empty()) {
		visualLines_.push_back(VisualLine { 0, 0, 0, 0.0f });
	}
}

void TextArea::updateLayout() const
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float totalW = std::max(0.0f, br.x - tl.x);
	const float totalH = std::max(0.0f, br.y - tl.y);
	const float bar = std::max(4.0f, style_.barThickness);
	const float lineH = effectiveLineHeight();

	ensureVisualLines();
	float contentH = static_cast<float>(visualLines_.size()) * lineH;
	bool needV = contentH > std::max(0.0f, totalH - style_.padding.y * 2.0f) + 0.5f;
	bool needH = !wordWrap_
		&& maxLineWidth_ > std::max(0.0f, totalW - style_.padding.x * 2.0f - (needV ? bar : 0.0f)) + 0.5f;
	if (needH && !needV) {
		needV = contentH > std::max(0.0f, totalH - style_.padding.y * 2.0f - bar) + 0.5f;
	}
	const bool changedBar = (needV != showVertical_);
	showVertical_ = needV;
	showHorizontal_ = needH;
	if (changedBar && wordWrap_) {
		visualLinesDirty_ = true;
		ensureVisualLines();
		contentH = static_cast<float>(visualLines_.size()) * lineH;
	}

	const Gfx::PixelRect vp = viewportRect();
	maxScroll_.y = std::max(0.0f, contentH - vp.height);
	maxScroll_.x = wordWrap_ ? 0.0f : std::max(0.0f, maxLineWidth_ - vp.width);
	scrollOffset_ = glm::clamp(scrollOffset_, glm::fvec2(0.0f), maxScroll_);

	updatingBars_ = true;
	verticalBar_.setHidden(!showVertical_);
	horizontalBar_.setHidden(!showHorizontal_);
	if (showVertical_) {
		verticalBar_.setPosition(
			glm::fvec2(br.x - bar, tl.y),
			glm::fvec2(br.x, br.y - (showHorizontal_ ? bar : 0.0f)));
		verticalBar_.setRange(0.0f, std::max(maxScroll_.y, 1.0f));
		verticalBar_.setPageFraction(vp.height / std::max(contentH, 1.0f));
		verticalBar_.setValue(scrollOffset_.y);
	}
	if (showHorizontal_) {
		horizontalBar_.setPosition(
			glm::fvec2(tl.x, br.y - bar),
			glm::fvec2(br.x - (showVertical_ ? bar : 0.0f), br.y));
		horizontalBar_.setRange(0.0f, std::max(maxScroll_.x, 1.0f));
		horizontalBar_.setPageFraction(vp.width / std::max(maxLineWidth_, 1.0f));
		horizontalBar_.setValue(scrollOffset_.x);
	}
	updatingBars_ = false;
}

const std::vector<VisualLine>& TextArea::visualLines() const
{
	ensureVisualLines();
	return visualLines_;
}

std::pair<std::size_t, std::size_t> TextArea::visualLineColumnOf(std::size_t byteOffset) const
{
	const std::vector<VisualLine>& lines = visualLines();
	for (std::size_t i = 0; i < lines.size(); ++i) {
		const VisualLine& line = lines[i];
		const bool isLast = (i + 1 == lines.size());
		if (byteOffset < line.byteEnd || (byteOffset == line.byteEnd && (isLast || lines[i + 1].logicalLine != line.logicalLine))) {
			return { i, byteOffset >= line.byteBegin ? byteOffset - line.byteBegin : 0u };
		}
	}
	const VisualLine& last = lines.back();
	return { lines.size() - 1, last.byteEnd - last.byteBegin };
}

std::size_t TextArea::byteOffsetAtVisual(std::size_t lineIndex, std::size_t byteColumn) const
{
	const std::vector<VisualLine>& lines = visualLines();
	const std::size_t clampedLine = std::min(lineIndex, lines.size() - 1);
	const VisualLine& line = lines[clampedLine];
	const std::size_t length = line.byteEnd - line.byteBegin;
	return line.byteBegin + std::min(byteColumn, length);
}

void TextArea::setScrollClamped(glm::fvec2 next)
{
	updateLayout();
	const glm::fvec2 clamped = glm::clamp(next, glm::fvec2(0.0f), maxScroll_);
	if (clamped.x != scrollOffset_.x || clamped.y != scrollOffset_.y) {
		scrollOffset_ = clamped;
		updatingBars_ = true;
		verticalBar_.setValue(scrollOffset_.y);
		horizontalBar_.setValue(scrollOffset_.x);
		updatingBars_ = false;
		scrollChanged.emit(this, scrollOffset_);
	}
}

void TextArea::setVerticalScroll(float pixels)
{
	setScrollClamped(glm::fvec2(scrollOffset_.x, pixels));
}

void TextArea::setHorizontalScroll(float pixels)
{
	setScrollClamped(glm::fvec2(pixels, scrollOffset_.y));
}

glm::fvec2 TextArea::maximumScrollOffset() const noexcept
{
	updateLayout();
	return maxScroll_;
}

void TextArea::scrollBy(glm::fvec2 delta)
{
	setScrollClamped(scrollOffset_ + delta);
}

bool TextArea::handleWheel(float deltaLines)
{
	if (std::abs(deltaLines) <= 1e-5f) {
		return false;
	}
	updateLayout();
	if (maxScroll_.y <= 0.0f) {
		return false;
	}
	const float before = scrollOffset_.y;
	scrollBy(glm::fvec2(0.0f, -deltaLines * style_.wheelScrollLines * effectiveLineHeight()));
	return std::abs(scrollOffset_.y - before) > 1e-4f;
}

void TextArea::ensureCaretVisible()
{
	updateLayout();
	const Gfx::PixelRect vp = viewportRect();
	const float lineH = effectiveLineHeight();
	const auto [lineIdx, byteCol] = visualLineColumnOf(editor_.caret());
	const VisualLine& line = visualLines_[lineIdx];
	glm::fvec2 next = scrollOffset_;

	const float lineTop = static_cast<float>(lineIdx) * lineH;
	const float lineBottom = lineTop + lineH;
	if (lineTop < next.y) {
		next.y = lineTop;
	} else if (lineBottom > next.y + vp.height) {
		next.y = std::max(0.0f, lineBottom - vp.height);
	}
	if (!wordWrap_) {
		const std::string& buffer = editor_.text();
		const float caretX = measureSlice(std::string_view(buffer.data() + line.byteBegin, byteCol));
		if (caretX < next.x) {
			next.x = caretX;
		} else if (caretX > next.x + vp.width) {
			next.x = std::max(0.0f, caretX - vp.width);
		}
	}
	setScrollClamped(next);
}

void TextArea::insertText(std::string_view text)
{
	editor_.insertText(text);
	visualLinesDirty_ = true;
	ensureCaretVisible();
}

void TextArea::moveCaretVisualLines(int lineDelta, bool extend)
{
	const std::vector<VisualLine>& lines = visualLines();
	const auto [currentLine, currentCol] = visualLineColumnOf(editor_.caret());
	const std::ptrdiff_t maxIdx = static_cast<std::ptrdiff_t>(lines.size() - 1);
	const std::ptrdiff_t target = std::clamp(
		static_cast<std::ptrdiff_t>(currentLine) + static_cast<std::ptrdiff_t>(lineDelta),
		std::ptrdiff_t(0), maxIdx);
	const std::size_t nextOffset = byteOffsetAtVisual(static_cast<std::size_t>(target), currentCol);
	if (extend) {
		const TextRange prev = editor_.selection();
		const std::size_t anchor = editor_.caret() == prev.begin ? prev.end : prev.begin;
		const std::size_t start = std::min(anchor, nextOffset);
		const std::size_t length = std::max(anchor, nextOffset) - start;
		editor_.setSelection(start, length);
		if (nextOffset == start) {
			// Ensure caret sits at the moved end when extending backward.
			editor_.setSelection(nextOffset, 0);
			// Restore range via editor's Shift+arrow contract isn't needed for single direction; keep explicit anchor.
			editor_.setSelection(start, length);
		}
	} else {
		editor_.setCaret(nextOffset);
	}
	ensureCaretVisible();
}

std::size_t TextArea::byteOffsetAtPoint(const glm::fvec2& point) const
{
	updateLayout();
	const Gfx::PixelRect vp = viewportRect();
	const float lineH = effectiveLineHeight();
	const float localY = (point.y - vp.y) + scrollOffset_.y;
	const float localX = (point.x - vp.x) + scrollOffset_.x;
	const std::size_t lineIdx = localY <= 0.0f
		? 0u
		: std::min(visualLines_.size() - 1, static_cast<std::size_t>(localY / lineH));
	const VisualLine& line = visualLines_[lineIdx];
	const std::string& buffer = editor_.text();
	const std::string_view slice(buffer.data() + line.byteBegin, line.byteEnd - line.byteBegin);
	if (localX <= 0.0f || slice.empty()) {
		return line.byteBegin;
	}
	std::size_t best = 0;
	float prevWidth = 0.0f;
	for (std::size_t cursor = 0; cursor < slice.size();) {
		const std::size_t next = nextUtf8(slice, cursor);
		const float width = measureSlice(slice.substr(0, next));
		if (localX < (prevWidth + width) * 0.5f) {
			best = cursor;
			return line.byteBegin + best;
		}
		prevWidth = width;
		best = next;
		cursor = next;
	}
	return line.byteBegin + best;
}

AccessibleInfo TextArea::accessibleInfo() const
{
	AccessibleInfo info = editor_.accessibleInfo();
	info.role = AccessibleRole::TextInput;
	return info;
}

void TextArea::onFocusChanged(bool value)
{
	Widget::onFocusChanged(value);
	editor_.setFocus(value);
}

bool TextArea::keyPress(const KeyEvent& event)
{
	if (!event.pressed) {
		return false;
	}
	if (event.code == KeyCode::PageUp || event.code == KeyCode::PageDown) {
		updateLayout();
		const int visible = std::max(1, static_cast<int>(viewportRect().height / effectiveLineHeight()));
		const int delta = event.code == KeyCode::PageUp ? -visible : visible;
		moveCaretVisualLines(delta, hasModifier(event.modifiers, KeyModifier::Shift));
		return true;
	}
	const bool handled = editor_.keyPress(event);
	if (handled) {
		visualLinesDirty_ = true;
		ensureCaretVisible();
	}
	return handled;
}

bool TextArea::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	updateLayout();
	if (showVertical_ && verticalBar_.contains(offset)) {
		return verticalBar_.onClick(offset, button, state, clicks);
	}
	if (showHorizontal_ && horizontalBar_.contains(offset)) {
		return horizontalBar_.onClick(offset, button, state, clicks);
	}
	if (button == 1 && state == 1) {
		if (!contains(offset)) {
			return false;
		}
		draggingText_ = true;
		setFlag(true, WidgetStateFlag::Clicked);
		editor_.setCaret(byteOffsetAtPoint(offset));
		ensureCaretVisible();
		return true;
	}
	if (button == 1 && state == 0) {
		const bool wasDragging = draggingText_;
		draggingText_ = false;
		setFlag(false, WidgetStateFlag::Clicked);
		return wasDragging;
	}
	return false;
}

void TextArea::onPointerMove(const glm::fvec2& offset)
{
	if (showVertical_ && verticalBar_.getFlag(WidgetStateFlag::Clicked)) {
		verticalBar_.onPointerMove(offset);
		return;
	}
	if (showHorizontal_ && horizontalBar_.getFlag(WidgetStateFlag::Clicked)) {
		horizontalBar_.onPointerMove(offset);
		return;
	}
	if (draggingText_) {
		const std::size_t target = byteOffsetAtPoint(offset);
		const std::size_t anchor = editor_.selectionStart() == editor_.caret()
			? editor_.selection().end
			: editor_.selectionStart();
		const std::size_t start = std::min(anchor, target);
		const std::size_t length = std::max(anchor, target) - start;
		editor_.setSelection(start, length);
		ensureCaretVisible();
	}
}

void TextArea::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	updateLayout();
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());

	if (themedTheme_ != nullptr) {
		if (const std::optional<ThemeSkin> skin = themedTheme_->skin(ThemeElement::TextBox, state())) {
			drawSkin(renderer, *skin, tl, br);
		} else {
			ColouredQuad bg;
			bg.topLeft = tl;
			bg.bottomRight = br;
			bg.colour = hasFocus() ? style_.backgroundFocused : style_.background;
			renderer.render(bg);
		}
	} else {
		ColouredQuad bg;
		bg.topLeft = tl;
		bg.bottomRight = br;
		bg.colour = hasFocus() ? style_.backgroundFocused : style_.background;
		renderer.render(bg);
	}

	const Gfx::PixelRect vp = viewportRect();
	if (vp.width > 0.0f && vp.height > 0.0f && editor_.textPainter()) {
		const bool clipped = renderer.supportsClipping();
		if (clipped) {
			renderer.pushClip(vp);
		}
		const std::string& buffer = editor_.text();
		const float lineH = effectiveLineHeight();
		if (buffer.empty() && !editor_.placeholder().empty() && !hasFocus()) {
			TextBlock block;
			block.text = editor_.placeholder();
			block.attributes = editor_.attributes();
			block.attributes.colour = style_.placeholder;
			block.topLeft = glm::fvec2(vp.x, vp.y);
			block.bottomRight = glm::fvec2(vp.right(), vp.y + lineH);
			block.align = LabelAlign::Left;
			editor_.textPainter()(block, renderer);
		} else {
			const TextRange sel = editor_.selection();
			const std::size_t firstVis = scrollOffset_.y <= 0.0f
				? 0u
				: static_cast<std::size_t>(scrollOffset_.y / lineH);
			const std::size_t maxVis = firstVis + static_cast<std::size_t>(std::ceil(vp.height / lineH)) + 2u;
			const std::size_t endVis = std::min(visualLines_.size(), maxVis);
			for (std::size_t i = firstVis; i < endVis; ++i) {
				const VisualLine& line = visualLines_[i];
				const float y = vp.y + static_cast<float>(i) * lineH - scrollOffset_.y;
				TextBlock block;
				block.text = buffer.substr(line.byteBegin, line.byteEnd - line.byteBegin);
				block.attributes = editor_.attributes();
				block.topLeft = glm::fvec2(vp.x - scrollOffset_.x, y);
				block.bottomRight = glm::fvec2(vp.right(), y + lineH);
				block.align = LabelAlign::Left;
				if (editor_.caret() >= line.byteBegin && editor_.caret() <= line.byteEnd && editor_.caretVisible()) {
					block.caret = editor_.caret() - line.byteBegin;
				}
				if (sel.length() > 0 && sel.end > line.byteBegin && sel.begin < line.byteEnd) {
					const std::size_t s0 = std::max(sel.begin, line.byteBegin) - line.byteBegin;
					const std::size_t s1 = std::min(sel.end, line.byteEnd) - line.byteBegin;
					block.selection = TextRange { s0, s1 };
					block.selectionColour = hasFocus() ? style_.selection : style_.selectionInactive;
				}
				editor_.textPainter()(block, renderer);
			}
		}
		if (clipped) {
			renderer.popClip();
		}
	}

	if (showVertical_) {
		verticalBar_.render(renderer);
	}
	if (showHorizontal_) {
		horizontalBar_.render(renderer);
	}
}

void TextArea::iterateOverChildren(const ChildIterator& iterator)
{
	if (showVertical_) {
		iterator(verticalBar_);
	}
	if (showHorizontal_) {
		iterator(horizontalBar_);
	}
}

void TextArea::iterateOverChildren(const ConstChildIterator& iterator) const
{
	if (showVertical_) {
		iterator(verticalBar_);
	}
	if (showHorizontal_) {
		iterator(horizontalBar_);
	}
}

void TextArea::timedUpdate(float deltaSeconds)
{
	editor_.tick(deltaSeconds);
}

} // namespace Gui
} // namespace Lotte
