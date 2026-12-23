#ifndef LTETREEMODELADAPTER_HPP
#define LTETREEMODELADAPTER_HPP
/**
 * @file LteTreeModelAdapter.hpp
 * @brief Turns a hierarchical `AbstractItemModel` into the `TreeNode` roots a `TreeView` owns.
 *
 * The tree view's identity is the `TreeNode`, while a model's identity is the `ItemIndex` internal
 * id. This adapter is the bridge: it makes one lazy `TreeNode` per model row, with a `childLoader`
 * that asks the model for that row's children only when the view first expands it. The view keeps
 * its own flattening, selection, expander and drag code; none of it has to learn what a model is.
 *
 * A source reset or structural change rebuilds the roots and emits
 * @ref Lotte::Gui::TreeModelAdapter::rootsChanged "rootsChanged". That is a conservative refresh: the
 * old `TreeNode` pointers are no longer valid after it, which is exactly what a replaced model means.
 * A host that mutates a model without emitting calls
 * @ref Lotte::Gui::TreeModelAdapter::refresh "refresh()".
 *
 * @section lte_tree_adapter_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | row identity and hierarchy | `ItemIndex`, `AbstractItemModel` | a second tree model |
 * | view identity and lazy children | `TreeNode`, `TreeNode::childLoader` | a second flattening pass |
 * | change notification | `Elv::Util::Signal` / `ScopedConnection` | a private observer list |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteTreeView.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <memory>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Lazy `TreeNode` roots sourced from a hierarchical item model. */
class MH_LOTTE_API TreeModelAdapter {
public:
	/** @brief Creates an adapter and builds its roots. */
	explicit TreeModelAdapter(std::shared_ptr<AbstractItemModel> source);
	/** @brief Disconnects the source. */
	~TreeModelAdapter();

	TreeModelAdapter(const TreeModelAdapter&) = delete;
	TreeModelAdapter& operator=(const TreeModelAdapter&) = delete;

	/** @brief Replaces the source; null clears every root. */
	void setModel(std::shared_ptr<AbstractItemModel> value);
	/** @brief The observed model, or null. */
	const std::shared_ptr<AbstractItemModel>& model() const noexcept { return source; }
	/** @brief The current lazy roots. */
	const std::vector<std::shared_ptr<TreeNode>>& roots() const noexcept { return rootNodes; }
	/** @brief Rebuilds the roots after a silent model mutation. */
	void refresh();

	/** @brief Emitted after the roots were rebuilt. */
	Elv::Util::Signal<> rootsChanged;

private:
	/** @brief Builds a node for @p index. */
	std::shared_ptr<TreeNode> makeNode(const ItemIndex& index);
	/** @brief Reconciles an already-loaded node's children with the model. */
	void reconcileChildren(const std::shared_ptr<TreeNode>& node, const ItemIndex& index);
	/** @brief Builds every child of @p parent. */
	std::vector<std::shared_ptr<TreeNode>> makeChildren(const ItemIndex& parent);
	/** @brief Connects the source's change signals. */
	void connectSource();
	/** @brief Disconnects every source signal. */
	void disconnectSource();

	/** @brief The observed model. */
	std::shared_ptr<AbstractItemModel> source;
	/** @brief Lazy roots passed to the view. */
	std::vector<std::shared_ptr<TreeNode>> rootNodes;
	/** @brief Stable model id to the node that represented it last time. */
	std::unordered_map<std::uint64_t, std::shared_ptr<TreeNode>> nodesById;
	/** @brief Source reset connection. */
	Elv::Util::ScopedConnection<> resetLink;
	/** @brief Source insertion connection. */
	Elv::Util::ScopedConnection<ItemIndex, int, int> insertedLink;
	/** @brief Source removal connection. */
	Elv::Util::ScopedConnection<ItemIndex, int, int> removedLink;
	/** @brief Source move connection. */
	Elv::Util::ScopedConnection<ItemIndex, int, int, ItemIndex, int> movedLink;
	/** @brief Source cell-change connection. */
	Elv::Util::ScopedConnection<ItemIndex, ItemIndex, std::vector<ItemRole>> dataLink;
	/** @brief Source layout connection. */
	Elv::Util::ScopedConnection<> layoutLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETREEMODELADAPTER_HPP
