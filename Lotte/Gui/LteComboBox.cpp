#include "LteComboBox.hpp"
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

ComboBox::ComboBox(std::vector<std::string> items, int initialIndex)
{
	setFlag(true, WidgetStateFlag::Enabled);
	headerWidget.setCaptionAlign(LabelAlign::Left);
	headerWidget.setCheckable(false);
	headerWidget.clicked.connect([this](AbstractButton*) {
		if (opened) {
			close();
		} else {
			open();
		}
	});
	listWidget = std::make_shared<ListBox>();
	// A row click commits: the list reports "the selection moved" for the arrows as well, so the
	// commit has to be its `activated` signal, which a press-release on the same row emits.
	listWidget->currentChanged.connect([this](int index) { applyCurrent(index); });
	listWidget->activated.connect([this](int) { close(); });
	setComboBoxStyle(style);
	current = initialIndex;
	setItems(std::move(items));
}

ComboBox::~ComboBox()
{
	if (popupHost != nullptr && popupHost->content() == listWidget.get()) {
		popupHost->close();
	}
}

void ComboBox::setItems(std::vector<std::string> items)
{
	listWidget->setItems(std::move(items));
	if (current >= int(listWidget->itemCount())) {
		current = listWidget->itemCount() == 0 ? -1 : int(listWidget->itemCount()) - 1;
	}
	applyCurrent(current);
	if (opened) {
		// The open list follows a changed collection: a combo box is often filled from a file and
		// then opened, and a list that still shows the old rows would be a bug the caller cannot fix.
		const Gfx::PixelRect rect = popupRect();
		listWidget->setPosition(glm::fvec2(rect.x, rect.y),
								 glm::fvec2(rect.x + rect.width, rect.y + rect.height));
	}
}

void ComboBox::setCurrentIndex(int index)
{
	applyCurrent(index);
	listWidget->setCurrentIndex(current, false);
}

void ComboBox::applyCurrent(int index)
{
	const int clamped = index >= 0 && index < int(listWidget->itemCount()) ? index : -1;
	headerWidget.setCaptionText(itemText(clamped));
	if (clamped == current) {
		return;
	}
	current = clamped;
	currentChanged(this, current);
}
Gfx::PixelRect ComboBox::popupRect() const
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float headerHeight = std::min(std::max(style.headerHeight, 0.0f),
										maximum.y - minimum.y);
	const float headerBottom = minimum.y + headerHeight;
	const glm::fvec2 extent = maximum - minimum;

	const int rows = std::max(1, std::min(style.maxVisibleItems, int(listWidget->itemCount())));
	const float rowHeight = std::max(1.0f, style.itemHeight);
	float height = float(rows) * rowHeight;
	const float width = style.dropDownWidth > 0.0f ? style.dropDownWidth : extent.x;

	Gfx::PixelRect rect;
	rect.x = minimum.x;
	rect.y = headerBottom;
	rect.width = width;
	rect.height = height;

	// Placement: below when it fits, above when only that side has room, clamped when neither does.
	if (popupHost != nullptr) {
		const glm::fvec2* bounds = popupHost->bounds();
		const bool fitsBelow = headerBottom + height <= bounds[1].y;
		const bool fitsAbove = minimum.y - height >= bounds[0].y;
		if (!fitsBelow && fitsAbove) {
			rect.y = minimum.y - height;
		} else if (!fitsBelow) {
			height = std::max(rowHeight, bounds[1].y - headerBottom);
			rect.height = height;
		}
		if (bounds[1].x > 0.0f && rect.x + width > bounds[1].x) {
			rect.x = std::max(bounds[0].x, bounds[1].x - width);
		}
	}
	return rect;
}

void ComboBox::open()
{
	if (opened || listWidget->itemCount() == 0) {
		return;
	}
	opened = true;
	const Gfx::PixelRect rect = popupRect();
	listWidget->setPosition(glm::fvec2(rect.x, rect.y),
							 glm::fvec2(rect.x + rect.width, rect.y + rect.height));
	listWidget->setCurrentIndex(current, false);
	// Centre the selection in the visible rows, the way a drop-down that opens on a long list does.
	const int visible = std::max(1, listWidget->visibleCount());
	listWidget->setTopIndex(current < 0 ? 0 : current - visible / 2);
	if (popupHost != nullptr) {
		popupHost->open(listWidget);
	}
}

