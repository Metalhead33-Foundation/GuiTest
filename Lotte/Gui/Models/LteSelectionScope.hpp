#ifndef LTESELECTIONSCOPE_HPP
#define LTESELECTIONSCOPE_HPP
/**
 * @file LteSelectionScope.hpp
 * @brief Keeps a row selection attached to source items while a proxy sorts or filters them.
 *
 * A `SelectionModel` counts proxy rows. When a `SortFilterProxyModel` reorders those rows, counting
 * rows is wrong: the selected item moved, and the row number now names a different item. This scope
 * is the mapping layer. It records the selected **source** indexes after every local selection
 * change, and after a proxy reset it maps those indexes back through `mapFromSource()`.
 *
 * @section lte_selection_scope_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | row selection | `SelectionModel` | a second set of selected rows |
 * | proxy mapping | `AbstractProxyModel::mapFromSource`/`mapToSource` | a custom sort-aware vector |
 * | stable identity | `ItemIndex` | a string key per item |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Lotte/Gui/Models/LteProxyModel.hpp>
#include <Lotte/Gui/Models/LteSelectionModel.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <functional>
#include <memory>
#include <set>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief A source-index scope around a proxy row selection.
 *
 * Install the scope's `selection()` on a view and give the same view the proxy model. Select rows as
 * usual; the scope captures their source indexes. A proxy reset (sort, filter change, source
 * mutation) restores the rows that still map. The scope does not own or replace the selection
 * model, and it does not call `setModel()` on a view.
 */
class MH_LOTTE_API SelectionScope {
public:
	/** @brief Creates an empty scope. */
	SelectionScope() = default;
	/** @brief Creates a scope and attaches the selection and proxy. */
	SelectionScope(std::shared_ptr<SelectionModel> selection,
				   std::shared_ptr<AbstractProxyModel> proxy);
	/** @brief Disconnects both observations. */
	~SelectionScope();

	SelectionScope(const SelectionScope&) = delete;
	SelectionScope& operator=(const SelectionScope&) = delete;

	/** @brief Replaces the observed selection; null detaches it. */
	void setSelectionModel(std::shared_ptr<SelectionModel> value);
	/** @brief Replaces the proxy; null detaches it. */
	void setProxy(std::shared_ptr<AbstractProxyModel> value);
	/** @brief The observed selection, or null. */
	const std::shared_ptr<SelectionModel>& selection() const noexcept { return selectionModel; }
	/** @brief The observed proxy, or null. */
	const std::shared_ptr<AbstractProxyModel>& proxy() const noexcept { return observedProxy; }

	/** @brief The source indexes currently remembered by the scope. */
	std::vector<ItemIndex> sourceIndexes() const;

	/** @brief Re-captures the current visible selection into the source scope. */
	void capture();
	/** @brief Maps the remembered source indexes back into the selection model. */
	void restore();

private:
	/** @brief Compares source indexes by model, row, column and internal id. */
	struct IndexLess {
		bool operator()(const ItemIndex& left, const ItemIndex& right) const noexcept;
	};

	/** @brief Captures the current selection without re-entering on its own signal. */
	void onSelectionChanged();
	/** @brief Restores the source indexes after the proxy remapped its rows. */
	void onProxyReset();

	/** @brief The row selection being made stable. */
	std::shared_ptr<SelectionModel> selectionModel;
	/** @brief The proxy whose rows are being remapped. */
	std::shared_ptr<AbstractProxyModel> observedProxy;
	/** @brief Remembered source indexes. */
	std::set<ItemIndex, IndexLess> selectedSources;
	/** @brief True while restoring into the selection model. */
	bool applying = false;
	/** @brief Selection changed connection. */
	Elv::Util::ScopedConnection<> selectionLink;
	/** @brief Proxy reset connection. */
	Elv::Util::ScopedConnection<> proxyResetLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTESELECTIONSCOPE_HPP
