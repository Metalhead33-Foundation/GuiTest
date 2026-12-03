/**
 * @file LteComboBox.cpp
 * @brief `ComboBox`: the header button, the scrollable row list and the z-index lift.
 */
#include <Lotte/Gui/LteComboBox.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/** @brief The empty text `itemText` returns for an out-of-range index. */
const std::string& noText() noexcept
{
	static const std::string empty;
	return empty;
}

} // namespace

ComboBox::ComboBox(std::vector<std::string> items, int initialIndex)
{
	setFlag(true, WidgetStateFlag::Enabled);
	headerWidget.setCaptionAlign(LabelAlign::Left);
	applyCaptionPadding(headerWidget);
	headerWidget.setCheckable(false);
	headerWidget.clicked.connect([this](AbstractButton*) {
		if (opened) {
			close();
		} else {
			open();
		}
	});
	// The list is hidden until opened, and its own z-index keeps it above the header when open.
	popupWidget.setHidden(true);
	popupWidget.setZIndex(1);
	current = initialIndex;
	setItems(std::move(items));
}

void ComboBox::setItems(std::vector<std::string> newItems)
{
	itemTexts = std::move(newItems);
	rebuildRows();
	if (current >= static_cast<int>(itemTexts.size())) {
		current = -1;
	}
	headerWidget.setCaptionText(currentText());
	layout();
}

const std::string& ComboBox::itemText(int index) const noexcept
{
	if (index < 0 || index >= static_cast<int>(itemTexts.size())) {
		return noText();
	}
	return itemTexts[static_cast<std::size_t>(index)];
}

void ComboBox::rebuildRows()
{
	popupWidget.clearChildren();
	rows.clear();
	const float height = std::max(1.0f, style.rowHeight);
	for (std::size_t i = 0; i < itemTexts.size(); ++i) {
		auto button = std::make_shared<Button>();
		button->setCaptionAlign(LabelAlign::Left);
		applyCaptionPadding(*button);
		button->setCaptionText(itemTexts[i]);
		if (textPainter) {
			button->setCaptionPainter(textPainter);
		}
		if (themedTheme) {
			button->setTheme(themedTheme, ThemeElement::Button);
		}
		const std::size_t index = i;
		button->clicked.connect([this, index](AbstractButton*) {
			setCurrentIndex(static_cast<int>(index));
			close();
		});
		// Content pixels: the area subtracts its own offset, so a row sits at its list position.
		popupWidget.addChild(button, glm::fvec2(0.0f, height * static_cast<float>(i)),
							 glm::fvec2(0.0f, height));
		rows.push_back(std::move(button));
	}
	popupWidget.setContentSize(glm::fvec2(0.0f, height * static_cast<float>(itemTexts.size())));
}

Button* ComboBox::row(int index) noexcept
{
	if (index < 0 || index >= static_cast<int>(rows.size())) {
		return nullptr;
	}
	return rows[static_cast<std::size_t>(index)].get();
}

void ComboBox::setCurrentIndex(int index)
{
	if (index < -1 || index >= static_cast<int>(itemTexts.size())) {
		index = -1;
	}
	applyCurrent(index);
}

void ComboBox::applyCurrent(int index)
{
	if (index == current) {
		return;
	}
	current = index;
	headerWidget.setCaptionText(currentText());
	currentChanged.emit(this, current);
}

void ComboBox::open()
{
	if (itemTexts.empty()) {
		return;
	}
	opened = true;
	closedZIndex = zIndex();
	setZIndex(closedZIndex + style.openZIndexBoost);
	popupWidget.setHidden(false);
	layout();
	// Scroll the selection into view instead of always starting at the top.
	const float height = std::max(1.0f, style.rowHeight);
	popupWidget.setScrollOffset(glm::fvec2(0.0f, height * static_cast<float>(std::max(0, current))));
}

void ComboBox::close()
{
	if (!opened) {
		return;
	}
	opened = false;
	setZIndex(closedZIndex);
	popupWidget.setHidden(true);
}

