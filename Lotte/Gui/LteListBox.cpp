#include "LteListBox.hpp"
#include "LteSkinDraw.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace Lotte {
namespace Gui {

namespace {

/** @brief Rows the wheel moves per notch, the number every desktop list uses. */
constexpr int WheelRows = 3;

} // namespace

ListBox::ListBox()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

void ListBox::setItems(std::vector<std::string> items)
{
	rowTexts = std::move(items);
	clampView();
}

const std::string& ListBox::itemText(int index) const noexcept
{
	static const std::string empty;
	return index >= 0 && index < static_cast<int>(rowTexts.size())
		? rowTexts[static_cast<std::size_t>(index)]
		: empty;
}

int ListBox::visibleCount() const noexcept
{
	const glm::fvec4 border = frameBorders();
	const float padding = std::max(style.contentPadding.y, 0.0f) * 2.0f;
	const float height = std::max(size().y - border.y - border.w - padding, 0.0f);
	const float pitch = std::max(style.itemHeight, 1.0f);
	return int(std::floor(height / pitch));
}

float ListBox::contentHeight() const noexcept
{
	return float(rowTexts.size()) * std::max(style.itemHeight, 1.0f);
}

int ListBox::maximumTopIndex() const noexcept
{
	const int rows = int(rowTexts.size());
	const int visible = std::max(visibleCount(), 1);
	return std::max(0, rows - visible);
}

void ListBox::clampView()
{
	const int rows = int(rowTexts.size());
	current = rows == 0 ? -1 : std::clamp(current, -1, rows - 1);
	top = std::clamp(top, 0, maximumTopIndex());
	hover = rows == 0 ? -1 : std::clamp(hover, -1, rows - 1);
}

glm::fvec4 ListBox::frameBorders() const noexcept
{
	return frameBordersAt(glm::max(size(), glm::fvec2(0.0f)));
}

glm::fvec4 ListBox::frameBordersAt(const glm::fvec2& destination) const noexcept
{
	if (themedTheme != nullptr) {
		const std::optional<ThemeSkin> body = themedTheme->skin(ThemeElement::TableView, state());
		if (body.has_value() && body->binding.texture != 0u) {
			// The same clamped bands `drawSkin` uses, so the rows start where the frame's inner edge
			// is - not where a proportional guess says it should be.
			return clampedBorders(*body, destination);
		}
	}
	return glm::fvec4(std::max(style.frameWidth, 0.0f));
}

void ListBox::setCurrentIndex(int index, bool scrollIntoView)
{
	const int clamped = index >= 0 && index < int(rowTexts.size()) ? index : -1;
	if (scrollIntoView && clamped >= 0) {
		ensureVisible(clamped);
	}
	if (clamped == current) {
		return;
	}
	current = clamped;
	currentChanged(current);
}

void ListBox::setTopIndex(int index)
{
	top = std::clamp(index, 0, maximumTopIndex());
}

void ListBox::ensureVisible(int index)
{
	const int visible = std::max(visibleCount(), 1);
	if (index < top) {
		setTopIndex(index);
	} else if (index >= top + visible) {
		setTopIndex(index - visible + 1);
	}
}

void ListBox::setListBoxStyle(const ListBoxStyle& value)
{
	style = value;
	clampView();
}

void ListBox::rowRect(int index, glm::fvec2& topLeft, glm::fvec2& bottomRight) const
{
	const glm::fvec2 minimum = glm::min(this->topLeft(), this->bottomRight());
	const glm::fvec2 maximum = glm::max(this->topLeft(), this->bottomRight());
	const glm::fvec4 border = frameBorders();
	const glm::fvec2 padding = glm::max(style.contentPadding, glm::fvec2(0.0f));
	const float pitch = std::max(style.itemHeight, 1.0f);
	const float y = minimum.y + border.y + padding.y + float(index - top) * pitch;
	topLeft = glm::fvec2(minimum.x + border.x + padding.x, y);
	bottomRight = glm::fvec2(maximum.x - border.z - padding.x, y + pitch);
}

bool ListBox::rowVisible(int index) const noexcept
{
	return index >= top && index < top + visibleCount();
}

int ListBox::indexAt(const glm::fvec2& offset) const noexcept
{
	if (!contains(topLeft() + offset) || rowTexts.empty()) {
		return -1;
	}
	const glm::fvec4 border = frameBorders();
	const float padding = std::max(style.contentPadding.y, 0.0f);
	const float pitch = std::max(style.itemHeight, 1.0f);
	// A point on the padding is no row: the gap exists so the first row does not start on the rim.
	const float local = offset.y - border.y - padding;
	if (local < 0.0f) {
		return -1;
	}
	const int row = top + int(std::floor(local / pitch));
	return row >= 0 && row < int(rowTexts.size()) ? row : -1;
}

bool ListBox::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					  std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	const int row = indexAt(offset);
	if (state != 0) {
		// Press selects and starts the drag; the row under the pointer stays the target even if the
		// pointer leaves the rectangle, which is what a drag-select does.
		setFlag<WidgetStateFlag::Clicked>(true);
		if (row >= 0) {
			setCurrentIndex(row);
		}
		return true;
	}
	setFlag<WidgetStateFlag::Clicked>(false);
	// Releasing on the row that is already selected commits it, so a single click is a choice. A
	// drag that ended on a different row only moved the selection; that is a scrub, not a pick.
	if (row >= 0 && row == current) {
		activated(current);
	}
	return true;
}

