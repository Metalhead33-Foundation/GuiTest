#ifndef LTEPROXYMODEL_HPP
#define LTEPROXYMODEL_HPP
/**
 * @file LteProxyModel.hpp
 * @brief A model that maps another model, plus a sort/filter proxy.
 *
 * The base proxy owns one source model and leaves the two mapping directions to a subclass:
 * @ref Lotte::Gui::AbstractProxyModel::mapToSource "mapToSource()" turns a proxy index into a
 * source index and .mapFromSource() does the reverse. Its default implementation is the flat case -
 * rows and columns map by identity unless a subclass overrides
 * @ref Lotte::Gui::AbstractProxyModel::index "index()" and
 * @ref Lotte::Gui::AbstractProxyModel::rowCount "rowCount()" - which is enough for a list or table
 * view.
 *
 * The source's structural signals are forwarded as a
 * @ref Lotte::Gui::AbstractItemModel::modelReset "modelReset" after the subclass has
 * rebuilt its mapping. That is deliberately conservative: a filter can move an unrelated row, so a
 * proxy cannot pretend every source insertion is a local insertion. A view re-clamps and repaints,
 * and the widget keeps its `refreshModel()` seam for hosts that mutate a source without signals.
 *
 * @section lte_proxy_model_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | source notifications | `Elv::Util::Signal` / `ScopedConnection` | a second observer protocol |
 * | row/column indexes | `ItemIndex`, `AbstractItemModel` | a second model hierarchy |
 * | sorting and filtering | `std::stable_sort`, `std::string` search | a custom sort network |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief A model whose indexes are mapped through a source model.
 *
 * The default index arithmetic is flat and identity-mapped. A hierarchical proxy overrides
 * @ref index(), @ref parent(), @ref rowCount() and @ref mapToSource() together; a flat proxy only
 * has to provide the two map directions and its row count.
 */
class MH_LOTTE_API AbstractProxyModel : public AbstractItemModel {
public:
	/** @brief Creates an empty proxy. */
	AbstractProxyModel();
	/** @brief Disconnects the source before destruction. */
	~AbstractProxyModel() override;

	/** @brief Replaces the source model; null makes every proxy index invalid. */
	virtual void setSourceModel(std::shared_ptr<AbstractItemModel> value);
	/** @brief The source model, or null. */
	const std::shared_ptr<AbstractItemModel>& sourceModel() const noexcept { return source; }

	/** @brief Maps a proxy index to its source index, or invalid when it has no source. */
	virtual ItemIndex mapToSource(const ItemIndex& proxyIndex) const = 0;
	/** @brief Maps a source index to its proxy index, or invalid when it is filtered out. */
	virtual ItemIndex mapFromSource(const ItemIndex& sourceIndex) const = 0;

	/** @brief Emitted after the source pointer changed. */
	Elv::Util::Signal<> sourceModelChanged;

	/// @name AbstractItemModel
	///@{
	/** @brief Flat proxy indexes; a hierarchical proxy overrides this. */
	ItemIndex index(int row, int column, const ItemIndex& parent = {}) const override;
	/** @brief Flat proxies have no parent below the root. */
	ItemIndex parent(const ItemIndex& child) const override;
	/** @brief Source row count, or the subclass's filtered count. */
	int rowCount(const ItemIndex& parent = {}) const override;
	/** @brief Source column count. */
	int columnCount(const ItemIndex& parent = {}) const override;
	/** @brief Data through @ref mapToSource(). */
	ItemData data(const ItemIndex& index, ItemRole role = ItemRole::Display) const override;
	/** @brief Writes through @ref mapToSource(). */
	bool setData(const ItemIndex& index, ItemData value, ItemRole role = ItemRole::Edit) override;
	/** @brief Flags through @ref mapToSource(). */
	ItemFlags flags(const ItemIndex& index) const override;
	/** @brief Header data from the source. */
	std::string headerData(int section, ItemOrientation orientation,
						   ItemRole role = ItemRole::Display) const override;
	///@}

protected:
	/** @brief Rebuilds a subclass mapping and emits @ref AbstractItemModel::modelReset. */
	virtual void onSourceReset();
	/** @brief Called when source rows or cells changed; the default is @ref onSourceReset(). */
	virtual void onSourceChanged();

