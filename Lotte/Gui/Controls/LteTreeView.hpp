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
#include <Lotte/Gui/Controls/LteCheckState.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Core/LteLabelEdit.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Lotte {
namespace Gui {

class AbstractItemModel;
class TreeModelAdapter;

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
	/** @brief Three-state check mark; only drawn when the view enables check boxes. */
	CheckState checkState = CheckState::Unchecked;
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
	/** @brief Check-box side in pixels. */
	float checkBoxSize = 14.0f;
	/** @brief Air between the check box and the expander. */
	float checkBoxGap = 5.0f;
	/** @brief Check-box fill. */
	glm::fvec4 checkBox { 0.10f, 0.12f, 0.16f, 1.0f };
	/** @brief Check-box border. */
	glm::fvec4 checkBorder { 0.72f, 0.68f, 0.50f, 1.0f };
	/** @brief Tick/dash colour. */
	glm::fvec4 checkMark { 0.92f, 0.90f, 0.72f, 1.0f };
};

/** @brief Where a dragged node lands relative to the target. */
enum class TreeDropPosition : std::uint8_t {
	On,      /**< Become the target's last child. */
	Before,  /**< Become the target's previous sibling. */
	After    /**< Become the target's next sibling. */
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
	/**
	 * @brief Replaces the tree with a lazy view of a hierarchical item model.
	 *
	 * The adapter makes a `TreeNode` per model row and loads a node's children on first expansion;
	 * the tree's own flattening, selection, expander and drag code are unchanged. Installing a model
	 * disconnects any manual roots, and calling @ref setRoots() or @ref clear() detaches it again.
	 */
	void setModel(std::shared_ptr<AbstractItemModel> value) override;
	/** @brief The installed model, or null when the tree owns its roots. */
	const std::shared_ptr<AbstractItemModel>& model() const noexcept { return modelSource; }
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

	/// @name Checks
	///@{
	/** @brief Turns the check column on or off. */
	void setCheckBoxes(bool enabled) noexcept { checkBoxesEnabled = enabled; }
	/** @brief True when rows draw a check box. */
	bool checkBoxes() const noexcept { return checkBoxesEnabled; }
	/** @brief The check rectangle of a visible row, in window pixels. */
	Gfx::PixelRect checkBoxRect(int visibleRow) const;
	/** @brief Sets a node's check state, optionally through its descendants and up its parents. */
	void setNodeCheckState(TreeNode* node, CheckState state, bool recursive = true);
	/** @brief A node's check state, or @ref CheckState::Unchecked for null. */
	CheckState nodeCheckState(const TreeNode* node) const noexcept;
	/** @brief Every checked node in the forest, depth-first. */
	std::vector<TreeNode*> checkedNodes() const;
	///@}

	/// @name Drag and drop
	///@{
	/** @brief Enables the pointer-driven drag gesture. */
	void setDragDropEnabled(bool enabled) noexcept { dragDropEnabled = enabled; }
	/** @brief True when pointer motion can start a drag. */
	bool dragDropEnabledValue() const noexcept { return dragDropEnabled; }
	/** @brief Starts a drag from @p node (the host gesture or a test). */
	void beginDrag(TreeNode* node);
	/** @brief Updates the target and drop position; false when the target is invalid. */
	bool updateDrag(TreeNode* target, TreeDropPosition position);
	/** @brief Completes the drag: emits @ref itemDropped and moves the node by default. */
	bool drop();
	/** @brief Cancels the drag without moving anything. */
	void cancelDrag();
	/** @brief The node being dragged, or null. */
	TreeNode* dragSource() const noexcept { return dragSourceNode; }
	/** @brief The current drop target, or null. */
	TreeNode* dragTarget() const noexcept { return dragTargetNode; }
	/** @brief The current drop position. */
	TreeDropPosition dragPosition() const noexcept { return dragDropPosition; }
	/** @brief Moves @p source to @p target without emitting a drop signal. */
	bool moveNode(TreeNode* source, TreeNode* target, TreeDropPosition position);
	///@}

	/// @name Type-ahead
	///@{
	/** @brief Appends UTF-8 text and selects the first visible node with that prefix. */
	bool typeAhead(std::string_view text);
	/** @brief Clears the type-ahead buffer. */
	void clearTypeAhead();
	/** @brief The text typed since the last clear. */
	const std::string& typeAheadBuffer() const noexcept { return typeBuffer; }
	///@}

	/// @name Label editing
	///@{
	/// @brief Enables Enter-to-edit of the current node's caption.
	void setLabelEditable(bool enabled) noexcept { labelEditable = enabled; }
	/// @brief True when the label edit gesture is enabled.
	[[nodiscard]] bool isLabelEditable() const noexcept { return labelEditable; }
	/// @brief Opens an edit on the current node; false without a current node or when disabled.
	bool beginLabelEdit();
	/// @brief Commits the buffer into the node's caption and emits @ref labelEdited.
	bool commitLabelEdit();
	/// @brief Drops the edit buffer without changing the node.
	void cancelLabelEdit();
	/// @brief True while an edit is open.
	[[nodiscard]] bool isEditingLabel() const noexcept { return labelEdit.editing; }
	/// @brief The text being edited, or an empty string.
	[[nodiscard]] const std::string& labelEditText() const noexcept { return labelEdit.buffer; }
	/// @brief Emitted with the visible row index after a committed label edit.
	Elv::Util::Signal<int> labelEdited;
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

