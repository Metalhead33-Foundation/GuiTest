#ifndef LTESELECTIONMODEL_HPP
#define LTESELECTIONMODEL_HPP
/**
 * @file LteSelectionModel.hpp
 * @brief A row-selection set that can be shared by list-shaped views.
 *
 * Views own their current row and viewport; the *set* of selected rows is the part that can be
 * shared. This class is that set and nothing else: it stores row numbers, emits one change signal,
 * and clamps nothing because it does not know how many rows a view has. A view that installs it
 * remains responsible for dropping rows that no longer exist.
 *
 * @section lte_selection_model_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | change notification | `Elv::Util::Signal` | a second observer interface |
 * | ordered unique rows | `std::set<int>` | a sorted vector kept sorted by hand |
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <set>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief A set of selected row indices, optionally installed on several views. */
class MH_LOTTE_API SelectionModel {
public:
	/** @brief Creates an empty selection. */
	SelectionModel() = default;

	/** @brief True when @p row is selected. */
	bool isSelected(int row) const noexcept { return selectedRows.count(row) != 0; }
	/** @brief Selects or deselects @p row; a negative row is ignored. */
	void setSelected(int row, bool selected);
	/** @brief Replaces the whole selection. */
	void setRows(std::vector<int> rows);
	/** @brief Selects every row in `[0, count)`. */
	void selectAll(int count);
	/** @brief Deselects every row. */
	void clear();
	/** @brief How many rows are selected. */
	int count() const noexcept { return int(selectedRows.size()); }
	/** @brief True when nothing is selected. */
	bool empty() const noexcept { return selectedRows.empty(); }
	/** @brief The selected rows, ascending. */
	std::vector<int> indices() const;

	/** @brief Emitted after the selection set changed. */
	Elv::Util::Signal<> changed;

private:
	/** @brief Selected rows. */
	std::set<int> selectedRows;
};

} // namespace Gui
} // namespace Lotte

#endif // LTESELECTIONMODEL_HPP