	/** @brief Disconnects every source signal. */
	void disconnectSource();
	/** @brief Connects every source signal. */
	void connectSource();

private:
	/** @brief The observed source. */
	std::shared_ptr<AbstractItemModel> source;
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


/**
 * @brief A flat proxy that filters rows by one role and sorts them by another.
 *
 * The proxy is intentionally a flat table/list view: its rows are source rows and its columns are
 * source columns. Filtering is a case-insensitive substring test on `filterRole` in
 * `filterColumn`; sorting compares numeric roles numerically and everything else by text. Both
 * are data, not callbacks, which is why the proxy has no policy object to own.
 *
 * A source signal rebuilds the mapping and emits @ref AbstractItemModel::modelReset. A host that
 * mutates a source without emitting has the same escape hatch as every other view: call
 * @ref invalidate().
 */
class MH_LOTTE_API SortFilterProxyModel : public AbstractProxyModel {
public:
	/** @brief Sort direction. */
	enum class SortOrder : std::uint8_t {
		Ascending, /**< Smallest first. */
		Descending /**< Largest first. */
	};

	/** @brief Creates an empty proxy with display-column filtering and sorting. */
	SortFilterProxyModel();

	/// @name Filter and sort
	///@{
	/** @brief The substring a row must contain; empty accepts every row. */
	const std::string& filterText() const noexcept { return filterString; }
	/** @brief Replaces the filter and rebuilds the mapping. */
	void setFilterText(std::string value);
	/** @brief The role the filter reads. */
	ItemRole filterRole() const noexcept { return filterItemRole; }
	/** @brief Replaces the filter role and rebuilds the mapping. */
	void setFilterRole(ItemRole role);
	/** @brief The source column the filter reads. */
	int filterColumn() const noexcept { return filterSourceColumn; }
	/** @brief Replaces the filter column and rebuilds the mapping. */
	void setFilterColumn(int column);
	/** @brief The role sorted on. */
	ItemRole sortRole() const noexcept { return sortItemRole; }
	/** @brief Replaces the sort role and rebuilds the mapping. */
	void setSortRole(ItemRole role);
	/** @brief The source column sorted on. */
	int sortColumn() const noexcept { return sortSourceColumn; }
	/** @brief Replaces the sort column and rebuilds the mapping. */
	void setSortColumn(int column);
	/** @brief The current sort direction. */
	SortOrder sortOrder() const noexcept { return order; }
	/** @brief Replaces the sort direction and rebuilds the mapping. */
	void setSortOrder(SortOrder value);
	/** @brief Rebuilds the mapping after a source change that emitted no signal. */
	void invalidate();
	///@}

	/// @name AbstractProxyModel
	///@{
	/** @brief Number of rows that survived the filter. */
	int rowCount(const ItemIndex& parent = {}) const override;
	/** @brief Maps a proxy row/column back to the source. */
	ItemIndex mapToSource(const ItemIndex& proxyIndex) const override;
	/** @brief Maps a source row/column into the proxy, or invalid when filtered out. */
	ItemIndex mapFromSource(const ItemIndex& sourceIndex) const override;
	///@}

protected:
	/** @brief Rebuilds the mapping, then emits modelReset. */
	void onSourceReset() override;
	/** @brief A source cell change can alter the filter/sort, so it resets the mapping too. */
	void onSourceChanged() override;

private:
	/** @brief Rebuilds @ref proxyRows from the source and the current filter/sort. */
	void rebuild();
	/** @brief True when @p sourceRow passes the filter. */
	bool accepts(int sourceRow) const;
	/** @brief The sort key of @p sourceRow. */
	ItemData sortKey(int sourceRow) const;
	/** @brief Compares two source rows according to the current sort. */
	bool lessThan(int leftRow, int rightRow) const;

	/** @brief Proxy row to source row. */
	std::vector<int> proxyRows;
	/** @brief Source row to proxy row, or `-1` when filtered out. */
	std::vector<int> sourceRows;
	/** @brief Current filter text. */
	std::string filterString;
	/** @brief Role read by the filter. */
	ItemRole filterItemRole = ItemRole::Display;
	/** @brief Column read by the filter. */
	int filterSourceColumn = 0;
	/** @brief Role sorted on. */
	ItemRole sortItemRole = ItemRole::Display;
	/** @brief Column sorted on. */
	int sortSourceColumn = 0;
	/** @brief Sort direction. */
	SortOrder order = SortOrder::Ascending;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEPROXYMODEL_HPP
