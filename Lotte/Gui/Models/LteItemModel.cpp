#include "Lotte/Gui/Models/LteItemModel.hpp"
#include <algorithm>
#include <functional>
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

StringTreeModel::StringTreeModel(std::vector<std::shared_ptr<StringTreeNode>> roots)
{
	setRoots(std::move(roots));
}

void StringTreeModel::setRoots(std::vector<std::shared_ptr<StringTreeNode>> roots)
{
	rootNodes = std::move(roots);
	rebuildIndex();
	modelReset.emit();
}

void StringTreeModel::rebuildIndex()
{
	records.clear();
	const std::function<void(const std::shared_ptr<StringTreeNode>&,
							 const std::shared_ptr<StringTreeNode>&, int)> visit =
		[this, &visit](const std::shared_ptr<StringTreeNode>& node,
					   const std::shared_ptr<StringTreeNode>& parent, int row) {
			if (!node) {
				return;
			}
			// A node that survives a root replacement keeps its id, so an ItemIndex (and the
			// TreeView adapter's node identity) can survive a reset. New nodes get a fresh id.
			auto [idEntry, inserted] = nodeIds.emplace(node.get(), nextId);
			if (inserted) {
				++nextId;
			}
			const std::uint64_t id = idEntry->second;
			records.emplace(id, Record { node, parent, row, id });
			for (int child = 0; child < int(node->children.size()); ++child) {
				visit(node->children[std::size_t(child)], node, child);
			}
		};
	for (int row = 0; row < int(rootNodes.size()); ++row) {
		visit(rootNodes[std::size_t(row)], nullptr, row);
	}
}

const StringTreeModel::Record* StringTreeModel::recordFor(const ItemIndex& index) const
{
	if (!index.isValid() || index.model() != this) {
		return nullptr;
	}
	const auto found = records.find(index.internalId());
	return found == records.end() ? nullptr : &found->second;
}

ItemIndex StringTreeModel::indexFor(std::uint64_t id) const
{
	const auto found = records.find(id);
	if (found == records.end()) {
		return {};
	}
	return createIndex(found->second.row, 0, id);
}

ItemIndex StringTreeModel::index(int row, int column, const ItemIndex& parent) const
{
	if (column != 0 || row < 0) {
		return {};
	}
	const std::vector<std::shared_ptr<StringTreeNode>>* siblings = nullptr;
	if (parent.isValid()) {
		const Record* record = recordFor(parent);
		if (record == nullptr) {
			return {};
		}
		siblings = &record->node->children;
	} else {
		siblings = &rootNodes;
	}
	if (row >= int(siblings->size()) || !(*siblings)[std::size_t(row)]) {
		return {};
	}
	const auto found = nodeIds.find((*siblings)[std::size_t(row)].get());
	return found == nodeIds.end() ? ItemIndex() : createIndex(row, column, found->second);
}

ItemIndex StringTreeModel::parent(const ItemIndex& child) const
{
	const Record* record = recordFor(child);
	if (record == nullptr || !record->parent) {
		return {};
	}
	const auto found = nodeIds.find(record->parent.get());
	return found == nodeIds.end() ? ItemIndex() : indexFor(found->second);
}

int StringTreeModel::rowCount(const ItemIndex& parent) const
{
	if (!parent.isValid()) {
		return int(rootNodes.size());
	}
	const Record* record = recordFor(parent);
	return record == nullptr ? 0 : int(record->node->children.size());
}

int StringTreeModel::columnCount(const ItemIndex& parent) const
{
	(void)parent;
	return 1;
}

ItemData StringTreeModel::data(const ItemIndex& index, ItemRole role) const
{
	const Record* record = recordFor(index);
	if (record == nullptr) {
		return {};
	}
	switch (role) {
		case ItemRole::Display:
		case ItemRole::Edit:
		case ItemRole::ToolTip:
			return record->node->text;
		case ItemRole::Decoration:
			return record->node->icon;
		default:
			return {};
	}
}

} // namespace Gui
} // namespace Lotte
