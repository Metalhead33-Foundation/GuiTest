#include "Lotte/Gui/Controls/LtePopupHost.hpp"
#include <algorithm>
#include <vector>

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
	// The caller is taking the surface over; the levels it replaces are gone, but this is not a
	// dismissal. Report them so their owners can reset per-level state, then install the new base.
	if (!popups.empty()) {
		std::vector<std::shared_ptr<Widget>> closing = std::move(popups);
		popups.clear();
		reportClosed(closing);
	}
	if (content) {
		popups.push_back(std::move(content));
	}
}

void PopupHost::push(std::shared_ptr<Widget> content)
{
	if (content) {
		popups.push_back(std::move(content));
	}
}

void PopupHost::reportClosed(const std::vector<std::shared_ptr<Widget>>& closing)
{
	// Top first: a submenu closes before the menu that opened it, which is the order a listener
	// needs if it clears a parent's "open child" mark.
	for (auto level = closing.rbegin(); level != closing.rend(); ++level) {
		if (*level) {
			if (level->get() == pressedLevel) {
				// A release must never be delivered to a level that has already left the stack.
				pressedLevel = nullptr;
			}
			levelClosed(level->get());
		}
	}
}

void PopupHost::close()
{
	if (popups.empty()) {
		return;
	}
	std::vector<std::shared_ptr<Widget>> closing = std::move(popups);
	popups.clear();
	reportClosed(closing);
	dismissed();
}

bool PopupHost::closeTop()
{
	if (popups.empty()) {
		return false;
	}
	std::vector<std::shared_ptr<Widget>> closing;
	closing.push_back(std::move(popups.back()));
	popups.pop_back();
	reportClosed(closing);
	if (popups.empty()) {
		dismissed();
	}
	return true;
}

bool PopupHost::closeContent(Widget* content)
{
	if (content == nullptr) {
		return false;
	}
	const auto found = std::find_if(popups.begin(), popups.end(),
		[content](const std::shared_ptr<Widget>& level) { return level.get() == content; });
	if (found == popups.end()) {
		return false;
	}
	std::vector<std::shared_ptr<Widget>> closing(found, popups.end());
	popups.erase(found, popups.end());
	reportClosed(closing);
	if (popups.empty()) {
		dismissed();
	}
	return true;
}

Widget* PopupHost::widgetAt(const glm::fvec2& point) const noexcept
{
	// Topmost first: a submenu overlaps its parent's edge by a pixel, and the press belongs to the
	// level the user sees on top.
	for (auto level = popups.rbegin(); level != popups.rend(); ++level) {
		if (*level && (*level)->contains(point)) {
			return level->get();
		}
	}
	return nullptr;
}

bool PopupHost::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						std::uint8_t clicks)
{
	if (popups.empty()) {
		pressedLevel = nullptr;
		return false;
	}
	const glm::fvec2 point = topLeft() + offset;
	if (state == 0) {
		// The release belongs to the level the press reached, even when the pointer left it - or when
		// a menu opened *during* this gesture and the release is outside it. A release never
		// dismisses: the press is the decision.
		Widget* target = pressedLevel;
		pressedLevel = nullptr;
		if (target != nullptr) {
			return target->onClick(point - target->topLeft(), button, 0, clicks);
		}
		return true;
	}
	Widget* target = widgetAt(point);
	pressedLevel = target;
	if (target != nullptr) {
		return target->onClick(point - target->topLeft(), button, state, clicks);
	}
	// A press outside every level is a dismissal, and it stops here: the control underneath must not
	// also be activated by the click that closed the popup. The point travels first, because a menu
	// bar may want to open the title the press landed on.
	pressedLevel = nullptr;
	dismissedAt(point);
	close();
	return true;
}

void PopupHost::onPointerMove(const glm::fvec2& offset)
{
	if (popups.empty()) {
		return;
	}
	const glm::fvec2 point = topLeft() + offset;
	// Every level is told, not only the one under the pointer: a parent menu has to learn that the
	// pointer left its own rows (to clear the highlight) while the submenu beside it is being used.
	for (const std::shared_ptr<Widget>& level : popups) {
		if (level) {
			level->onPointerMove(point - level->topLeft());
		}
	}
}

bool PopupHost::onWheel(float notches, const glm::fvec2& offset)
{
	if (popups.empty()) {
		return false;
	}
	const glm::fvec2 point = topLeft() + offset;
	for (auto level = popups.rbegin(); level != popups.rend(); ++level) {
		if (*level && (*level)->contains(point)) {
			return (*level)->onWheel(notches, point - (*level)->topLeft());
		}
	}
	return false;
}

bool PopupHost::keyPress(const KeyEvent& event)
{
	if (popups.empty()) {
		return false;
	}
	Widget* top = popups.back().get();
	if (top != nullptr && top->keyPress(event)) {
		return true;
	}
	if (!event.pressed) {
		return false;
	}
	if (event.code == KeyCode::Escape) {
		// One level per Escape: a submenu leaves first, and the menu it came from stays. The content
		// gets the first refusal, so a control that wants Escape for something else still can.
		closeTop();
		return true;
	}
	if (event.code == KeyCode::Tab) {
		// Tab means "leave here", and a popup that kept it would trap the keyboard. The whole stack
		// gets out of the way and hands the key back: false is "carry on without me".
		close();
		return false;
	}
	return false;
}

void PopupHost::render(GuiRenderer& renderer)
{
	for (const std::shared_ptr<Widget>& level : popups) {
		if (level) {
			level->render(renderer);
		}
	}
}

void PopupHost::iterateOverChildren(const ChildIterator& iterator)
{
	for (const std::shared_ptr<Widget>& level : popups) {
		if (level) {
			iterator(*level);
		}
	}
}

void PopupHost::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const std::shared_ptr<Widget>& level : popups) {
		if (level) {
			iterator(*level);
		}
	}
}

} // namespace Gui
} // namespace Lotte
