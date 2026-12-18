/**
 * @file LteDialog.cpp
 * @brief `Dialog`: the frame, the message and the result row.
 */
#include <Lotte/Gui/Controls/LteDialog.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

Dialog::Dialog()
{
	setFlag(true, WidgetStateFlag::Enabled);
	// Closed until the caller opens it: a dialog is not something to pop up because it exists.
	setHidden(true);
}

Dialog::Dialog(std::string title, std::string messageText)
	: Dialog()
{
	frameBox.setTitle(std::move(title));
	messageLabel_.setText(std::move(messageText));
}

void Dialog::setTitle(std::string value)
{
	frameBox.setTitle(std::move(value));
}

void Dialog::setMessage(std::string value)
{
	messageLabel_.setText(std::move(value));
	layout();
}

void Dialog::setTextPainter(TextPainter painter)
{
	frameBox.titleLabel().setPainter(painter);
	messageLabel_.setPainter(painter);
}

int Dialog::addButton(std::string caption, int buttonResult)
{
	Entry entry;
	entry.result = buttonResult;
	entry.button = std::make_unique<Button>();
	entry.button->setCaptionText(std::move(caption));
	entry.button->setCaptionAlign(LabelAlign::Centre);
	if (themedTheme) {
		entry.button->setTheme(themedTheme, ThemeElement::Button);
	}
	const std::size_t index = buttons.size();
	// By index, not by pointer: the heap-owned button keeps its address, but the vector that
	// holds the entries does not promise stability across a push_back.
	entry.button->clicked.connect([this, index](AbstractButton*) { buttonClicked(index); });
	buttons.push_back(std::move(entry));
	layout();
	return static_cast<int>(index);
}

void Dialog::clearButtons()
{
	buttons.clear();
}

Button* Dialog::button(int index) noexcept
{
	if (index < 0 || index >= static_cast<int>(buttons.size())) {
		return nullptr;
	}
	return buttons[static_cast<std::size_t>(index)].button.get();
}

void Dialog::buttonClicked(std::size_t index)
{
	if (index >= buttons.size()) {
		return;
	}
	result = buttons[index].result;
	if (closesOnResult) {
		close();
	}
	finished.emit(this, result);
}

void Dialog::open()
{
	if (focusRouter_ != nullptr) {
		// Remember who had focus before the dialog becomes a scope; close() restores it.
		previousFocus = focusRouter_->focused();
	}
	setHidden(false);
	layout();
	if (focusRouter_ != nullptr) {
		for (const Entry& entry : buttons) {
			if (entry.button != nullptr && focusRouter_->setFocus(entry.button.get())) {
				break;
			}
		}
	}
}

void Dialog::close()
{
	setHidden(true);
	if (focusRouter_ != nullptr && previousFocus != nullptr) {
		Widget* target = previousFocus;
		previousFocus = nullptr;
		focusRouter_->setFocus(target);
	}
}

void Dialog::setDialogStyle(const DialogStyle& value)
{
	style = value;
	layout();
}

void Dialog::setTheme(const Theme* theme)
{
	themedTheme = theme;
	frameBox.setTheme(theme);
	for (Entry& entry : buttons) {
		entry.button->setTheme(theme, ThemeElement::Button);
	}
}

void Dialog::layout()
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	frameBox.setPosition(minimum, maximum);

	const float padding = std::max(0.0f, style.padding);
	const float rowHeight = std::max(0.0f, style.buttonHeight);
	const float rowTop = std::max(minimum.y, maximum.y - padding - rowHeight);
	// The title sits on the frame's top line, so the message starts below two padding bands.
	messageLabel_.setPosition(glm::fvec2(minimum.x + padding, minimum.y + padding * 2.0f),
							  glm::fvec2(maximum.x - padding, rowTop - padding));

	const std::size_t count = buttons.size();
	if (count == 0) {
		return;
	}
	const float gap = std::max(0.0f, style.buttonGap);
	const float available = std::max(0.0f, (maximum.x - minimum.x) - padding * 2.0f);
	const float width = std::min(style.buttonWidth, (available - gap * static_cast<float>(count - 1))
														/ static_cast<float>(count));
	float x = minimum.x + (maximum.x - minimum.x - (width * static_cast<float>(count)
													+ gap * static_cast<float>(count - 1)))
							   * 0.5f;
	for (Entry& entry : buttons) {
		entry.button->setPosition(glm::fvec2(x, rowTop), glm::fvec2(x + width, rowTop + rowHeight));
		x += width + gap;
	}
}


bool Dialog::onClick(const glm::fvec2& offset, std::uint8_t buttonIndex, std::uint8_t state,
					 std::uint8_t clicks)
{
	if (hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	const glm::fvec2 point = topLeft() + offset;
	for (Entry& entry : buttons) {
		Widget& target = *entry.button;
		if (target.hidden() || !target.contains(point)) {
			continue;
		}
		return target.onClick(point - target.topLeft(), buttonIndex, state, clicks);
	}
	// The frame and the message are display-only; the dialog still owns the click so it does not
	// fall through to whatever is behind it.
	return true;
}

void Dialog::onPointerMove(const glm::fvec2& offset)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 point = topLeft() + offset;
	for (Entry& entry : buttons) {
		Widget& target = *entry.button;
		if (target.contains(point)) {
			target.onPointerMove(point - target.topLeft());
		} else if (target.getFlag(WidgetStateFlag::InMouseFocus)) {
			target.onPointerMove(glm::fvec2(-1.0f, -1.0f));
		}
	}
}

void Dialog::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	layout();
	// The frame is not in the render tree - it has no children of its own - so the dialog paints
	// it directly. That also keeps the panel behind the message and the buttons.
	frameBox.render(renderer);
	messageLabel_.render(renderer);
}

void Dialog::iterateOverChildren(const ChildIterator& iterator)
{
	for (Entry& entry : buttons) {
		iterator(*entry.button);
	}
}

void Dialog::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const Entry& entry : buttons) {
		iterator(*entry.button);
	}
}

void Dialog::timedUpdate(float)
{
}

AccessibleRole Dialog::accessibleRole() const noexcept
{
	return AccessibleRole::Dialog;
}

AccessibleInfo Dialog::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	info.name = title();
	info.description = message();
	if (isOpen()) {
		info.states |= AccessibleStateFlag::Modal;
	}
	return info;
}

} // namespace Gui
} // namespace Lotte
