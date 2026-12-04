#include "Lotte/Gui/Models/LteItemModel.hpp"
#include <algorithm>
#include <memory>
#include <utility>

namespace Lotte {
namespace Gui {

ItemIndex ItemIndex::parent() const
{
	return owner == nullptr ? ItemIndex() : owner->parent(*this);
}

ItemIndex ItemIndex::sibling(int row, int column) const
{
	return owner == nullptr ? ItemIndex() : owner->sibling(row, column, *this);
}

ItemData ItemIndex::data(ItemRole role) const
{
	return owner == nullptr ? ItemData() : owner->data(*this, role);
}

ItemFlags ItemIndex::flags() const
{
	return owner == nullptr ? 0u : owner->flags(*this);
}

ItemIndex AbstractItemModel::sibling(int row, int column, const ItemIndex& index) const
{
	return index.isValid() ? this->index(row, column, parent(index)) : ItemIndex();
}

bool AbstractItemModel::hasChildren(const ItemIndex& parent) const
{
	return rowCount(parent) > 0;
}

bool AbstractItemModel::setData(const ItemIndex& index, ItemData value, ItemRole role)
{
	(void)index;
	(void)value;
	(void)role;
	return false;
}

ItemFlags AbstractItemModel::flags(const ItemIndex& index) const
{
	return index.isValid() ? (ItemFlag::Selectable | ItemFlag::Enabled) : 0u;
}

std::string AbstractItemModel::headerData(int section, ItemOrientation orientation, ItemRole role) const
{
	(void)section;
	(void)orientation;
	(void)role;
	return {};
}

ItemIndex AbstractItemModel::createIndex(int row, int column, std::uint64_t internalId) const
{
	if (row < 0 || column < 0) {
		return {};
	}
	return ItemIndex(row, column, internalId, this);
}

ItemIndex AbstractListModel::index(int row, int column, const ItemIndex& parent) const
{
	if (parent.isValid() || row < 0 || row >= rowCount() || column != 0) {
		return {};
	}
	return createIndex(row, column, std::uint64_t(row) + 1u);
}

ItemIndex AbstractListModel::parent(const ItemIndex& child) const
{
	(void)child;
	return {};
}

int AbstractListModel::columnCount(const ItemIndex& parent) const
{
	return parent.isValid() ? 0 : 1;
}

ItemIndex AbstractTableModel::index(int row, int column, const ItemIndex& parent) const
{
	if (parent.isValid() || row < 0 || row >= rowCount() || column < 0 || column >= tableColumns) {
		return {};
	}
	return createIndex(row, column, std::uint64_t(row) + 1u);
}

ItemIndex AbstractTableModel::parent(const ItemIndex& child) const
{
	(void)child;
	return {};
}

int AbstractTableModel::columnCount(const ItemIndex& parent) const
{
	return parent.isValid() ? 0 : tableColumns;
}

int ItemModel::rowCount(const ItemIndex& parent) const
{
	return parent.isValid() ? 0 : std::max(count(), 0);
}

ItemIndex ItemModel::index(int row, int column, const ItemIndex& parent) const
{
	if (parent.isValid() || row < 0 || row >= count() || column < 0) {
		return {};
	}
	return createIndex(row, column, std::uint64_t(row) + 1u);
}

ItemData ItemModel::data(const ItemIndex& index, ItemRole role) const
{
	if (!index.isValid() || index.model() != this || index.row() >= count() || index.column() < 0) {
		return {};
	}
	switch (role) {
		case ItemRole::Display:
		case ItemRole::Edit:
		case ItemRole::ToolTip:
			if (index.column() == 0) {
				return text(index.row());
			}
			{
				const std::vector<std::string> rowCells = cells(index.row());
				return index.column() < int(rowCells.size()) ? rowCells[std::size_t(index.column())]
																	 : ItemData();
			}
		case ItemRole::Decoration:
			return index.column() == 0 ? ItemData(icon(index.row())) : ItemData();
		case ItemRole::SizeHint:
			return index.column() == 0 ? ItemData(double(height(index.row()))) : ItemData();
		default:
			return {};
	}
}

void StringItemModel::setItems(std::vector<std::string> rows)
{
	rowTexts = std::move(rows);
	modelReset.emit();
}

void StringTableModel::setRows(std::vector<std::vector<std::string>> rows)
{
	tableRows = std::move(rows);
	int widest = tableColumnCount();
	for (const std::vector<std::string>& row : tableRows) {
		widest = std::max(widest, int(row.size()));
	}
	setColumnCount(widest);
	modelReset.emit();
}

int StringTableModel::rowCount(const ItemIndex& parent) const
{
	return parent.isValid() ? 0 : int(tableRows.size());
}

ItemData StringTableModel::data(const ItemIndex& index, ItemRole role) const
{
	if (!index.isValid() || index.model() != this
		|| (role != ItemRole::Display && role != ItemRole::Edit && role != ItemRole::ToolTip)) {
		return {};
	}
	if (index.row() < 0 || index.row() >= int(tableRows.size())) {
		return {};
	}
	const std::vector<std::string>& row = tableRows[std::size_t(index.row())];
	return index.column() < int(row.size()) ? row[std::size_t(index.column())] : ItemData();
}

} // namespace Gui
} // namespace Lotte
