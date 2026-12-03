#include "LtePopupHost.hpp"
#include <algorithm>

namespace Lotte {
namespace Gui {

PopupHost::PopupHost()
{
	// The host is a sibling of the real controls and has to win the z-order against all of them,
	// including a combo box that raises itself while open.
	setZIndex(1000);
	setFlag<WidgetStateFlag::Enabled>(true);
}

void PopupHost::setBounds(const glm::fvec2& topLeft, const glm::fvec2& bottomRight)
{
	boundPair[0] = glm::min(topLeft, bottomRight);
	boundPair[1] = glm::max(topLeft, bottomRight);
}

void PopupHost::open(std::shared_ptr<Widget> content)
{
	contentWidget = std::move(content);
}

void PopupHost::close()
{
	contentWidget.reset();
}

Widget* PopupHost::widgetAt(const glm::fvec2& point) const noexcept
{
	if (!contentWidget) {
		return nullptr;
	}
	return contentWidget->contains(point) ? contentWidget.get() : nullptr;
}

bool PopupHost::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						std::uint8_t clicks)
{
	(void)offset;
	if (!contentWidget) {
		return false;
	}
	const glm::fvec2 point = topLeft() + offset;
	if (contentWidget->contains(point)) {
		return contentWidget->onClick(point - contentWidget->topLeft(), button, state, clicks);
	}
	// A press outside the content is a dismissal, and it stops here: the control underneath must not
	// also be activated by the click that closed the popup.
	close();
	dismissed();
	return true;
}

void PopupHost::onPointerMove(const glm::fvec2& offset)
{
	if (!contentWidget) {
		return;
	}
	const glm::fvec2 point = topLeft() + offset;
	contentWidget->onPointerMove(point - contentWidget->topLeft());
}

bool PopupHost::onWheel(float notches, const glm::fvec2& offset)
{
	if (!contentWidget) {
		return false;
	}
	const glm::fvec2 point = topLeft() + offset;
	if (!contentWidget->contains(point)) {
		return false;
	}
	return contentWidget->onWheel(notches, point - contentWidget->topLeft());
}

bool PopupHost::keyPress(const KeyEvent& event)
{
	if (!contentWidget) {
		return false;
	}
	if (contentWidget->keyPress(event)) {
		return true;
	}
	if (event.pressed && event.code == KeyCode::Escape) {
		// Escape is the one key every popup owes the user, whoever opened it. The content gets the
		// first refusal, so a list that wants to use Escape for something else still can.
		close();
		dismissed();
		return true;
	}
	if (event.pressed && event.code == KeyCode::Tab) {
		// Tab means "leave here", and a popup that kept it would trap the keyboard. It gets out of the
		// way and hands the key back: false is not "I did nothing", it is "carry on without me".
		close();
		dismissed();
		return false;
	}
	return false;
}

void PopupHost::render(GuiRenderer& renderer)
{
	if (contentWidget) {
		contentWidget->render(renderer);
	}
}

void PopupHost::iterateOverChildren(const ChildIterator& iterator)
{
	if (contentWidget) {
		iterator(*contentWidget);
	}
}

void PopupHost::iterateOverChildren(const ConstChildIterator& iterator) const
{
	if (contentWidget) {
		iterator(*contentWidget);
	}
}

} // namespace Gui
} // namespace Lotte
