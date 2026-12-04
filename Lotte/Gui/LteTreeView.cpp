#include "LteTreeView.hpp"
#include <algorithm>
#include <utility>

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
}

void TreeView::setRoots(std::vector<std::shared_ptr<TreeNode>> roots)
{
	rootNodes = std::move(roots);
	rebuildVisible();
}

int TreeView::addRoot(std::shared_ptr<TreeNode> node)
{
	rootNodes.push_back(std::move(node));
	rebuildVisible();
	return int(rootNodes.size()) - 1;
}

void TreeView::clear()
{
	rootNodes.clear();
	visibleRows.clear();
	parents.clear();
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
	return found == parents.end() ? nullptr : found->second;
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
	TreeNode* current = currentNode();
	parents.clear();
	visibleRows.clear();
	for (const std::shared_ptr<TreeNode>& root : rootNodes) {
		visitNode(root, 0, nullptr);
	}
	clampView();
	if (current != nullptr) {
		const int row = rowOf(current);
		setCurrentIndex(row, false);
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
		// The selected node disappeared with its subtree: select the node the user collapsed, the
		// same place its focus went.
		setCurrentIndex(rowOf(node), true);
	}
	expansionChanged(this, node, expanded);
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
	const float x = topLeft.x + listBoxStyle().textPadding
		+ float(visibleRows[std::size_t(visibleIndex)].depth) * std::max(treeStyle_.indent, 0.0f);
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
		if (node != nullptr && node->hasChildren()) {
			const glm::fvec2 point = topLeft() + offset;
			if (rectContains(expanderRect(row), point) || clicks >= 2) {
				toggle(row);
				suppressRelease = true;
				return true;
			}
		}
	}
	return ListBox::onClick(offset, button, state, clicks);
}

bool TreeView::keyPress(const KeyEvent& event)
{
	if (!event.pressed) {
		return ListBox::keyPress(event);
	}
	TreeNode* node = currentNode();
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
	const float expanderX = topLeft.x + listStyle.textPadding
		+ float(row.depth) * std::max(treeStyle_.indent, 0.0f);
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
	if (!painter || node->text.empty()) {
		return;
	}
	TextBlock block;
	block.text = node->text;
	block.attributes = attributes;
	if (hovered) {
		block.attributes.colour = listStyle.itemTextHover;
		block.attributes.underline = true;
	}
	block.topLeft = glm::fvec2(x, minimumY);
	block.bottomRight = glm::fvec2(std::max(bottomRight.x - listStyle.textPadding, x), maximumY);
	block.align = LabelAlign::Left;
	painter(block, renderer);
}

} // namespace Gui
} // namespace Lotte