	/// @name Accessibility
	///@{
	/** @brief Tree role; rows are TreeItem nodes. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief One row is a TreeItem. */
	AccessibleRole accessibleItemRole() const noexcept override;
	/** @brief Row states plus Expanded/Collapsed for a node with children. */
	AccessibleStates accessibleItemStates(int index) const override;
	///@}

	/// @name Widget
	///@{
	/** @brief A press on the expander toggles; every other press is the list's. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Starts/updates a drag when the gesture is enabled. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Right expands or enters, Left collapses or backs to the parent. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws the indent, the expander, the icon and the caption for one row. */
	void paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
						 const glm::fvec2& bottomRight, bool selected, bool hovered,
						 const Lotte::Text::TextAttributes& attributes) override;
	///@}

	/** @brief Emitted with the node and its new expansion state. */
	Elv::Util::Signal<TreeView*, TreeNode*, bool> expansionChanged;
	/** @brief Emitted when a node's check state changes. */
	Elv::Util::Signal<TreeView*, TreeNode*, CheckState> checkStateChanged;
	/** @brief Emitted when a drag starts. */
	Elv::Util::Signal<TreeView*, TreeNode*> itemDragStarted;
	/** @brief Emitted on drop, after the node has been moved. */
	Elv::Util::Signal<TreeView*, TreeNode*, TreeNode*, TreeDropPosition> itemDropped;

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
	/** @brief Copies the adapter roots into @ref rootNodes without detaching the model. */
	void applyModelRoots();
	/** @brief The parent of @p node, or null for a root or an unknown node. */
	TreeNode* parentOf(const TreeNode* node) const noexcept;
	/** @brief Walks @p node and its children, recording parents and visible rows. */
	void visitNode(const std::shared_ptr<TreeNode>& node, int depth, TreeNode* parent);
	/** @brief Keeps the persistent selection set in step with visible rows. */
	void syncSelectedNodes();
	/** @brief Restores persistent selection rows that are visible after a rebuild. */
	void restoreSelectedNodes();
	/** @brief Recomputes a parent's tri-state from its children, walking upwards. */
	void updateParentCheckStates(TreeNode* node);
	/** @brief True when @p candidate is @p root or inside its subtree. */
	static bool isDescendant(const TreeNode* root, const TreeNode* candidate);
	/** @brief Finds the shared owner of @p node, or null. */
	std::shared_ptr<TreeNode> findNode(const TreeNode* node) const;
	/** @brief Detaches @p node from its owner and returns it. */
	std::shared_ptr<TreeNode> detachNode(TreeNode* node);

	/** @brief Root nodes, in display order. */
	std::vector<std::shared_ptr<TreeNode>> rootNodes;
	/** @brief The model when the roots are adapter-generated, or null. */
	std::shared_ptr<AbstractItemModel> modelSource;
	/** @brief Lazy bridge to @ref modelSource, or null. */
	std::shared_ptr<TreeModelAdapter> modelAdapter;
	/** @brief Keeps the roots in step with the adapter. */
	Elv::Util::ScopedConnection<> modelRootsLink;
	/** @brief Flattened visible rows. */
	std::vector<VisibleRow> visibleRows;
	/** @brief Parent of every node in the forest, for the Left key. */
	std::unordered_map<const TreeNode*, TreeNode*> parents;
	/** @brief Nodes selected while they were visible; survives a collapse. */
	std::unordered_set<const TreeNode*> selectedNodes;
	/** @brief True while a rebuild is clearing the base selection. */
	bool rebuilding = false;
	/** @brief Keeps the persistent selection set in step with the base signal. */
	Elv::Util::ScopedConnection<> selectionLink;
	/** @brief Fallback geometry and expander colour. */
	TreeViewStyle treeStyle_;
	/** @brief True after a press that toggled a node, so its release is not an activation. */
	bool suppressRelease = false;
	/** @brief Whether rows reserve and draw a check box. */
	bool checkBoxesEnabled = false;
	/** @brief Whether pointer motion can start a drag. */
	bool dragDropEnabled = false;
	/** @brief The row under a press that could become a drag. */
	TreeNode* dragCandidate = nullptr;
	/** @brief The node being dragged. */
	TreeNode* dragSourceNode = nullptr;
	/** @brief The current drop target. */
	TreeNode* dragTargetNode = nullptr;
	/** @brief Where the source would land. */
	TreeDropPosition dragDropPosition = TreeDropPosition::On;
	/** @brief Type-ahead text accumulated since the last clear. */
	std::string typeBuffer;
	/** @brief Whether Enter starts an in-place edit of the current node. */
	bool labelEditable = false;
	/** @brief Edit buffer and row of the in-place label edit. */
	LabelEditState labelEdit;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETREEVIEW_HPP