void ComboBox::setPopupHost(PopupHost* host)
{
	popupHost = host;
	dismissalLink.disconnect();
	if (popupHost != nullptr) {
		// A press outside the list, or Escape, closes the host; the combo has to notice, or the next
		// press on its header would think the list is still down and close it a second time.
		dismissalLink = Elv::Util::ScopedConnection<>(popupHost->dismissed.connect([this] { close(); }));
	}
}

void ComboBox::close()
{
	if (!opened) {
		return;
	}
	opened = false;
	if (popupHost != nullptr && popupHost->content() == listWidget.get()) {
		popupHost->close();
	}
}

void ComboBox::layout()
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float headerHeight = std::min(std::max(style.headerHeight, 0.0f),
										maximum.y - minimum.y);
	headerWidget.setPosition(minimum, glm::fvec2(maximum.x, minimum.y + headerHeight));
}

void ComboBox::setComboBoxStyle(const ComboBoxStyle& value)
{
	style = value;
	applyCaptionPadding(headerWidget);
	ListBoxStyle rowStyle = listWidget->listBoxStyle();
	rowStyle.itemHeight = std::max(1.0f, style.itemHeight);
	rowStyle.textPadding = style.textPadding.x;
	listWidget->setListBoxStyle(rowStyle);
	layout();
}

void ComboBox::setTextPainter(TextPainter painter)
{
	textPainter = std::move(painter);
	headerWidget.setCaptionPainter(textPainter);
	listWidget->setTextPainter(textPainter);
}

void ComboBox::setTheme(const Theme* theme)
{
	themedTheme = theme;
	headerWidget.setTheme(theme, ThemeElement::Button);
	listWidget->setTheme(theme);
}

void ComboBox::applyCaptionPadding(Button& button) const
{
	// The face style and the caption's inset come from the same struct, so a themed combo and an
	// unthemed one agree on where the text sits relative to the frame.
	ButtonStyle face = button.buttonStyle();
	face.contentPadding = style.textPadding;
	button.setButtonStyle(face);
}

bool ComboBox::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	if (hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	// The header is a child positioned from this rectangle, and a widget can be moved without a
	// repaint in between (a layout pass, a test). Laying it out here keeps the hit test honest.
	layout();
	const glm::fvec2 point = topLeft() + offset;
	if (headerWidget.contains(point)) {
		return headerWidget.onClick(point - headerWidget.topLeft(), button, state, clicks);
	}
	return true;
}

void ComboBox::onPointerMove(const glm::fvec2& offset)
{
	layout();
	const glm::fvec2 point = topLeft() + offset;
	headerWidget.onPointerMove(point - headerWidget.topLeft());
}

bool ComboBox::keyPress(const KeyEvent& event)
{
	if (!event.pressed || hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	if (opened) {
		// While the list is open it owns the keys; the popup host offers it the event first and only
		// falls back to Escape handling, which it does itself.
		return false;
	}
	const int count = int(listWidget->itemCount());
	if (count == 0) {
		return false;
	}
	switch (event.code) {
		case KeyCode::Up:
			applyCurrent(current < 0 ? 0 : std::max(0, current - 1));
			return true;
		case KeyCode::Down:
			applyCurrent(current < 0 ? 0 : std::min(count - 1, current + 1));
			return true;
		case KeyCode::Home:
			applyCurrent(0);
			return true;
		case KeyCode::End:
			applyCurrent(count - 1);
			return true;
		case KeyCode::Enter:
			open();
			return true;
		default:
			return false;
	}
}

void ComboBox::render(GuiRenderer& renderer)
{
	(void)renderer;
	// The header is a child and draws itself; laying out here keeps a resized combo correct without
	// a separate layout pass.
	layout();
}

void ComboBox::iterateOverChildren(const ChildIterator& iterator)
{
	iterator(headerWidget);
}

void ComboBox::iterateOverChildren(const ConstChildIterator& iterator) const
{
	iterator(headerWidget);
}

} // namespace Gui
} // namespace Lotte
