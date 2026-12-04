#include <Lotte/Gui/Models/LteSelectionModel.hpp>
#include <algorithm>
#include <iterator>
#include <utility>

namespace Lotte {
namespace Gui {

void SelectionModel::setSelected(int row, bool selected)
{
	if (row < 0) {
		return;
	}
	const bool changedNow = selected ? selectedRows.insert(row).second
									 : selectedRows.erase(row) != 0;
	if (changedNow) {
		changed.emit();
	}
}

void SelectionModel::setRows(std::vector<int> rows)
{
	std::set<int> next;
	for (int row : rows) {
		if (row >= 0) {
			next.insert(row);
		}
	}
	if (next == selectedRows) {
		return;
	}
	selectedRows = std::move(next);
	changed.emit();
}

void SelectionModel::selectAll(int count)
{
	std::set<int> next;
	for (int row = 0; row < count; ++row) {
		next.insert(row);
	}
	if (next == selectedRows) {
		return;
	}
	selectedRows = std::move(next);
	changed.emit();
}

void SelectionModel::clear()
{
	if (selectedRows.empty()) {
		return;
	}
	selectedRows.clear();
	changed.emit();
}

std::vector<int> SelectionModel::indices() const
{
	return std::vector<int>(selectedRows.begin(), selectedRows.end());
}

} // namespace Gui
} // namespace Lotte
