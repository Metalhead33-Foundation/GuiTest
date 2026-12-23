#include "Lotte/Gui/Controls/LteTreeView.hpp"
#include <Lotte/Gui/Controls/LteTreeModelAdapter.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <utility>

namespace {

bool startsWithIgnoreCase(const std::string& text, const std::string& prefix) noexcept
{
	if (text.size() < prefix.size())
		return false;
	for (std::size_t index = 0; index < prefix.size(); ++index) {
		const unsigned char left = static_cast<unsigned char>(text[index]);
		const unsigned char right = static_cast<unsigned char>(prefix[index]);
		const auto lower = [](unsigned char value) {
			return value >= 'A' && value <= 'Z' ? static_cast<unsigned char>(value - 'A' + 'a') : value;
		};
		if (lower(left) != lower(right))
			return false;
	}
	return true;
}

} // namespace

namespace Lotte {
namespace Gui {

namespace {

/** @brief True when @p point lies inside @p rect, edges included. */
bool rectContains(const Gfx::PixelRect& rect, const glm::fvec2& point) noexcept
{
	return point.x >= rect.x && point.x <= rect.x + rect.width && point.y >= rect.y
		&& point.y <= rect.y + rect.height;
}

/** @brief The empty caption returned for an out-of-range row. */
const std::string& emptyText() noexcept
{
	static const std::string empty;
	return empty;
}

} // namespace

TreeView::TreeView()
{
	setSelectionMode(SelectionMode::One);
	selectionLink = Elv::Util::ScopedConnection<>(
		selectionChanged.connect([this] {
			if (!rebuilding) {
				syncSelectedNodes();
			}
		}));
}

void TreeView::setRoots(std::vector<std::shared_ptr<TreeNode>> roots)
{
	modelRootsLink.disconnect();
	modelAdapter.reset();
	modelSource.reset();
	rootNodes = std::move(roots);
	rebuildVisible();
}

void TreeView::setModel(std::shared_ptr<AbstractItemModel> value)
{
	modelRootsLink.disconnect();
	modelAdapter.reset();
	modelSource = std::move(value);
	if (!modelSource) {
		rootNodes.clear();
		rebuildVisible();
		return;
	}
	modelAdapter = std::make_shared<TreeModelAdapter>(modelSource);
	modelRootsLink = Elv::Util::ScopedConnection<>(
		modelAdapter->rootsChanged.connect([this] { applyModelRoots(); }));
	applyModelRoots();
}

void TreeView::applyModelRoots()
{
	rootNodes = modelAdapter ? modelAdapter->roots()
							 : std::vector<std::shared_ptr<TreeNode>>();
	rebuildVisible();
}

int TreeView::addRoot(std::shared_ptr<TreeNode> node)
{
	modelRootsLink.disconnect();
	modelAdapter.reset();
	modelSource.reset();
	rootNodes.push_back(std::move(node));
	rebuildVisible();
	return int(rootNodes.size()) - 1;
}

void TreeView::clear()
{
	modelRootsLink.disconnect();
	modelAdapter.reset();
	modelSource.reset();
	rootNodes.clear();
	visibleRows.clear();
	parents.clear();
	selectedNodes.clear();
	clampView();
}

TreeNode* TreeView::nodeAt(int visibleIndex) const noexcept
{
	if (visibleIndex < 0 || visibleIndex >= int(visibleRows.size())) {
		return nullptr;
	}
	return visibleRows[std::size_t(visibleIndex)].node;
}

int TreeView::depthAt(int visibleIndex) const noexcept
{
	if (visibleIndex < 0 || visibleIndex >= int(visibleRows.size())) {
		return 0;
	}
	return visibleRows[std::size_t(visibleIndex)].depth;
}

int TreeView::rowOf(const TreeNode* node) const noexcept
{
	if (node == nullptr) {
		return -1;
	}
	for (std::size_t index = 0; index < visibleRows.size(); ++index) {
		if (visibleRows[index].node == node) {
			return int(index);
		}
	}
	return -1;
}

void TreeView::setCurrentNode(TreeNode* node)
{
	setCurrentIndex(rowOf(node), true);
}

bool TreeView::isExpanded(const TreeNode* node) const noexcept
{
	return node != nullptr && node->expanded;
}

TreeNode* TreeView::parentOf(const TreeNode* node) const noexcept
{
	const auto found = parents.find(node);
	if (found != parents.end()) {
		return found->second;
	}
	// A collapsed branch is not in the visible-row map; check states and moves still need its
	// parents, so walk the full forest when the cache cannot answer.
	std::function<TreeNode*(const std::vector<std::shared_ptr<TreeNode>>&, TreeNode*)> search =
		[&search, node](const std::vector<std::shared_ptr<TreeNode>>& list,
			TreeNode* parent) -> TreeNode* {
		for (const std::shared_ptr<TreeNode>& child : list) {
			if (!child) {
				continue;
			}
			if (child.get() == node) {
				return parent;
			}
			if (TreeNode* foundParent = search(child->children, child.get())) {
				return foundParent;
			}
		}
		return nullptr;
	};
	for (const std::shared_ptr<TreeNode>& root : rootNodes) {
		if (!root) {
			continue;
		}
		if (root.get() == node) {
			return nullptr;
		}
		if (TreeNode* parent = search(root->children, root.get())) {
			return parent;
		}
	}
	return nullptr;
}

void TreeView::visitNode(const std::shared_ptr<TreeNode>& node, int depth, TreeNode* parent)
{
	if (!node) {
		return;
	}
	parents[node.get()] = parent;
	visibleRows.push_back(VisibleRow { node.get(), depth });
	if (node->expanded) {
		for (const std::shared_ptr<TreeNode>& child : node->children) {
			visitNode(child, depth + 1, node.get());
		}
	}
}

void TreeView::rebuildVisible()
{
	// The visible row index is not stable across an expansion, so the *node* is what survives. The
	// base list is allowed to re-clamp its current row first; the row is then pointed back at the
	// node, or cleared when the node was inside a collapsed subtree.
	syncSelectedNodes();
	TreeNode* current = currentNode();
	rebuilding = true;
	parents.clear();
	visibleRows.clear();
	for (const std::shared_ptr<TreeNode>& root : rootNodes) {
		visitNode(root, 0, nullptr);
	}
	clampView();
	restoreSelectedNodes();
	if (current != nullptr) {
		const int row = rowOf(current);
		if (row >= 0 && isSelected(row)) {
			setCurrentIndex(row, false);
		} else {
			int selected = -1;
			for (int candidate = 0; candidate < int(visibleRows.size()); ++candidate) {
				if (isSelected(candidate)) {
					selected = candidate;
					break;
				}
			}
			if (selected >= 0) {
				setCurrentIndex(selected, false);
			} else if (row >= 0) {
				// Keep the cursor on the folded parent without selecting it.
				rebuilding = true;
				setCurrentIndex(row, false);
				clearSelection();
				rebuilding = false;
			}
		}
	}
	rebuilding = false;
}

void TreeView::syncSelectedNodes()
{
	for (int row = 0; row < int(visibleRows.size()); ++row) {
		const TreeNode* node = visibleRows[std::size_t(row)].node;
		if (node == nullptr) {
			continue;
		}
		if (isSelected(row)) {
			selectedNodes.insert(node);
		} else {
			selectedNodes.erase(node);
		}
	}
}

void TreeView::restoreSelectedNodes()
{
	// A collapsed parent may have been selected for the cursor; only the persistent nodes survive
	// the rebuild as *selection*.
	for (int row = 0; row < int(visibleRows.size()); ++row) {
		const TreeNode* node = visibleRows[std::size_t(row)].node;
		if (node != nullptr && isSelected(row) && selectedNodes.count(node) == 0) {
			setSelected(row, false);
		}
	}
	for (int row = 0; row < int(visibleRows.size()); ++row) {
		const TreeNode* node = visibleRows[std::size_t(row)].node;
		if (node != nullptr && selectedNodes.count(node) != 0 && !isSelected(row)) {
			setSelected(row, true);
		}
	}
}

void TreeView::setExpanded(TreeNode* node, bool expanded)
{
	if (node == nullptr || node->expanded == expanded) {
		return;
	}
	if (expanded) {
		// The first open is what asks a lazy node for its children; a provider that returns none
		// leaves a leaf and the expansion is refused rather than showing an empty branch.
		node->loadChildren();
		if (!node->hasChildren()) {
			node->expanded = false;
			return;
		}
	} else if (!node->hasChildren()) {
		return;
	}
	TreeNode* current = currentNode();
	node->expanded = expanded;
	rebuildVisible();
	if (!expanded && current != nullptr && rowOf(current) < 0) {
		// Select the folded node for the cursor, but keep the hidden node in the persistent set so
		// reopening can restore it. The selection signal is held off while the parent is selected.
		rebuilding = true;
		setCurrentIndex(rowOf(node), true);
		// The cursor may sit on the folded parent, but the *selection* stays with the hidden node
		// so that reopening restores it rather than turning the parent into a second selected row.
		clearSelection();
		rebuilding = false;
	}
	expansionChanged(this, node, expanded);
}

CheckState TreeView::nodeCheckState(const TreeNode* node) const noexcept
{
	return node != nullptr ? node->checkState : CheckState::Unchecked;
}

void TreeView::setNodeCheckState(TreeNode* node, CheckState state, bool recursive)
{
	if (node == nullptr) {
		return;
	}
	if (node->checkState != state) {
		node->checkState = state;
		checkStateChanged(this, node, state);
	}
	if (recursive && state != CheckState::Indeterminate) {
		for (const std::shared_ptr<TreeNode>& child : node->children) {
			setNodeCheckState(child.get(), state, true);
		}
	}
	updateParentCheckStates(node);
}

void TreeView::updateParentCheckStates(TreeNode* node)
{
	TreeNode* parent = parentOf(node);
	if (parent == nullptr || parent->children.empty()) {
		return;
	}
	bool anyChecked = false;
	bool allChecked = true;
	bool anyIndeterminate = false;
	for (const std::shared_ptr<TreeNode>& child : parent->children) {
		anyChecked = anyChecked || child->checkState == CheckState::Checked;
		allChecked = allChecked && child->checkState == CheckState::Checked;
		anyIndeterminate = anyIndeterminate || child->checkState == CheckState::Indeterminate;
	}
	const CheckState state = allChecked ? CheckState::Checked
		: (anyChecked || anyIndeterminate ? CheckState::Indeterminate : CheckState::Unchecked);
	if (parent->checkState != state) {
		parent->checkState = state;
		checkStateChanged(this, parent, state);
		updateParentCheckStates(parent);
	}
}

std::vector<TreeNode*> TreeView::checkedNodes() const
{
	std::vector<TreeNode*> result;
	std::function<void(const std::shared_ptr<TreeNode>&)> visit =
		[&result, &visit](const std::shared_ptr<TreeNode>& node) {
			if (!node) {
				return;
			}
			if (node->checkState == CheckState::Checked) {
				result.push_back(node.get());
			}
			for (const std::shared_ptr<TreeNode>& child : node->children) {
				visit(child);
			}
		};
	for (const std::shared_ptr<TreeNode>& root : rootNodes) {
		visit(root);
	}
	return result;
}

Gfx::PixelRect TreeView::checkBoxRect(int visibleRow) const
{
	Gfx::PixelRect rect;
	if (visibleRow < 0 || visibleRow >= int(visibleRows.size())) {
		return rect;
	}
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	rowRect(visibleRow, topLeft, bottomRight);
	const float size = std::max(treeStyle_.checkBoxSize, 1.0f);
	const float x = topLeft.x + listBoxStyle().textPadding
		+ float(visibleRows[std::size_t(visibleRow)].depth) * std::max(treeStyle_.indent, 0.0f);
	rect.x = x;
	rect.y = topLeft.y + std::max((bottomRight.y - topLeft.y - size) * 0.5f, 0.0f);
	rect.width = size;
	rect.height = size;
	return rect;
}

bool TreeView::isDescendant(const TreeNode* root, const TreeNode* candidate)
{
	if (root == nullptr || candidate == nullptr) {
		return false;
	}
	if (root == candidate) {
		return true;
	}
	for (const std::shared_ptr<TreeNode>& child : root->children) {
		if (isDescendant(child.get(), candidate)) {
			return true;
		}
	}
	return false;
}

std::shared_ptr<TreeNode> TreeView::findNode(const TreeNode* node) const
{
	if (node == nullptr) {
		return nullptr;
	}
	std::function<std::shared_ptr<TreeNode>(const std::vector<std::shared_ptr<TreeNode>>&)>
		search = [&search, node](const std::vector<std::shared_ptr<TreeNode>>& list)
		-> std::shared_ptr<TreeNode> {
		for (const std::shared_ptr<TreeNode>& candidate : list) {
			if (!candidate) {
				continue;
			}
			if (candidate.get() == node) {
				return candidate;
			}
			if (std::shared_ptr<TreeNode> found = search(candidate->children)) {
				return found;
			}
		}
		return nullptr;
	};
	return search(rootNodes);
}

std::shared_ptr<TreeNode> TreeView::detachNode(TreeNode* node)
{
	if (node == nullptr) {
		return nullptr;
	}
	for (auto root = rootNodes.begin(); root != rootNodes.end(); ++root) {
		if (root->get() == node) {
			std::shared_ptr<TreeNode> detached = *root;
			rootNodes.erase(root);
			return detached;
		}
	}
	for (const std::shared_ptr<TreeNode>& root : rootNodes) {
		std::function<std::shared_ptr<TreeNode>(TreeNode*)> remove =
			[&remove, node](TreeNode* parent) -> std::shared_ptr<TreeNode> {
				if (parent == nullptr) {
					return nullptr;
				}
				for (auto child = parent->children.begin(); child != parent->children.end(); ++child) {
					if (child->get() == node) {
						std::shared_ptr<TreeNode> detached = *child;
						parent->children.erase(child);
						return detached;
					}
					if (std::shared_ptr<TreeNode> found = remove(child->get())) {
						return found;
					}
				}
				return nullptr;
			};
		if (std::shared_ptr<TreeNode> found = remove(root.get())) {
			return found;
		}
	}
	return nullptr;
}

void TreeView::beginDrag(TreeNode* node)
{
	if (!dragDropEnabled || node == nullptr) {
		return;
	}
	dragSourceNode = node;
	dragTargetNode = nullptr;
	dragCandidate = nullptr;
	itemDragStarted(this, node);
}

bool TreeView::updateDrag(TreeNode* target, TreeDropPosition position)
{
	if (dragSourceNode == nullptr || target == nullptr || target == dragSourceNode
		|| isDescendant(dragSourceNode, target)) {
		return false;
	}
	dragTargetNode = target;
	dragDropPosition = position;
	return true;
}

bool TreeView::drop()
{
	if (dragSourceNode == nullptr || dragTargetNode == nullptr) {
		cancelDrag();
		return false;
	}
	TreeNode* source = dragSourceNode;
	TreeNode* target = dragTargetNode;
	const TreeDropPosition position = dragDropPosition;
	const bool moved = moveNode(source, target, position);
	if (moved) {
		itemDropped(this, source, target, position);
	}
	cancelDrag();
	return moved;
}

void TreeView::cancelDrag()
{
	dragSourceNode = nullptr;
	dragTargetNode = nullptr;
	dragCandidate = nullptr;
}

bool TreeView::moveNode(TreeNode* source, TreeNode* target, TreeDropPosition position)
{
	if (source == nullptr || target == nullptr || source == target
		|| isDescendant(source, target)) {
		return false;
	}
	TreeNode* targetParent = parentOf(target);
	std::shared_ptr<TreeNode> moving = detachNode(source);
	if (!moving) {
		return false;
	}
	if (position == TreeDropPosition::On) {
		target->children.push_back(moving);
		target->expanded = true;
	} else {
		std::vector<std::shared_ptr<TreeNode>>& siblings =
			targetParent != nullptr ? targetParent->children : rootNodes;
		const auto found = std::find_if(siblings.begin(), siblings.end(),
			[target](const std::shared_ptr<TreeNode>& candidate) {
				return candidate.get() == target;
			});
		if (found == siblings.end()) {
			return false;
		}
		const auto at = position == TreeDropPosition::Before ? found : std::next(found);
		siblings.insert(at, moving);
	}
	rebuildVisible();
	return true;
}

bool TreeView::typeAhead(std::string_view text)
{
	if (text.empty()) {
		return false;
	}
	typeBuffer.append(text);
	const auto matches = [this](const std::string& prefix) -> TreeNode* {
		if (prefix.empty()) {
			return nullptr;
		}
		for (const VisibleRow& row : visibleRows) {
			if (row.node != nullptr && startsWithIgnoreCase(row.node->text, prefix)) {
				return row.node;
			}
		}
		return nullptr;
	};
	if (TreeNode* found = matches(typeBuffer)) {
		setCurrentNode(found);
		return true;
	}
	if (typeBuffer.size() > 1) {
		typeBuffer = typeBuffer.substr(typeBuffer.size() - 1);
		if (TreeNode* found = matches(typeBuffer)) {
			setCurrentNode(found);
			return true;
		}
	}
	return false;
}

void TreeView::clearTypeAhead()
{
	typeBuffer.clear();
}

void TreeView::expand(int visibleIndex)
{
	setExpanded(nodeAt(visibleIndex), true);
}

void TreeView::collapse(int visibleIndex)
{
	setExpanded(nodeAt(visibleIndex), false);
}

void TreeView::toggle(int visibleIndex)
{
	TreeNode* node = nodeAt(visibleIndex);
	if (node != nullptr) {
		setExpanded(node, !node->expanded);
	}
}

Gfx::PixelRect TreeView::expanderRect(int visibleIndex) const
{
	Gfx::PixelRect rect;
	if (visibleIndex < 0 || visibleIndex >= int(visibleRows.size())) {
		return rect;
	}
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	rowRect(visibleIndex, topLeft, bottomRight);
	const float size = std::max(treeStyle_.expanderSize, 1.0f);
	float x = topLeft.x + listBoxStyle().textPadding
		+ float(visibleRows[std::size_t(visibleIndex)].depth) * std::max(treeStyle_.indent, 0.0f);
	if (checkBoxesEnabled) {
		x += std::max(treeStyle_.checkBoxSize, 1.0f) + std::max(treeStyle_.checkBoxGap, 0.0f);
	}
	const float y = topLeft.y + std::max((bottomRight.y - topLeft.y - size) * 0.5f, 0.0f);
	rect.x = x;
	rect.y = y;
	rect.width = size;
	rect.height = size;
	return rect;
}

int TreeView::rowCount() const
{
	return int(visibleRows.size());
}

const std::string& TreeView::rowText(int index) const
{
	const TreeNode* node = nodeAt(index);
	return node != nullptr ? node->text : emptyText();
}

bool TreeView::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	if (button == 0 && clicks >= 2 && labelEditable) {
		const int row = indexAt(offset);
		if (row >= 0 && row == currentIndex() && nodeAt(row) != nullptr) {
			beginLabelEdit();
			return true;
		}
	}
	if (state == 0 && dragSourceNode != nullptr) {
		const bool moved = drop();
		suppressRelease = moved || true;
		return true;
	}
	if (state == 0 && suppressRelease) {
		// The press toggled a node; the release that completes that gesture must not also activate
		// the row (the list's release rule is "on the current row", which it still is).
		suppressRelease = false;
		return true;
	}
	const int row = indexAt(offset);
	TreeNode* node = nodeAt(row);
	if (state != 0) {
		suppressRelease = false;
		const glm::fvec2 point = topLeft() + offset;
		if (checkBoxesEnabled && row >= 0 && rectContains(checkBoxRect(row), point)) {
			setNodeCheckState(node, node != nullptr && node->checkState == CheckState::Checked
				? CheckState::Unchecked : CheckState::Checked);
			suppressRelease = true;
			return true;
		}
		if (node != nullptr && node->hasChildren()) {
			if (rectContains(expanderRect(row), point) || clicks >= 2) {
				toggle(row);
				suppressRelease = true;
				return true;
			}
		}
		if (dragDropEnabled && node != nullptr) {
			dragCandidate = node;
		}
	}
	return ListBox::onClick(offset, button, state, clicks);
}

void TreeView::onPointerMove(const glm::fvec2& offset)
{
	ListBox::onPointerMove(offset);
	if (!dragDropEnabled || !getFlag(WidgetStateFlag::Clicked)) {
		return;
	}
	const int row = indexAt(offset);
	TreeNode* node = nodeAt(row);
	if (dragSourceNode == nullptr && dragCandidate != nullptr && node != nullptr
		&& node != dragCandidate) {
		beginDrag(dragCandidate);
	}
	if (dragSourceNode != nullptr && node != nullptr) {
		glm::fvec2 topLeft;
		glm::fvec2 bottomRight;
		rowRect(row, topLeft, bottomRight);
		const float y = topLeft.y + offset.y;
		const float third = (bottomRight.y - topLeft.y) / 3.0f;
		const TreeDropPosition position = y < topLeft.y + third ? TreeDropPosition::Before
			: (y > bottomRight.y - third ? TreeDropPosition::After : TreeDropPosition::On);
		updateDrag(node, position);
	}
}

bool TreeView::keyPress(const KeyEvent& event)
{
	if (!event.pressed) {
		return ListBox::keyPress(event);
	}
	if (labelEdit.editing) {
		switch (labelEdit.key(event)) {
		case LabelEditState::Result::Commit:
			commitLabelEdit();
			return true;
		case LabelEditState::Result::Cancel:
			cancelLabelEdit();
			return true;
		default:
			return true;
		}
	}
	TreeNode* node = currentNode();
	if (event.code == KeyCode::Escape) {
		clearTypeAhead();
		return ListBox::keyPress(event);
	}
	if (event.code == KeyCode::Space && checkBoxesEnabled && node != nullptr) {
		setNodeCheckState(node, node->checkState == CheckState::Checked
			? CheckState::Unchecked : CheckState::Checked);
		return true;
	}
	if (event.code == KeyCode::Enter && labelEditable && node != nullptr) {
		return beginLabelEdit();
	}
	if (event.character >= 32 && !hasModifier(event.modifiers, KeyModifier::Control)
		&& !hasModifier(event.modifiers, KeyModifier::Alt)) {
		std::string utf8;
		if (event.character < 0x80) {
			utf8.push_back(char(event.character));
		} else {
			// The tree's typeahead stores UTF-8; reuse the editor's codec rather than guess bytes.
			utf8 = Lotte::Text::encodeUtf8(std::u32string(1, event.character));
		}
		if (typeAhead(utf8)) {
			return true;
		}
	}
	if (event.code == KeyCode::Right) {
		if (node == nullptr || !node->hasChildren()) {
			return false;
		}
		if (!node->expanded) {
			setExpanded(node, true);
		} else if (!node->children.empty()) {
			setCurrentIndex(rowOf(node->children.front().get()), true);
		}
		return true;
	}
	if (event.code == KeyCode::Left) {
		if (node == nullptr) {
			return false;
		}
		if (node->hasChildren() && node->expanded) {
			setExpanded(node, false);
		} else if (TreeNode* parent = parentOf(node)) {
			setCurrentNode(parent);
		} else {
			return false;
		}
		return true;
	}
	return ListBox::keyPress(event);
}

bool TreeView::beginLabelEdit()
{
	if (!labelEditable)
		return false;
	TreeNode* node = currentNode();
	if (node == nullptr || currentIndex() < 0)
		return false;
	return labelEdit.begin(currentIndex(), node->text);
}

bool TreeView::commitLabelEdit()
{
	if (!labelEdit.editing)
		return false;
	const int row = labelEdit.row;
	const std::string text = labelEdit.buffer;
	TreeNode* node = nodeAt(row);
	labelEdit.cancel();
	if (node == nullptr)
		return false;
	node->text = text;
	labelEdited(row);
	return true;
}

void TreeView::cancelLabelEdit()
{
	labelEdit.cancel();
}

void TreeView::paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
							   const glm::fvec2& bottomRight, bool selected, bool hovered,
							   const Lotte::Text::TextAttributes& attributes)
{
	(void)selected;
	if (index < 0 || index >= int(visibleRows.size())) {
		return;
	}
	const VisibleRow& row = visibleRows[std::size_t(index)];
	TreeNode* node = row.node;
	if (node == nullptr) {
		return;
	}
	const ListBoxStyle& listStyle = listBoxStyle();
	const float minimumY = std::max(topLeft.y, this->topLeft().y);
	const float maximumY = std::min(bottomRight.y, this->bottomRight().y);
	const float size = std::max(treeStyle_.expanderSize, 1.0f);
	float gutterX = topLeft.x + listStyle.textPadding
		+ float(row.depth) * std::max(treeStyle_.indent, 0.0f);
	if (checkBoxesEnabled) {
		const Gfx::PixelRect box = checkBoxRect(index);
		const glm::fvec2 boxMin(box.x, box.y);
		const glm::fvec2 boxMax(box.x + box.width, box.y + box.height);
		ColouredQuad fill;
		fill.topLeft = boxMin;
		fill.bottomRight = boxMax;
		fill.colour = treeStyle_.checkBox;
		renderer.render(fill);
		const auto edge = [&renderer, this](const glm::fvec2& from, const glm::fvec2& to) {
			ColouredLine line;
			line.position[0] = from;
			line.position[1] = to;
			line.thickness = 1.0f;
			line.colour = treeStyle_.checkBorder;
			renderer.render(line);
		};
		edge(boxMin, glm::fvec2(boxMax.x, boxMin.y));
		edge(glm::fvec2(boxMin.x, boxMax.y), boxMax);
		edge(boxMin, glm::fvec2(boxMin.x, boxMax.y));
		edge(glm::fvec2(boxMax.x, boxMin.y), boxMax);
		if (node->checkState == CheckState::Checked) {
			ColouredLine first;
			first.position[0] = glm::fvec2(boxMin.x + box.width * 0.20f,
				boxMin.y + box.height * 0.52f);
			first.position[1] = glm::fvec2(boxMin.x + box.width * 0.44f,
				boxMin.y + box.height * 0.76f);
			first.thickness = 2.0f;
			first.colour = treeStyle_.checkMark;
			renderer.render(first);
			ColouredLine second;
			second.position[0] = first.position[1];
			second.position[1] = glm::fvec2(boxMin.x + box.width * 0.82f,
				boxMin.y + box.height * 0.26f);
			second.thickness = 2.0f;
			second.colour = treeStyle_.checkMark;
			renderer.render(second);
		} else if (node->checkState == CheckState::Indeterminate) {
			ColouredLine dash;
			dash.position[0] = glm::fvec2(boxMin.x + box.width * 0.22f,
				boxMin.y + box.height * 0.50f);
			dash.position[1] = glm::fvec2(boxMin.x + box.width * 0.78f,
				boxMin.y + box.height * 0.50f);
			dash.thickness = 2.0f;
			dash.colour = treeStyle_.checkMark;
			renderer.render(dash);
		}
		gutterX = boxMax.x + std::max(treeStyle_.checkBoxGap, 0.0f);
	}
	const float expanderX = gutterX;
	const float expanderY = topLeft.y + std::max((bottomRight.y - topLeft.y - size) * 0.5f, 0.0f);

	if (node->hasChildren()) {
		ColouredTriangle triangle;
		if (node->expanded) {
			// Down: the children below it are open.
			triangle.position[0] = glm::fvec2(expanderX, expanderY);
			triangle.position[1] = glm::fvec2(expanderX + size, expanderY);
			triangle.position[2] = glm::fvec2(expanderX + size * 0.5f, expanderY + size);
		} else {
			// Right: the children are folded away.
			triangle.position[0] = glm::fvec2(expanderX, expanderY);
			triangle.position[1] = glm::fvec2(expanderX, expanderY + size);
			triangle.position[2] = glm::fvec2(expanderX + size, expanderY + size * 0.5f);
		}
		triangle.colour = treeStyle_.expander;
		renderer.render(triangle);
	}

	// The gutter is reserved on every row, so a leaf's caption lines up with an expandable sibling.
	float x = expanderX + size + std::max(treeStyle_.expanderGap, 0.0f);
	if (node->icon.visible()) {
		const float height = std::min(node->icon.size.y,
			std::max(bottomRight.y - topLeft.y, 1.0f));
		const float width = node->icon.size.x * (height / node->icon.size.y);
		const float iconTop = topLeft.y + (bottomRight.y - topLeft.y - height) * 0.5f;
		ColouredTexturedQuad quad;
		quad.topLeft = glm::fvec2(x, iconTop);
		quad.bottomRight = glm::fvec2(x + width, iconTop + height);
		quad.uv[0] = node->icon.coordinates.first;
		quad.uv[1] = node->icon.coordinates.second;
		quad.binding = node->icon.binding;
		quad.colour = glm::fvec4(1.0f);
		renderer.render(quad);
		x += width + std::max(listStyle.rowIconGap, 0.0f);
	}

	const TextPainter& painter = rowPainter();
	const bool editingThisRow = labelEdit.activeFor(index);
	const std::string& caption = editingThisRow ? labelEdit.buffer : node->text;
	if (!painter || caption.empty()) {
		return;
	}
	TextBlock block;
	block.text = caption;
	block.attributes = attributes;
	if (editingThisRow)
		block.attributes.underline = true;
	if (hovered) {
		block.attributes.colour = listStyle.itemTextHover;
		block.attributes.underline = true;
	}
	block.topLeft = glm::fvec2(x, minimumY);
	block.bottomRight = glm::fvec2(std::max(bottomRight.x - listStyle.textPadding, x), maximumY);
	block.align = LabelAlign::Left;
	painter(block, renderer);
}

AccessibleRole TreeView::accessibleRole() const noexcept
{
	return AccessibleRole::Tree;
}

AccessibleRole TreeView::accessibleItemRole() const noexcept
{
	return AccessibleRole::TreeItem;
}

AccessibleStates TreeView::accessibleItemStates(int index) const
{
	AccessibleStates states = ListBox::accessibleItemStates(index);
	const TreeNode* node = nodeAt(index);
	if (node != nullptr && node->hasChildren()) {
		states |= node->expanded ? AccessibleStateFlag::Expanded : AccessibleStateFlag::Collapsed;
	}
	return states;
}

} // namespace Gui
} // namespace Lotte