void ComboBox::setComboBoxStyle(const ComboBoxStyle& value)
{
	style = value;
	applyCaptionPadding(headerWidget);
	rebuildRows();
	layout();
}

void ComboBox::setTextPainter(TextPainter painter)
{
	textPainter = std::move(painter);
	headerWidget.setCaptionPainter(textPainter);
	for (std::shared_ptr<Button>& button : rows) {
		button->setCaptionPainter(textPainter);
	}
}

void ComboBox::setTheme(const Theme* theme)
{
	themedTheme = theme;
	headerWidget.setTheme(theme, ThemeElement::Button);
	for (std::shared_ptr<Button>& button : rows) {
		button->setTheme(theme, ThemeElement::Button);
	}
	popupWidget.setTheme(theme);
}

void ComboBox::layout()
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float headerHeight = std::min(std::max(0.0f, style.headerHeight), maximum.y - minimum.y);
	headerWidget.setPosition(minimum, glm::fvec2(maximum.x, minimum.y + headerHeight));
	// The popup occupies the reserved rows below the header. Empty rows are transparent while the
	// list is closed, so the reserved space costs layout, not appearance.
	popupWidget.setPosition(glm::fvec2(minimum.x, minimum.y + headerHeight), maximum);
	// Rows are content-space children, so their width is only known once the popup has a rect.
	const float rowHeight = std::max(1.0f, style.rowHeight);
	const float rowWidth = std::max(0.0f, maximum.x - minimum.x);
	for (std::shared_ptr<Button>& button : rows) {
		popupWidget.setChildSize(button.get(), glm::fvec2(rowWidth, rowHeight));
	}
}

bool ComboBox::onClick(const glm::fvec2& offset, std::uint8_t buttonIndex, std::uint8_t state,
					   std::uint8_t clicks)
{
	if (hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	const glm::fvec2 point = topLeft() + offset;
	// The header first: a click on it must close the list even though the popup overlaps nothing.
	if (headerWidget.contains(point)) {
		return headerWidget.onClick(point - headerWidget.topLeft(), buttonIndex, state, clicks);
	}
	if (opened && popupWidget.contains(point)) {
		return popupWidget.onClick(point - popupWidget.topLeft(), buttonIndex, state, clicks);
	}
	return true;
}

void ComboBox::applyCaptionPadding(Button& button) const
{
	// The face style and the caption's inset come from the same struct, so a themed combo and an
// unthemed one agree on where the text sits relative to the frame.
ButtonStyle face = button.buttonStyle();
face.contentPadding = style.textPadding;
button.setButtonStyle(face);
}

bool ComboBox::onWheel(float notches, const glm::fvec2& offset)
{
	if (hidden() || !opened) {
		// A closed combo does not swallow the wheel: the page under it may well scroll.
		return false;
	}
	const glm::fvec2 point = topLeft() + offset;
	if (!popupWidget.contains(point)) {
		return false;
	}
	return popupWidget.onWheel(notches, point - popupWidget.topLeft());
}

void ComboBox::onPointerMove(const glm::fvec2& offset)
{
	const glm::fvec2 point = topLeft() + offset;
	if (headerWidget.contains(point)) {
		headerWidget.onPointerMove(point - headerWidget.topLeft());
	} else if (headerWidget.isHovered()) {
		headerWidget.onPointerMove(glm::fvec2(-1.0f, -1.0f));
	}
	if (opened) {
		popupWidget.onPointerMove(point - popupWidget.topLeft());
	}
}

void ComboBox::render(GuiRenderer& renderer)
{
	(void)renderer;
	// The header and the rows are children, so the render list draws them after this call. Laying
	// out here rather than in a setter keeps a resized combo correct without a layout pass.
	layout();
}

void ComboBox::iterateOverChildren(const ChildIterator& iterator)
{
	iterator(headerWidget);
	iterator(popupWidget);
}

void ComboBox::iterateOverChildren(const ConstChildIterator& iterator) const
{
	iterator(headerWidget);
	iterator(popupWidget);
}

void ComboBox::timedUpdate(float)
{
}

} // namespace Gui
} // namespace Lotte

