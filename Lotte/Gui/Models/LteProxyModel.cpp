#include "Lotte/Gui/Models/LteProxyModel.hpp"
#include <algorithm>
#include <cctype>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Lower-case ASCII copy; the proxy's filter is a byte substring, not a collation engine.
std::string lowerAscii(std::string value)
{
	for (char& character : value) {
		character = char(std::tolower(static_cast<unsigned char>(character)));
	}
	return value;
}

} // namespace

AbstractProxyModel::AbstractProxyModel() = default;

AbstractProxyModel::~AbstractProxyModel()
{
	disconnectSource();
}

void AbstractProxyModel::setSourceModel(std::shared_ptr<AbstractItemModel> value)
{
	if (source == value) {
		return;
	}
	disconnectSource();
	source = std::move(value);
	connectSource();
	sourceModelChanged.emit();
	onSourceReset();
}

void AbstractProxyModel::disconnectSource()
{
	resetLink.disconnect();
	insertedLink.disconnect();
	removedLink.disconnect();
	movedLink.disconnect();
	dataLink.disconnect();
	layoutLink.disconnect();
}

void AbstractProxyModel::connectSource()
{
	if (!source) {
		return;
	}
	resetLink = Elv::Util::ScopedConnection<>(source->modelReset.connect([this] { onSourceReset(); }));
	insertedLink = Elv::Util::ScopedConnection<ItemIndex, int, int>(
		source->rowsInserted.connect([this](ItemIndex, int, int) { onSourceChanged(); }));
	removedLink = Elv::Util::ScopedConnection<ItemIndex, int, int>(
		source->rowsRemoved.connect([this](ItemIndex, int, int) { onSourceChanged(); }));
	movedLink = Elv::Util::ScopedConnection<ItemIndex, int, int, ItemIndex, int>(
		source->rowsMoved.connect([this](ItemIndex, int, int, ItemIndex, int) { onSourceChanged(); }));
	dataLink = Elv::Util::ScopedConnection<ItemIndex, ItemIndex, std::vector<ItemRole>>(
		source->dataChanged.connect([this](ItemIndex, ItemIndex, std::vector<ItemRole>) {
			onSourceChanged();
		}));
	layoutLink = Elv::Util::ScopedConnection<>(source->layoutChanged.connect([this] {
		onSourceChanged();
	}));
}

void AbstractProxyModel::onSourceReset()
{
	modelReset.emit();
}

void AbstractProxyModel::onSourceChanged()
{
	onSourceReset();
}

ItemIndex AbstractProxyModel::index(int row, int column, const ItemIndex& parent) const
{
	if (parent.isValid() || row < 0 || column < 0 || row >= rowCount(parent)
		|| column >= columnCount(parent)) {
		return {};
	}
	return createIndex(row, column, std::uint64_t(row) + 1u);
}

ItemIndex AbstractProxyModel::parent(const ItemIndex& child) const
{
	(void)child;
	return {};
}

int AbstractProxyModel::rowCount(const ItemIndex& parent) const
{
	return !parent.isValid() && source ? source->rowCount() : 0;
}

int AbstractProxyModel::columnCount(const ItemIndex& parent) const
{
	return !parent.isValid() && source ? source->columnCount() : 0;
}

ItemData AbstractProxyModel::data(const ItemIndex& index, ItemRole role) const
{
	return mapToSource(index).data(role);
}

bool AbstractProxyModel::setData(const ItemIndex& index, ItemData value, ItemRole role)
{
	ItemIndex mapped = mapToSource(index);
	return mapped.isValid() && source ? source->setData(mapped, std::move(value), role) : false;
}

ItemFlags AbstractProxyModel::flags(const ItemIndex& index) const
{
	const ItemIndex mapped = mapToSource(index);
	return mapped.isValid() ? mapped.flags() : 0u;
}

std::string AbstractProxyModel::headerData(int section, ItemOrientation orientation,
										   ItemRole role) const
{
	return source ? source->headerData(section, orientation, role) : std::string();
}

SortFilterProxyModel::SortFilterProxyModel() = default;

void SortFilterProxyModel::setFilterText(std::string value)
{
	if (filterString == value) {
		return;
	}
	filterString = std::move(value);
	invalidate();
}

void SortFilterProxyModel::setFilterRole(ItemRole role)
{
	if (filterItemRole == role) {
		return;
	}
	filterItemRole = role;
	invalidate();
}