void ListBox::onPointerMove(const glm::fvec2& offset)
{
	const int row = indexAt(offset);
	hover = row;
	if (!getFlag(WidgetStateFlag::Clicked) || row < 0) {
		return;
	}
	setCurrentIndex(row);
}

bool ListBox::onWheel(float notches, const glm::fvec2& offset)
{
	if (hidden() || notches == 0.0f || !contains(topLeft() + offset)) {
		return false;
	}
	setTopIndex(top + int(std::lround(notches * float(WheelRows))));
	return true;
}

bool ListBox::keyPress(const KeyEvent& event)
{
	if (!event.pressed || !getFlag(WidgetStateFlag::Enabled) || rowTexts.empty()) {
		return false;
	}
	const int rows = int(rowTexts.size());
	const int page = std::max(visibleCount() - 1, 1);
	if (current < 0) {
		// With nothing selected the first key has to *select*, not step from an implicit zero: Down
		// takes the first row and Up the last, which is the convention a keyboard user has.
		const bool fromTheEnd = event.code == KeyCode::Up || event.code == KeyCode::End ||
								event.code == KeyCode::PageUp;
		setCurrentIndex(fromTheEnd ? rows - 1 : 0);
		return event.code != KeyCode::Enter;
	}
	int candidate = current;
	switch (event.code) {
		case KeyCode::Up:
			candidate = std::max(0, candidate - 1);
			break;
		case KeyCode::Down:
			candidate = std::min(rows - 1, candidate + 1);
			break;
		case KeyCode::Home:
			candidate = 0;
			break;
		case KeyCode::End:
			candidate = rows - 1;
			break;
		case KeyCode::PageUp:
			candidate = std::max(0, candidate - page);
			break;
		case KeyCode::PageDown:
			candidate = std::min(rows - 1, candidate + page);
			break;
		case KeyCode::Enter:
			if (current >= 0) {
				activated(current);
			}
			return current >= 0;
		default:
			// Escape and Tab belong to whoever opened the list: a combo box closes on the first and
			// lets the form move focus on the second, which it can only do if this returns false.
			return false;
	}
	setCurrentIndex(candidate);
	return true;
}


