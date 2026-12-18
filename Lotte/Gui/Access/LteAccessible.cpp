#include <Lotte/Gui/Access/LteAccessible.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <algorithm>
#include <array>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Names in the same order as the @ref AccessibleRole enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(AccessibleRole::Count)> RoleNames = {
	"unknown",     "window",      "dialog",       "panel",      "group-box",  "label",
	"button",      "check-box",   "radio-button", "text-input", "combo-box",  "list",
	"list-item",   "grid",        "grid-cell",    "tree",       "tree-item",  "menu-bar",
	"menu",        "menu-item",   "tab",          "tab-panel",  "slider",     "progress-bar",
	"tool-tip",    "scroll-bar",  "splitter",    "tab-list"
};

/// @brief One state bit and its name; flags are powers of two, so a pair list beats an index.
struct StateName {
	AccessibleStateFlag flag;
	const char* name;
};

/// @brief Names for every @ref AccessibleStateFlag value.
constexpr std::array<StateName, 16> StateNames = {
	StateName { AccessibleStateFlag::Enabled, "enabled" },
	StateName { AccessibleStateFlag::Focused, "focused" },
	StateName { AccessibleStateFlag::Focusable, "focusable" },
	StateName { AccessibleStateFlag::Checkable, "checkable" },
	StateName { AccessibleStateFlag::Checked, "checked" },
	StateName { AccessibleStateFlag::Expanded, "expanded" },
	StateName { AccessibleStateFlag::Collapsed, "collapsed" },
	StateName { AccessibleStateFlag::Selected, "selected" },
	StateName { AccessibleStateFlag::Selectable, "selectable" },
	StateName { AccessibleStateFlag::Editable, "editable" },
	StateName { AccessibleStateFlag::ReadOnly, "read-only" },
	StateName { AccessibleStateFlag::Busy, "busy" },
	StateName { AccessibleStateFlag::Hidden, "hidden" },
	StateName { AccessibleStateFlag::Modal, "modal" },
	StateName { AccessibleStateFlag::MultiSelectable, "multi-selectable" },
	StateName { AccessibleStateFlag::Invalid, "invalid" }
};

/// @brief Names in the same order as the @ref AccessibleAction enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(AccessibleAction::Count)> ActionNames = {
	"activate", "set-focus", "toggle", "expand", "collapse", "increment", "decrement", "select"
};

/// @brief Names in the same order as the @ref AccessibleEventKind enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(AccessibleEventKind::Count)> EventNames = {
	"focus-changed", "selection-changed", "value-changed", "name-changed", "state-changed",
	"announcement"
};

/// @brief Looks @p name up in a name table; false resets @p out to enumerator zero.
template <typename Enum, std::size_t count>
bool parseName(std::string_view name, const std::array<const char*, count>& names, Enum& out) noexcept
{
	for (std::size_t index = 0; index < count; ++index) {
		if (name == names[index]) {
			out = static_cast<Enum>(index);
			return true;
		}
	}
	out = static_cast<Enum>(0);
	return false;
}

/// @brief Builds a node from a widget's own answer and its rectangle.
AccessibleNode nodeFromWidget(const Widget& widget)
{
	const AccessibleInfo info = widget.accessibleInfo();
	AccessibleNode node;
	node.ref = AccessibleNodeRef { &widget, -1, -1 };
	node.role = info.role;
	node.name = info.name;
	node.description = info.description;
	node.value = info.value;
	node.errorText = info.errorText;
	node.states = info.states;
	node.actions = info.actions;
	node.topLeft = widget.topLeft();
	node.bottomRight = widget.bottomRight();
	return node;
}

void appendRenderable(const Renderable& renderable, std::vector<AccessibleNode>& out);

/// @brief Appends one widget node (with item children and widget children) unless it is hidden.
void appendWidget(const Widget& widget, std::vector<AccessibleNode>& out)
{
	if (widget.hidden()) {
		return;
	}
	AccessibleNode node = nodeFromWidget(widget);
	widget.appendAccessibleChildren(node.children);
	widget.iterateOverChildren([&node](const Renderable& child) { appendRenderable(child, node.children); });
	out.push_back(std::move(node));
}

/// @brief Appends a renderable's widget descendants; non-widget nodes are transparent.
void appendRenderable(const Renderable& renderable, std::vector<AccessibleNode>& out)
{
	if (const auto* widget = dynamic_cast<const Widget*>(&renderable)) {
		appendWidget(*widget, out);
		return;
	}
	renderable.iterateOverChildren([&out](const Renderable& child) { appendRenderable(child, out); });
}

/// @brief Collects depth-first pre-order pointers.
void flattenInto(const AccessibleNode& node, std::vector<const AccessibleNode*>& out)
{
	out.push_back(&node);
	for (const AccessibleNode& child : node.children) {
		flattenInto(child, out);
	}
}

/// @brief Recursive match on the full ref.
const AccessibleNode* findIn(const AccessibleNode& node, const AccessibleNodeRef& ref) noexcept
{
	if (node.ref == ref) {
		return &node;
	}
	for (const AccessibleNode& child : node.children) {
		if (const AccessibleNode* found = findIn(child, ref)) {
			return found;
		}
	}
	return nullptr;
}

} // namespace