void SortFilterProxyModel::setFilterColumn(int column)
{
	const int next = std::max(column, 0);
	if (filterSourceColumn == next) {
		return;
	}
	filterSourceColumn = next;
	invalidate();
}

void SortFilterProxyModel::setSortRole(ItemRole role)
{
	if (sortItemRole == role) {
		return;
	}
	sortItemRole = role;
	invalidate();
}

void SortFilterProxyModel::setSortColumn(int column)
{
	const int next = std::max(column, 0);
	if (sortSourceColumn == next) {
		return;
	}
	sortSourceColumn = next;
	invalidate();
}

void SortFilterProxyModel::setSortOrder(SortOrder value)
{
	if (order == value) {
		return;
	}
	order = value;
	invalidate();
}

void SortFilterProxyModel::invalidate()
{
	rebuild();
	modelReset.emit();
}

void SortFilterProxyModel::onSourceReset()
{
	rebuild();
	modelReset.emit();
}

void SortFilterProxyModel::onSourceChanged()
{
	onSourceReset();
}


void SortFilterProxyModel::rebuild()
{
	proxyRows.clear();
	sourceRows.clear();
	if (!sourceModel()) {
		return;
	}
	const int rows = std::max(sourceModel()->rowCount(), 0);
	sourceRows.assign(std::size_t(rows), -1);
	for (int row = 0; row < rows; ++row) {
		if (accepts(row)) {
			sourceRows[std::size_t(row)] = int(proxyRows.size());
			proxyRows.push_back(row);
		}
	}
	std::stable_sort(proxyRows.begin(), proxyRows.end(), [this](int left, int right) {
		return lessThan(left, right);
	});
	std::fill(sourceRows.begin(), sourceRows.end(), -1);
	for (int proxy = 0; proxy < int(proxyRows.size()); ++proxy) {
		sourceRows[std::size_t(proxyRows[std::size_t(proxy)])] = proxy;
	}
}

bool SortFilterProxyModel::accepts(int sourceRow) const
{
	if (filterString.empty()) {
		return true;
	}
	if (!sourceModel()) {
		return false;
	}
	const ItemIndex sourceIndex = sourceModel()->index(sourceRow, filterSourceColumn);
	return lowerAscii(sourceIndex.data(filterItemRole).sortText()).find(lowerAscii(filterString))
		!= std::string::npos;
}

ItemData SortFilterProxyModel::sortKey(int sourceRow) const
{
	return sourceModel() ? sourceModel()->index(sourceRow, sortSourceColumn).data(sortItemRole)
						 : ItemData();
}

bool SortFilterProxyModel::lessThan(int leftRow, int rightRow) const
{
	const ItemData left = sortKey(leftRow);
	const ItemData right = sortKey(rightRow);
	if (order == SortOrder::Descending) {
		if (left.isNumeric() && right.isNumeric()) {
			return left.number() > right.number();
		}
		return left.sortText() > right.sortText();
	}
	if (left.isNumeric() && right.isNumeric()) {
		return left.number() < right.number();
	}
	return left.sortText() < right.sortText();
}

int SortFilterProxyModel::rowCount(const ItemIndex& parent) const
{
	return parent.isValid() ? 0 : int(proxyRows.size());
}

ItemIndex SortFilterProxyModel::mapToSource(const ItemIndex& proxyIndex) const
{
	if (!sourceModel() || !proxyIndex.isValid() || proxyIndex.model() != this
		|| proxyIndex.row() < 0 || proxyIndex.row() >= int(proxyRows.size())) {
		return {};
	}
	return sourceModel()->index(proxyRows[std::size_t(proxyIndex.row())], proxyIndex.column());
}

ItemIndex SortFilterProxyModel::mapFromSource(const ItemIndex& sourceIndex) const
{
	if (!sourceModel() || !sourceIndex.isValid() || sourceIndex.model() != sourceModel().get()
		|| sourceIndex.row() < 0 || sourceIndex.row() >= int(sourceRows.size())) {
		return {};
	}
	const int row = sourceRows[std::size_t(sourceIndex.row())];
	return row < 0 ? ItemIndex() : createIndex(row, sourceIndex.column(), std::uint64_t(row) + 1u);
}

} // namespace Gui
} // namespace Lotte