void ListBox::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}

	// The body is a *panel*: one plate behind every row. The rows themselves are drawn like buttons
	// in their pressed (selected) and hovered states, because that is what those two skins already
	// are - and an idle row is deliberately transparent, so a list is text on a plate and not a
	// column of raised buttons.
	const auto bodySkin = [this] {
		return themedTheme != nullptr ? themedTheme->skin(ThemeElement::TableView, state())
									  : std::nullopt;
	};
	const auto quad = [&renderer](const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
								  const glm::fvec4& colour) {
		ColouredQuad filled;
		filled.topLeft = topLeft;
		filled.bottomRight = bottomRight;
		filled.colour = colour;
		renderer.render(filled);
	};

	// The body: the theme's slab when it has one, drawn nine-sliced so the frame keeps its authored
	// border; a flat panel otherwise. Rows are placed inside `frameBorders()`, which is the same
	// geometry the nine quads use - the two cannot disagree.
	if (const std::optional<ThemeSkin> body = bodySkin();
		body.has_value() && body->binding.texture != 0u) {
		drawSkin(renderer, *body, minimum, maximum);
	} else {
		quad(minimum, maximum, style.background);
		if (style.frameWidth > 0.0f) {
			const float width = style.frameWidth;
			quad(minimum, glm::fvec2(maximum.x, minimum.y + width), style.frame);
			quad(glm::fvec2(minimum.x, maximum.y - width), maximum, style.frame);
			quad(minimum, glm::fvec2(minimum.x + width, maximum.y), style.frame);
			quad(glm::fvec2(maximum.x - width, minimum.y), maximum, style.frame);
		}
	}

	// The theme's text for the element beats the fallback attributes; without this every row would
	// be drawn in the attribute default, which is black.
	Lotte::Text::TextAttributes attributes = rowAttributes;
	attributes.colour = style.itemText;
	if (themedTheme != nullptr) {
		// The element's own text style wins; the theme's *label* role is the next best answer, and a
		// theme that has neither leaves the fallback colour in place. Without the role fallback the
		// rows were drawn in the attribute default, which is black on a stone plate.
		if (const std::optional<Lotte::Text::TextAttributes> styled =
				themedTheme->elementTextStyle(ThemeElement::TableView, state())) {
			attributes = *styled;
		} else {
			Lotte::Text::TextAttributes role =
				themedTheme->textStyle(ThemeTextRole::Label, state());
			role.colour = style.itemText;
			attributes = role;
		}
	}

	const int last = std::min(int(rowTexts.size()), top + visibleCount() + 1);
	for (int index = top; index < last; ++index) {
		glm::fvec2 rowTopLeft;
		glm::fvec2 rowBottomRight;
		rowRect(index, rowTopLeft, rowBottomRight);
		if (rowBottomRight.y <= minimum.y || rowTopLeft.y >= maximum.y) {
			continue;
		}
		const bool selected = index == current;
		const bool hovered = index == hover;
		if (selected || hovered) {
			// Inset from the row's own edges so the bar reads as a highlight *inside* the frame,
			// never as a block that touches - let alone crosses - the border art.
			const glm::fvec2 barTopLeft(rowTopLeft.x + style.highlightInset,
										 rowTopLeft.y + 1.0f);
			const glm::fvec2 barBottomRight(rowBottomRight.x - style.highlightInset,
										   rowBottomRight.y - 1.0f);
			quad(barTopLeft, barBottomRight, selected ? style.selection : style.hover);
		}
		if (!textPainter || rowTexts[static_cast<std::size_t>(index)].empty()) {
			continue;
		}
		TextBlock block;
		block.text = rowTexts[static_cast<std::size_t>(index)];
		block.attributes = attributes;
		if (hovered) {
			// The pointer's row is the target of the next click, so it says so: brighter, and underlined
			// the way a link is - one attribute the text renderer already draws.
			block.attributes.colour = style.itemTextHover;
			block.attributes.underline = true;
		}
		block.topLeft = glm::fvec2(rowTopLeft.x + style.textPadding,
								   std::max(rowTopLeft.y, minimum.y));
		block.bottomRight = glm::fvec2(rowBottomRight.x - style.textPadding,
									   std::min(rowBottomRight.y, maximum.y));
		block.align = LabelAlign::Left;
		textPainter(block, renderer);
	}

	// The scroll indicator: a track and a thumb, drawn only when the content is taller than the
	// viewport. A full scroll bar is the `ScrollArea`'s job; a drop-down needs an indicator, not a
	// second widget to lay out. It lives in the content rect like the rows do, so it never sits on
	// the frame's art either.
	const float total = contentHeight();
	const glm::fvec4 edges = frameBorders();
	const glm::fvec2 padding = glm::max(style.contentPadding, glm::fvec2(0.0f));
	const float innerTop = minimum.y + edges.y + padding.y;
	const float innerBottom = maximum.y - edges.w - padding.y;
	const float viewport = std::max(innerBottom - innerTop, 0.0f);
	if (style.scrollIndicator > 0.0f && total > viewport && maximumTopIndex() > 0) {
		const float trackLeft = maximum.x - edges.z - padding.x - style.scrollIndicator;
		quad(glm::fvec2(trackLeft, innerTop), glm::fvec2(maximum.x - edges.z - padding.x, innerBottom),
			 style.frame * glm::fvec4(1.0f, 1.0f, 1.0f, 0.35f));
		const float thumbHeight = std::max(12.0f, viewport * viewport / total);
		const float travel = viewport - thumbHeight;
		const float thumbTop = innerTop + travel * (float(top) / float(maximumTopIndex()));
		quad(glm::fvec2(trackLeft, thumbTop),
			 glm::fvec2(maximum.x - edges.z - padding.x, thumbTop + thumbHeight), style.frame);
	}
}

void ListBox::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void ListBox::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}


} // namespace Gui
} // namespace Lotte
