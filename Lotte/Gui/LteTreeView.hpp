#ifndef LTETREEVIEW_HPP
#define LTETREEVIEW_HPP
/**
 * @file LteTreeView.hpp
 * @brief A list whose rows are the expanded nodes of a hierarchy.
 *
 * A tree is not a second row engine. Scrolling, the current row, selection, keyboard movement, the
 * scroll indicator and the body art are all `ListBox`; what changes is *which rows exist*. The view
 * flattens the nodes whose ancestors are expanded into a vector of `(node, depth)` and answers the
 * list's `rowCount()`/`rowText()` from it. Expanding a node rebuilds the vector and keeps the
 * current *node* selected, which is the difference between a tree and a list that happened to grow.
 *
 * @section lte_treeview_model The model
 *
 * A @ref Lotte::Gui::TreeNode is a caption, an optional icon, an expanded flag and children. The
 * view owns root nodes (shared, so a caller can keep a node too) and the expansion state lives on
 * the node, not in a side table. A node without children is a leaf; an expanded flag on a leaf is
 * harmless. Rows are visible when every ancestor is expanded; the view never walks a collapsed
 * subtree when it paints, because it only flattened the visible ones.
 *
 * @section lte_treeview_input Input
 *
 * The list's Up/Down/Home/End/PageUp/PageDown, click, drag and wheel are inherited unchanged, so a
 * tree scrolls and selects exactly like the list under it. The tree adds the two horizontal keys:
 * Right expands the current node (or steps into its first child when it is already open), Left
 * collapses it (or steps to its parent when it is already closed). A press on the little triangle
 * toggles without selecting; a double click on a row with children toggles the row. Enter and a
 * release on the selected row still emit `activated`, which is the host's "open this item" event.
 *
 * @section lte_treeview_geometry Geometry
 *
 * `treeStyle.indent` is the depth step in pixels, `expanderSize` the triangle's box, and
 * `expanderGap` the air between it and the caption; the icon (a @ref Lotte::Gui::ListRowIcon) sits
 * between the expander and the caption. The gutter is reserved on every row - a leaf's caption
 * lines up with its siblings' - and the whole row is still the list's row, so the highlight bar and
 * hit testing need no tree-specific copy.
 *
 * @section lte_treeview_deferred Deferred
 *
 * - Lazy children (a provider called when a node is first expanded); the model is eager today.
 * - Drag-and-drop, check boxes and multi-select that survives a collapse; the list's selection set
 *   is rebuilt by visible row, so a collapsed range is not preserved.
 * - Type-ahead and a per-node context menu; both are host policies over `nodeAt()`.
 *
 * @section lte_treeview_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | scrolling, row rects, selection, keys | `ListBox` | a second row engine |
 * | the body, highlight and text role | `ThemeElement::TableView` via `ListBox` | a tree theme element |
 * | row icons | `ListRowIcon` | a second image descriptor |
 * | the triangle | `ColouredTriangle` | a glyph texture |
 * | expanded state | `TreeNode::expanded` | a side table of indices |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/LteListBox.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief One node of a @ref Lotte::Gui::TreeView.
 *
 * The children are shared pointers, so a host may keep a node and expand or inspect it later. The
 * view never stores an index on the node: a visible row's index changes when an ancestor expands,
 * and the node is the stable identity.
 */
struct TreeNode {
	/** @brief Supplies children the first time an expandable node is opened. */
	using ChildLoader = std::function<std::vector<std::shared_ptr<TreeNode>>()>;

	/** @brief Caption shown on the row, UTF-8. */
	std::string text;
	/** @brief Whether the children are currently unfolded. */
	bool expanded = false;
	/** @brief Optional image drawn between the expander and the caption. */
	ListRowIcon icon;
	/** @brief Child nodes, in display order. */
	std::vector<std::shared_ptr<TreeNode>> children;
	/** @brief Called once when the node is first expanded, unless it already has children. */
	ChildLoader childLoader;
	/** @brief True once @ref childLoader has run (or the node never had one). */
	bool childrenLoaded = false;

	/** @brief True when the node has children or still has a loader that could supply them. */
	bool hasChildren() const noexcept
	{
		return !children.empty() || (childLoader && !childrenLoaded);
	}

	/**
	 * @brief Runs @ref childLoader once, if it is still pending.
	 * @return True when the loader ran and the node's children were replaced.
	 */
	bool loadChildren()
	{
		if (childrenLoaded || !childLoader) {
			return false;
		}
		childrenLoaded = true;
		children = childLoader ? childLoader() : std::vector<std::shared_ptr<TreeNode>>();
		childLoader = nullptr;
		return true;
	}
	/**
	 * @brief Creates a node with a caption.
	 * @param caption Visible row text.
	 */
	static std::shared_ptr<TreeNode> make(std::string caption)
	{
		auto node = std::make_shared<TreeNode>();
		node->text = std::move(caption);
		return node;
	}
};