const char* accessibleRoleName(AccessibleRole role) noexcept
{
	const auto index = static_cast<std::size_t>(role);
	return index < RoleNames.size() ? RoleNames[index] : RoleNames[0];
}

bool parseAccessibleRole(std::string_view name, AccessibleRole& out) noexcept
{
	return parseName(name, RoleNames, out);
}

const char* accessibleStateName(AccessibleStateFlag flag) noexcept
{
	for (const StateName& entry : StateNames) {
		if (entry.flag == flag) {
			return entry.name;
		}
	}
	return "unknown";
}

const char* accessibleActionName(AccessibleAction action) noexcept
{
	const auto index = static_cast<std::size_t>(action);
	return index < ActionNames.size() ? ActionNames[index] : "unknown";
}

bool parseAccessibleAction(std::string_view name, AccessibleAction& out) noexcept
{
	return parseName(name, ActionNames, out);
}

const char* accessibleEventKindName(AccessibleEventKind kind) noexcept
{
	const auto index = static_cast<std::size_t>(kind);
	return index < EventNames.size() ? EventNames[index] : "unknown";
}

AccessibleNode buildAccessibleTree(const Renderable& root)
{
	if (const auto* widget = dynamic_cast<const Widget*>(&root)) {
		AccessibleNode node = nodeFromWidget(*widget);
		if (!widget->hidden()) {
			widget->appendAccessibleChildren(node.children);
			widget->iterateOverChildren(
				[&node](const Renderable& child) { appendRenderable(child, node.children); });
		}
		return node;
	}
	AccessibleNode node;
	node.role = AccessibleRole::Panel;
	root.iterateOverChildren([&node](const Renderable& child) { appendRenderable(child, node.children); });
	return node;
}

const AccessibleNode* findAccessibleNode(const AccessibleNode& tree, const AccessibleNodeRef& ref) noexcept
{
	return findIn(tree, ref);
}

std::vector<const AccessibleNode*> flattenAccessibleTree(const AccessibleNode& tree)
{
	std::vector<const AccessibleNode*> out;
	flattenInto(tree, out);
	return out;
}

AccessibilitySession::AccessibilitySession(const Renderable& root, FocusRouter* router)
	: root_(&root)
{
	setFocusRouter(router);
}

AccessibilitySession::~AccessibilitySession() = default;

void AccessibilitySession::setFocusRouter(FocusRouter* router)
{
	focusLink.disconnect();
	router_ = router;
	if (router_ != nullptr) {
		focusLink = Elv::Util::ScopedConnection<Widget*, Widget*>(
			router_->focusChanged.connect([this](Widget* previous, Widget* current) {
				// The router's signal is (previous, current); the event carries who has it now.
				onFocusChanged(current, previous);
			}));
	}
}

AccessibleNode AccessibilitySession::snapshot() const
{
	return root_ != nullptr ? buildAccessibleTree(*root_) : AccessibleNode {};
}

bool AccessibilitySession::performAction(const AccessibleNodeRef& ref, AccessibleAction action)
{
	if (!ref.isValid()) {
		return false;
	}
	if (action == AccessibleAction::SetFocus) {
		return setFocus(ref);
	}
	Widget* owner = const_cast<Widget*>(ref.owner);
	return owner->performAccessibleAction(action, ref.row, ref.column);
}

bool AccessibilitySession::setFocus(const AccessibleNodeRef& ref)
{
	if (!ref.isValid()) {
		return false;
	}
	Widget* owner = const_cast<Widget*>(ref.owner);
	if (router_ != nullptr) {
		if (!router_->setFocus(owner)) {
			return false;
		}
	} else {
		owner->setFlag(true, WidgetStateFlag::Focused);
		emitFor(AccessibleEventKind::FocusChanged, *owner);
	}
	if (ref.isItem()) {
		return owner->performAccessibleAction(AccessibleAction::Select, ref.row, ref.column);
	}
	return true;
}

void AccessibilitySession::notifySelectionChanged(const Widget& widget)
{
	emitFor(AccessibleEventKind::SelectionChanged, widget);
}

void AccessibilitySession::notifyValueChanged(const Widget& widget)
{
	emitFor(AccessibleEventKind::ValueChanged, widget);
}

void AccessibilitySession::notifyNameChanged(const Widget& widget)
{
	emitFor(AccessibleEventKind::NameChanged, widget);
}

void AccessibilitySession::notifyStateChanged(const Widget& widget)
{
	emitFor(AccessibleEventKind::StateChanged, widget);
}

void AccessibilitySession::announce(std::string text)
{
	AccessibleEvent notification;
	notification.kind = AccessibleEventKind::Announcement;
	notification.text = std::move(text);
	event.emit(notification);
}

void AccessibilitySession::emitFor(AccessibleEventKind kind, const Widget& widget)
{
	AccessibleEvent notification;
	notification.kind = kind;
	notification.ref = AccessibleNodeRef { &widget, -1, -1 };
	notification.text = widget.accessibleInfo().name;
	event.emit(notification);
}

void AccessibilitySession::onFocusChanged(Widget* current, Widget* previous)
{
	(void)previous;
	if (current == nullptr) {
		AccessibleEvent notification;
		notification.kind = AccessibleEventKind::FocusChanged;
		event.emit(notification);
		return;
	}
	emitFor(AccessibleEventKind::FocusChanged, *current);
}

} // namespace Gui
} // namespace Lotte
