#include "Lotte/Gui/Core/LteFocusRouter.hpp"
#include "Lotte/Gui/Core/LteControlPaint.hpp"
#include <algorithm>
#include <functional>

namespace Lotte {
namespace Gui {

void FocusRouter::setRoots(Roots roots)
{
	roots_ = std::move(roots);
	// A widget that left the scene must not keep the keyboard: the chain is the truth, and the
	// focused widget is in it or it is nowhere.
	if (current != nullptr) {
		const Roots widgets = chain();
		if (std::find(widgets.begin(), widgets.end(), current) == widgets.end()) {
			clearFocus();
		}
	}
}

bool FocusRouter::selectable(const Widget& widget)
{
	return widget.selectable() && widget.tabStop() && widget.visible()
		&& widget.getFlag(WidgetStateFlag::Enabled);
}

void FocusRouter::collect(const Widget& widget, Roots& out)
{
	// A hidden or disabled container takes its whole subtree with it: a field inside a page that is
	// not shown is not a Tab stop, whatever the field itself believes.
	if (widget.hidden() || !widget.getFlag(WidgetStateFlag::Enabled)) {
		return;
	}
	if (selectable(widget)) {
		out.push_back(const_cast<Widget*>(&widget));
	}
	Roots children;
	widget.iterateOverChildren(
		[&children](const Renderable& child) {
			if (const auto* widget = dynamic_cast<const Widget*>(&child)) {
				children.push_back(const_cast<Widget*>(widget));
			}
		});
	// The tie-break is what makes "just add it" work: an explicit index wins, and everything that
	// left it at the default keeps the order the container yielded.
	std::stable_sort(children.begin(), children.end(),
					 [](const Widget* left, const Widget* right) {
						 return left->tabIndex() < right->tabIndex();
					 });
	for (Widget* child : children) {
		collect(*child, out);
	}
}

FocusRouter::Roots FocusRouter::chain() const
{
	// The roots are the scene's children, so they get the same ordering rule the containers get:
	// explicit index first, the order they were added in as the tie-break.
	Roots sorted = roots_;
	std::stable_sort(sorted.begin(), sorted.end(),
					 [](const Widget* left, const Widget* right) {
						 return left != nullptr && right != nullptr
							 && left->tabIndex() < right->tabIndex();
					 });
	Roots out;
	for (Widget* root : sorted) {
		if (root != nullptr) {
			collect(*root, out);
		}
	}
	return out;
}

FocusRouter::FocusOutcome FocusRouter::requestFocus(Widget* widget)
{
	if (widget == nullptr) {
		return FocusOutcome::Denied;
	}
	if (widget == current) {
		return FocusOutcome::Unchanged;
	}
	const Roots widgets = chain();
	if (std::find(widgets.begin(), widgets.end(), widget) == widgets.end()) {
		return FocusOutcome::Denied;
	}
	if (focusGuard_ && !focusGuard_(current, widget)) {
		return FocusOutcome::Denied;
	}
	Widget* previous = current;
	if (previous != nullptr) {
		previous->setFocused(false);
	}
	current = widget;
	current->setFocused(true);
	focusChanged(previous, current);
	return FocusOutcome::Changed;
}

bool FocusRouter::setFocus(Widget* widget)
{
	if (widget == nullptr) {
		clearFocus();
		return false;
	}
	return requestFocus(widget) != FocusOutcome::Denied;
}

void FocusRouter::clearFocus()
{
	if (current == nullptr) {
		return;
	}
	Widget* previous = current;
	current = nullptr;
	previous->setFocused(false);
	focusChanged(previous, nullptr);
}

bool FocusRouter::focusNext(bool forward, bool wrap)
{
	const Roots widgets = chain();
	if (widgets.empty()) {
		return false;
	}
	const auto found = current != nullptr
		? std::find(widgets.begin(), widgets.end(), current) : widgets.end();
	long index = found == widgets.end() ? -1 : long(std::distance(widgets.begin(), found));
	const long count = long(widgets.size());
	// One step, then keep looking: the same widget twice in a row (a container that is also a stop
	// and its own child) must not cost a second Tab.
	bool landsSomewhere = false;
	for (long step = 1; step <= count; ++step) {
		long next = index + (forward ? step : -step);
		if (next < 0 || next >= count) {
			if (!wrap) {
				return false;
			}
			next = ((next % count) + count) % count;
		}
		Widget* candidate = widgets[std::size_t(next)];
		if (candidate == current) {
			// A chain of one still has a stop, and Tab there is still Tab's: it must not reach the
			// widget, even though the focus has nowhere to go.
			landsSomewhere = true;
			continue;
		}
		const FocusOutcome outcome = requestFocus(candidate);
		if (outcome == FocusOutcome::Changed) {
			return true;
		}
		if (outcome == FocusOutcome::Denied) {
			// A guard refused the step (a field whose value fails its rule): Tab was still
			// consumed and the focus stays on the field that refused, instead of landing on the
			// next candidate past it.
			return true;
		}
	}
	return landsSomewhere;
}

bool FocusRouter::keyPress(const KeyEvent& event)
{
	if (!event.pressed) {
		return false;
	}
	// Tab is a dialog key: it belongs to the chain even when a widget would rather keep it, because
	// a widget that swallowed Tab would trap the keyboard.
	if (event.code == KeyCode::Tab) {
		return focusNext(!hasModifier(event.modifiers, KeyModifier::Shift), true);
	}
	if (current == nullptr) {
		// Nothing focused yet: the first key that moves the chain starts it, and only then does the
		// key reach a widget - a form whose focus has not landed anywhere still answers Tab.
		return false;
	}
	if (current->keyPress(event)) {
		return true;
	}
	// Activation is the fallback, not the first refusal: a text field types its space, a button
	// activates on one.
	if (event.code == KeyCode::Enter || event.code == KeyCode::Space) {
		return current->activate();
	}
	return false;
}

namespace {

/// @brief Process-wide switch for the focus ring; off unless a run asks for it.
bool focusRingOn = false;

} // namespace

void setFocusRingEnabled(bool enabled) noexcept
{
	focusRingOn = enabled;
}

bool focusRingEnabled() noexcept
{
	return focusRingOn;
}

void FocusRouter::renderFocusRing(GuiRenderer& renderer) const
{
	if (!focusRingOn || current == nullptr || !current->visible()
		|| !current->wantsFocusRing()) {
		return;
	}
	drawFocusRing(renderer, current->topLeft(), current->bottomRight(), ringColour, ringInset,
				  ringDash);
}

} // namespace Gui
} // namespace Lotte