/** @brief The geometry and the expander colour a tree falls back to. */
struct TreeViewStyle {
	/** @brief Pixels one depth level indents the row content. */
	float indent = 18.0f;
	/** @brief Width and height of the expander triangle's box, in pixels. */
	float expanderSize = 9.0f;
	/** @brief Air between the expander box and the icon or caption, in pixels. */
	float expanderGap = 4.0f;
	/** @brief Expander triangle colour. */
	glm::fvec4 expander { 0.82f, 0.85f, 0.92f, 1.0f };
};

/**
 * @brief A hierarchical list with expandable rows.
 *
 * The class is a `ListBox` with a different row source and one overridden row painter. Everything a
 * host already knows about a list - `currentIndex()`, `setCurrentIndex()`, `selectionMode`,
 * `currentChanged`, `selectionChanged`, `activated`, `visibleCount()`, `topIndex()`, `rowRect()`,
 * `indexAt()` - keeps its meaning, with indices into the *visible* rows.
 */
class MH_LOTTE_API TreeView : public ListBox
{
public:
	/** @brief Creates an empty tree with no roots. */
	TreeView();

	/// @name Nodes
	///@{
	/** @brief Replaces the roots; the current node is kept if it is still visible. */
	void setRoots(std::vector<std::shared_ptr<TreeNode>> roots);
	/** @brief The root nodes, in display order. */
	const std::vector<std::shared_ptr<TreeNode>>& roots() const noexcept { return rootNodes; }
	/** @brief Appends a root and returns its index in @ref roots. */
	int addRoot(std::shared_ptr<TreeNode> node);
	/** @brief Removes every root and every visible row. */
	void clear();
	/** @brief Number of visible rows (leaves and expanded nodes). */
	std::size_t visibleNodeCount() const noexcept { return visibleRows.size(); }
	/** @brief The node at a visible row, or null. */
	TreeNode* nodeAt(int visibleIndex) const noexcept;
	/** @brief The depth of a visible row; a root is zero. */
	int depthAt(int visibleIndex) const noexcept;
	/** @brief The visible row of @p node, or `-1` when it is hidden. */
	int rowOf(const TreeNode* node) const noexcept;
	/** @brief The node of the current row, or null. */
	TreeNode* currentNode() const noexcept { return nodeAt(currentIndex()); }
	/** @brief Selects @p node (scrolling it into view); a hidden node clears the selection. */
	void setCurrentNode(TreeNode* node);
	///@}

	/// @name Expansion
	///@{
	/** @brief Whether @p node's children are unfolded. */
	bool isExpanded(const TreeNode* node) const noexcept;
	/** @brief Expands or collapses @p node and rebuilds the visible rows. */
	void setExpanded(TreeNode* node, bool expanded);
	/** @brief Expands the node of a visible row. */
	void expand(int visibleIndex);
	/** @brief Collapses the node of a visible row. */
	void collapse(int visibleIndex);
	/** @brief Toggles the node of a visible row. */
	void toggle(int visibleIndex);
	/** @brief The expander triangle's box for a visible row, in top-left pixels. */
	Gfx::PixelRect expanderRect(int visibleIndex) const;
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback geometry and expander colour. */
	const TreeViewStyle& treeStyle() const noexcept { return treeStyle_; }
	/** @brief Replaces the fallback geometry and expander colour. */
	void setTreeViewStyle(const TreeViewStyle& value) noexcept { treeStyle_ = value; }
	///@}

	/// @name Widget
	///@{
	/** @brief A press on the expander toggles; every other press is the list's. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Right expands or enters, Left collapses or backs to the parent. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws the indent, the expander, the icon and the caption for one row. */
	void paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
						 const glm::fvec2& bottomRight, bool selected, bool hovered,
						 const Lotte::Text::TextAttributes& attributes) override;
	///@}

	/** @brief Emitted with the node and its new expansion state. */
	Elv::Util::Signal<TreeView*, TreeNode*, bool> expansionChanged;

protected:
	/** @brief Number of visible rows. */
	int rowCount() const override;
	/** @brief The caption of a visible row. */
	const std::string& rowText(int index) const override;

private:
	/** @brief One flattened row: the node and its depth. */
	struct VisibleRow {
		TreeNode* node = nullptr;
		int depth = 0;
	};
	/** @brief Rebuilds @ref visibleRows and the parent map, then keeps the current node. */
	void rebuildVisible();
	/** @brief The parent of @p node, or null for a root or an unknown node. */
	TreeNode* parentOf(const TreeNode* node) const noexcept;
	/** @brief Walks @p node and its children, recording parents and visible rows. */
	void visitNode(const std::shared_ptr<TreeNode>& node, int depth, TreeNode* parent);

	/** @brief Root nodes, in display order. */
	std::vector<std::shared_ptr<TreeNode>> rootNodes;
	/** @brief Flattened visible rows. */
	std::vector<VisibleRow> visibleRows;
	/** @brief Parent of every node in the forest, for the Left key. */
	std::unordered_map<const TreeNode*, TreeNode*> parents;
	/** @brief Fallback geometry and expander colour. */
	TreeViewStyle treeStyle_;
	/** @brief True after a press that toggled a node, so its release is not an activation. */
	bool suppressRelease = false;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETREEVIEW_HPP

