#include <Sepha/Access/SphAtSpi.hpp>
#include <unordered_set>

namespace Sph {

namespace {

struct RoleEntry {
	std::uint32_t id;
	const char* name;
};

constexpr RoleEntry Roles[] = {
	{ 68u, "unknown" }, { 70u, "window" }, { 16u, "dialog" }, { 39u, "panel" },
	{ 39u, "panel" }, { 29u, "label" }, { 43u, "push button" }, { 7u, "check box" },
	{ 44u, "radio button" }, { 61u, "text" }, { 11u, "combo box" }, { 31u, "list" },
	{ 32u, "list item" }, { 55u, "table" }, { 56u, "table cell" }, { 65u, "tree" },
	{ 67u, "tree item" }, { 34u, "menu bar" }, { 33u, "menu" }, { 35u, "menu item" },
	{ 37u, "page tab" }, { 38u, "page tab list" }, { 51u, "slider" }, { 42u, "progress bar" },
	{ 64u, "tool tip" }, { 48u, "scroll bar" }, { 52u, "split pane" }
};

constexpr const char* StateNames[] = {
	"invalid", "active", "armed", "busy", "checked", "collapsed", "defunct", "editable",
	"enabled", "expandable", "expanded", "focusable", "focused", "has-tooltip", "horizontal",
	"iconified", "modal", "multi-line", "multiselectable", "opaque", "pressed", "resizable",
	"selectable", "selected", "sensitive", "showing", "single-line", "stale", "transient",
	"vertical", "visible", "manages-descendants", "indeterminate", "required", "truncated",
	"animated", "invalid-entry", "supports-autocompletion", "selectable-text", "is-default",
	"visited", "checkable", "has-popup", "read-only"
};

bool fail(std::string* error, const std::string& message)
{
	if (error != nullptr)
		*error = message;
	return false;
}

} // namespace

const char* atSpiRoleName(AtSpiRole role) noexcept
{
	const auto index = static_cast<std::size_t>(role);
	return index < std::size(Roles) ? Roles[index].name : "unknown";
}

std::uint32_t atSpiRoleId(AtSpiRole role) noexcept
{
	const auto index = static_cast<std::size_t>(role);
	return index < std::size(Roles) ? Roles[index].id : 68u;
}

const char* atSpiStateName(AtSpiState state) noexcept
{
	const auto index = static_cast<std::size_t>(state);
	return index < std::size(StateNames) ? StateNames[index] : "unknown";
}

const AtSpiNode* AtSpiTree::find(std::uint64_t id) const noexcept
{
	for (const AtSpiNode& node : nodes)
		if (node.id == id)
			return &node;
	return nullptr;
}

std::string atSpiObjectPath(std::uint64_t id)
{
	if (id == 0)
		return "/org/a11y/atspi/accessible/root";
	return "/org/a11y/atspi/accessible/" + std::to_string(id);
}

bool validateAtSpiTree(const AtSpiTree& tree, std::string* error)
{
	if (tree.nodes.empty())
		return fail(error, "tree has no nodes");
	if (tree.root == 0)
		return fail(error, "tree has no root id");
	std::unordered_set<std::uint64_t> ids;
	for (const AtSpiNode& node : tree.nodes) {
		if (node.id == 0)
			return fail(error, "node has zero id");
		if (!ids.insert(node.id).second)
			return fail(error, "duplicate node id " + std::to_string(node.id));
	}
	if (ids.count(tree.root) == 0)
		return fail(error, "root id is not present");
	std::uint64_t checked = 0;
	for (const AtSpiNode& node : tree.nodes) {
		if (node.id == tree.root) {
			if (node.parent != 0)
				return fail(error, "root must have parent 0");
		} else {
			if (node.parent == 0 || ids.count(node.parent) == 0)
				return fail(error, "node " + std::to_string(node.id) + " has no valid parent");
			if (node.parent == node.id)
				return fail(error, "node " + std::to_string(node.id) + " is its own parent");
		}
		std::unordered_set<std::uint64_t> seen;
		for (const std::uint64_t child : node.children) {
			if (!seen.insert(child).second)
				return fail(error, "node " + std::to_string(node.id) + " repeats a child");
			if (ids.count(child) == 0)
				return fail(error, "node " + std::to_string(node.id) + " references a missing child");
			const AtSpiNode* childNode = tree.find(child);
			if (childNode == nullptr || childNode->parent != node.id)
				return fail(error, "child " + std::to_string(child) + " has a mismatched parent");
		}
		++checked;
	}
	for (const AtSpiNode& node : tree.nodes) {
		if (node.parent == 0)
			continue;
		const AtSpiNode* parent = tree.find(node.parent);
		if (parent == nullptr)
			return fail(error, "missing parent");
		bool listed = false;
		for (const std::uint64_t child : parent->children)
			listed = listed || child == node.id;
		if (!listed)
			return fail(error, "node " + std::to_string(node.id) + " is not listed by its parent");
	}
	return checked == tree.nodes.size();
}

bool RecordingAtSpiTransport::connect(std::string& error)
{
	(void)error;
	connected_ = true;
	return true;
}

void RecordingAtSpiTransport::disconnect()
{
	connected_ = false;
}

bool RecordingAtSpiTransport::publish(const AtSpiTree& tree)
{
	if (!connected_)
		return false;
	published_ = tree;
	++publishCount_;
	return true;
}

void RecordingAtSpiTransport::emit(const AtSpiEvent& event)
{
	if (connected_)
		events_.push_back(event);
}

AtSpiServer::AtSpiServer(AtSpiTransport& transport) : transport_(&transport)
{
}

void AtSpiServer::setActionHandler(std::function<bool(std::uint64_t, std::string_view)> handler)
{
	actionHandler_ = std::move(handler);
	if (transport_ != nullptr)
		transport_->setActionHandler(actionHandler_);
}

bool AtSpiServer::connect(std::string& error)
{
	connected_ = transport_ != nullptr && transport_->connect(error);
	return connected_;
}

void AtSpiServer::disconnect()
{
	if (transport_ != nullptr)
		transport_->disconnect();
	connected_ = false;
}

bool AtSpiServer::publish(AtSpiTree tree, std::string* error)
{
	if (!connected_ || transport_ == nullptr)
	{
		if (error != nullptr)
			*error = "transport not connected";
		return false;
	}
	if (!validateAtSpiTree(tree, error))
		return false;
	if (!transport_->publish(tree)) {
		if (error != nullptr)
			*error = "transport rejected tree";
		return false;
	}
	tree_ = std::move(tree);
	return true;
}

std::size_t AtSpiServer::childCount(std::uint64_t id) const noexcept
{
	const AtSpiNode* node = tree_.find(id);
	return node == nullptr ? 0u : node->children.size();
}

const AtSpiNode* AtSpiServer::childAt(std::uint64_t id, std::size_t index) const noexcept
{
	const AtSpiNode* node = tree_.find(id);
	if (node == nullptr || index >= node->children.size())
		return nullptr;
	return tree_.find(node->children[index]);
}

std::uint32_t AtSpiServer::roleOf(std::uint64_t id) const noexcept
{
	const AtSpiNode* node = tree_.find(id);
	return node == nullptr ? atSpiRoleId(AtSpiRole::Unknown) : atSpiRoleId(node->role);
}

std::uint64_t AtSpiServer::statesOf(std::uint64_t id) const noexcept
{
	const AtSpiNode* node = tree_.find(id);
	return node == nullptr ? 0u : node->states;
}

std::vector<std::string> AtSpiServer::interfacesOf(std::uint64_t id) const
{
	std::vector<std::string> result;
	const AtSpiNode* node = tree_.find(id);
	if (node == nullptr)
		return result;
	result.push_back(AtSpiAccessibleInterface);
	result.push_back(AtSpiComponentInterface);
	if (!node->actions.empty())
		result.push_back(AtSpiActionInterface);
	if (!node->value.empty() || node->role == AtSpiRole::Slider
		|| node->role == AtSpiRole::ScrollBar || node->role == AtSpiRole::ProgressBar)
		result.push_back(AtSpiValueInterface);
	if (node->role == AtSpiRole::Text || node->role == AtSpiRole::ComboBox)
		result.push_back(AtSpiTextInterface);
	if (node->role == AtSpiRole::List || node->role == AtSpiRole::Tree
		|| node->role == AtSpiRole::Table || node->role == AtSpiRole::PageTabList)
		result.push_back(AtSpiSelectionInterface);
	return result;
}

bool AtSpiServer::doAction(std::uint64_t id, std::size_t actionIndex)
{
	const AtSpiNode* node = tree_.find(id);
	if (node == nullptr || actionIndex >= node->actions.size())
		return false;
	const std::string action = node->actions[actionIndex];
	if (actionHandler_ && !actionHandler_(id, action))
		return false;
	notify(AtSpiEvent { AtSpiEvent::Kind::NodeChanged, id, action });
	return true;
}

void AtSpiServer::notify(const AtSpiEvent& event)
{
	if (connected_ && transport_ != nullptr)
		transport_->emit(event);
}

} // namespace Sph
