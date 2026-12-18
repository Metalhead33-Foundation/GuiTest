#include <Lotte/Gui/Core/LteFormHost.hpp>
#include <Lotte/Gui/Controls/LteDialog.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

namespace {

/// @brief True when @p target is @p root or reachable through @p root's yielded children.
bool containsWidget(const Widget& root, const Widget& target)
{
	if (&root == &target) {
		return true;
	}
	bool found = false;
	root.iterateOverChildren([&found, &target](const Renderable& child) {
		if (found) {
			return;
		}
		if (const auto* widget = dynamic_cast<const Widget*>(&child)) {
			if (containsWidget(*widget, target)) {
				found = true;
			}
		}
	});
	return found;
}

} // namespace

FormHost::FormHost(UiDispatcher* dispatcher)
	: dispatcher_(dispatcher)
{
}

bool FormHost::pushModal(Widget& dialog)
{
	if (isModal(dialog)) {
		return false;
	}
	modals.push_back(&dialog);
	return true;
}

bool FormHost::popModal(Widget& dialog)
{
	const auto found = std::find(modals.begin(), modals.end(), &dialog);
	if (found == modals.end()) {
		return false;
	}
	modals.erase(found);
	return true;
}

void FormHost::clearModals() noexcept
{
	modals.clear();
}

Widget* FormHost::topModal() const noexcept
{
	return modals.empty() ? nullptr : modals.back();
}

bool FormHost::isModal(const Widget& widget) const noexcept
{
	return std::find(modals.begin(), modals.end(), &widget) != modals.end();
}

bool FormHost::modalOwns(const Widget& widget) const noexcept
{
	if (modals.empty()) {
		return false;
	}
	const Widget* const top = modals.back();
	for (const Widget* current = &widget; current != nullptr; current = current->parent()) {
		if (current == top) {
			return true;
		}
	}
	// A composite may own its children by value rather than through `Widget::parent()` (a Dialog's
	// buttons): the modal's yielded subtree counts as inside it too.
	return containsWidget(*top, widget);
}

bool FormHost::routeKey(const KeyEvent& event, FocusRouter& router)
{
	HostMessage message;
	message.kind = MessageKind::Key;
	message.key = event;
	if (filters.filter(message)) {
		// A filter (shortcut manager, key override) consumed the key before the form saw it.
		return true;
	}
	if (hasModal()) {
		Widget* const focused = router.focused();
		if (focused == nullptr || !modalOwns(*focused)) {
			// The keyboard is behind a modal: the key must not reach the page underneath.
			return false;
		}
	}
	return router.keyPress(event);
}

int FormHost::runModal(Dialog& dialog, const std::function<bool()>& pump)
{
	if (!pushModal(dialog)) {
		// Already on the stack (a re-entrant call): do not run a second loop over it.
		return dialog.lastResult();
	}
	dialog.open();
	bool aborted = false;
	while (dialog.isOpen()) {
		if (pump && !pump()) {
			aborted = true;
			break;
		}
		if (dispatcher_ != nullptr) {
			dispatcher_->drain();
			if (dialog.isOpen() && !pump && dispatcher_->pending() == 0) {
				// Nothing left that could close the dialog: stop instead of spinning.
				break;
			}
		} else if (!pump) {
			break;
		}
	}
	if (aborted && dialog.isOpen()) {
		dialog.close();
	}
	popModal(dialog);
	return dialog.lastResult();
}

} // namespace Gui
} // namespace Lotte
