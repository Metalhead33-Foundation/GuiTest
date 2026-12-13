#ifndef LTEHIERARCHICALSELECTION_HPP
#define LTEHIERARCHICALSELECTION_HPP
/**
 * @file LteHierarchicalSelection.hpp
 * @brief Index selection and a parent-chain scope for tree-shaped models.
 *
 * `SelectionModel` is a set of row numbers: correct for a flat list, wrong for a tree where
 * the same row number exists under every parent. This file adds the index vocabulary the tree
 * needs and a scope that remembers a selected node as its **full parent chain**. A proxy reset
 * restores the chain by internal id (falling back to row/column), so a reordered tree keeps the
 * selected node.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Lotte/Gui/Models/LteProxyModel.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <functional>
#include <memory>
#include <set>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Ordering of @ref Lotte::Gui::ItemIndex values for associative containers. */
struct MH_LOTTE_API ItemIndexLess {
	bool operator()(const ItemIndex& left, const ItemIndex& right) const noexcept;
};

/** @brief A set of model indexes, for tree selections that cannot be expressed as rows. */
class MH_LOTTE_API ItemSelectionModel {
public:
	/** @brief Creates an empty selection. */
	ItemSelectionModel() = default;

	/** @brief True when @p index is selected. */
	bool isSelected(const ItemIndex& index) const;
	/** @brief Selects or deselects one index; an invalid index is ignored. */
	void setSelected(const ItemIndex& index, bool selected);
	/** @brief Replaces the whole selection. */
	void setIndexes(std::vector<ItemIndex> indexes);
	/** @brief Deselects every index. */
	void clear();
	/** @brief Number of selected indexes. */
	int count() const noexcept { return int(selectedIndexes.size()); }
	/** @brief True when nothing is selected. */
	bool empty() const noexcept { return selectedIndexes.empty(); }
	/** @brief The selected indexes, in stable order. */
	std::vector<ItemIndex> indexes() const;

	/** @brief Emitted after the selection set changed. */
	Elv::Util::Signal<> changed;

private:
	/** @brief Selected indexes. */
	std::set<ItemIndex, ItemIndexLess> selectedIndexes;
};

/**
 * @brief Keeps an @ref ItemSelectionModel attached to source nodes through a proxy/reset.
 *
 * A selected index is captured as a root-to-leaf chain. On restore, each step is looked up under
 * the already-rebuilt parent: by internal id first, then by row and column. The internal id is
 * what makes a reorder survive on a model that keeps node identity (`StringTreeModel` does).
 */
class MH_LOTTE_API HierarchicalSelectionScope {
public:
	/** @brief One root-to-leaf chain of source indexes. */
	using Path = std::vector<ItemIndex>;

	/** @brief Creates an empty scope. */
	HierarchicalSelectionScope() = default;
	/** @brief Creates a scope over a selection and a model. */
	HierarchicalSelectionScope(std::shared_ptr<ItemSelectionModel> selection,
							   std::shared_ptr<AbstractItemModel> model);
	/** @brief Disconnects both observations. */
	~HierarchicalSelectionScope();

	HierarchicalSelectionScope(const HierarchicalSelectionScope&) = delete;
	HierarchicalSelectionScope& operator=(const HierarchicalSelectionScope&) = delete;

	/** @brief Replaces the observed selection; null detaches it. */
	void setSelectionModel(std::shared_ptr<ItemSelectionModel> value);
	/** @brief Replaces the source model; null detaches it. */
	void setModel(std::shared_ptr<AbstractItemModel> value);
	/** @brief Replaces the optional proxy whose indexes the selection stores. */
	void setProxy(std::shared_ptr<AbstractProxyModel> value);
	/** @brief The observed selection, or null. */
	const std::shared_ptr<ItemSelectionModel>& selection() const noexcept { return selectionModel; }
	/** @brief The observed source model, or null. */
	const std::shared_ptr<AbstractItemModel>& model() const noexcept { return sourceModel; }
	/** @brief The observed proxy, or null. */
	const std::shared_ptr<AbstractProxyModel>& proxy() const noexcept { return observedProxy; }

	/** @brief The captured source paths. */
	const std::vector<Path>& sourcePaths() const noexcept { return selectedPaths; }

	/** @brief Re-captures the current selection as source paths. */
	void capture();
	/** @brief Rebuilds the selection from the remembered paths. */
	void restore();

private:
	/** @brief Captures without re-entering on the selection signal. */
	void onSelectionChanged();
	/** @brief Restores after a model reset. */
	void onModelReset();
	/** @brief Finds a path step under @p parent by id, then by row/column. */
	ItemIndex resolveStep(const ItemIndex& step, const ItemIndex& parent) const;

	/** @brief The selection being made stable. */
	std::shared_ptr<ItemSelectionModel> selectionModel;
	/** @brief The source model whose nodes are remembered. */
	std::shared_ptr<AbstractItemModel> sourceModel;
	/** @brief The optional proxy between the selection and the source. */
	std::shared_ptr<AbstractProxyModel> observedProxy;
	/** @brief Captured root-to-leaf chains. */
	std::vector<Path> selectedPaths;
	/** @brief True while restoring into the selection. */
	bool applying = false;
	/** @brief Selection changed connection. */
	Elv::Util::ScopedConnection<> selectionLink;
	/** @brief Source reset connection. */
	Elv::Util::ScopedConnection<> modelResetLink;
	/** @brief Proxy reset connection. */
	Elv::Util::ScopedConnection<> proxyResetLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEHIERARCHICALSELECTION_HPP
