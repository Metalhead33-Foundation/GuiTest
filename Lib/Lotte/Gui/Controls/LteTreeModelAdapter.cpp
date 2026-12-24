#include <Lotte/Gui/Controls/LteTreeModelAdapter.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

TreeModelAdapter::TreeModelAdapter(std::shared_ptr<AbstractItemModel> source)
	: source(std::move(source))
{
	connectSource();
	refresh();
}

TreeModelAdapter::~TreeModelAdapter()
{
	disconnectSource();
}

void TreeModelAdapter::setModel(std::shared_ptr<AbstractItemModel> value)
{
	if (source == value) {
		return;
	}
	disconnectSource();
	nodesById.clear();
	source = std::move(value);
	connectSource();
	refresh();
}

void TreeModelAdapter::refresh()
{
	rootNodes.clear();
	if (source) {
		const int roots = source->rowCount();
		for (int row = 0; row < roots; ++row) {
			const ItemIndex index = source->index(row, 0);
			if (index.isValid()) {
				rootNodes.push_back(makeNode(index));
			}
		}
	}
	rootsChanged.emit();
}

std::vector<std::shared_ptr<TreeNode>> TreeModelAdapter::makeChildren(const ItemIndex& parent)
{
	std::vector<std::shared_ptr<TreeNode>> children;
	if (!source) {
		return children;
	}
	const int count = source->rowCount(parent);
	children.reserve(std::size_t(std::max(count, 0)));
	for (int row = 0; row < count; ++row) {
		const ItemIndex child = source->index(row, 0, parent);
		if (child.isValid()) {
			children.push_back(makeNode(child));
		}
	}
	return children;
}

void TreeModelAdapter::reconcileChildren(const std::shared_ptr<TreeNode>& node,
										 const ItemIndex& index)
{
	if (!node) {
		return;
	}
	node->children = makeChildren(index);
	node->childrenLoaded = true;
	node->childLoader = nullptr;
}

std::shared_ptr<TreeNode> TreeModelAdapter::makeNode(const ItemIndex& index)
{
	const std::uint64_t id = index.internalId();
	auto existing = nodesById.find(id);
	std::shared_ptr<TreeNode> node;
	if (existing != nodesById.end()) {
		node = existing->second;
		node->text = source->data(index, ItemRole::Display).text();
		node->icon = source->data(index, ItemRole::Decoration).icon();
	} else {
		node = TreeNode::make(source->data(index, ItemRole::Display).text());
		node->icon = source->data(index, ItemRole::Decoration).icon();
		nodesById.emplace(id, node);
	}
	const bool children = source->hasChildren(index);
	if (children) {
		if (node->childrenLoaded) {
			reconcileChildren(node, index);
		} else {
			node->childLoader = [this, index] { return makeChildren(index); };
		}
	} else if (node->childrenLoaded) {
		node->children.clear();
		node->childLoader = nullptr;
	} else {
		node->childLoader = nullptr;
		node->childrenLoaded = true;
	}
	return node;
}

void TreeModelAdapter::connectSource()
{
	if (!source) {
		return;
	}
	resetLink = Elv::Util::ScopedConnection<>(source->modelReset.connect([this] { refresh(); }));
	insertedLink = Elv::Util::ScopedConnection<ItemIndex, int, int>(
		source->rowsInserted.connect([this](ItemIndex, int, int) { refresh(); }));
	removedLink = Elv::Util::ScopedConnection<ItemIndex, int, int>(
		source->rowsRemoved.connect([this](ItemIndex, int, int) { refresh(); }));
	movedLink = Elv::Util::ScopedConnection<ItemIndex, int, int, ItemIndex, int>(
		source->rowsMoved.connect([this](ItemIndex, int, int, ItemIndex, int) { refresh(); }));
	dataLink = Elv::Util::ScopedConnection<ItemIndex, ItemIndex, std::vector<ItemRole>>(
		source->dataChanged.connect([this](ItemIndex, ItemIndex, std::vector<ItemRole>) {
			refresh();
		}));
	layoutLink = Elv::Util::ScopedConnection<>(source->layoutChanged.connect([this] {
		refresh();
	}));
}

void TreeModelAdapter::disconnectSource()
{
	resetLink.disconnect();
	insertedLink.disconnect();
	removedLink.disconnect();
	movedLink.disconnect();
	dataLink.disconnect();
	layoutLink.disconnect();
}

} // namespace Gui
} // namespace Lotte
