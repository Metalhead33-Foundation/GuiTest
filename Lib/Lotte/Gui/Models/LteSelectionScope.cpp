#include <Lotte/Gui/Models/LteSelectionScope.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

bool SelectionScope::IndexLess::operator()(const ItemIndex& left, const ItemIndex& right) const noexcept
{
	if (left.model() != right.model()) {
		return std::less<const AbstractItemModel*>()(left.model(), right.model());
	}
	if (left.row() != right.row()) {
		return left.row() < right.row();
	}
	if (left.column() != right.column()) {
		return left.column() < right.column();
	}
	return left.internalId() < right.internalId();
}

SelectionScope::SelectionScope(std::shared_ptr<SelectionModel> selection,
							   std::shared_ptr<AbstractProxyModel> proxy)
{
	setSelectionModel(std::move(selection));
	setProxy(std::move(proxy));
}

SelectionScope::~SelectionScope() = default;

void SelectionScope::setSelectionModel(std::shared_ptr<SelectionModel> value)
{
	selectionLink.disconnect();
	selectionModel = std::move(value);
	selectedSources.clear();
	if (selectionModel) {
		selectionLink = Elv::Util::ScopedConnection<>(
			selectionModel->changed.connect([this] { onSelectionChanged(); }));
		capture();
	}
}

void SelectionScope::setProxy(std::shared_ptr<AbstractProxyModel> value)
{
	proxyResetLink.disconnect();
	observedProxy = std::move(value);
	selectedSources.clear();
	if (observedProxy) {
		proxyResetLink = Elv::Util::ScopedConnection<>(
			observedProxy->modelReset.connect([this] { onProxyReset(); }));
		capture();
	}
}

std::vector<ItemIndex> SelectionScope::sourceIndexes() const
{
	return std::vector<ItemIndex>(selectedSources.begin(), selectedSources.end());
}

void SelectionScope::capture()
{
	if (applying || !selectionModel || !observedProxy) {
		return;
	}
	std::set<ItemIndex, IndexLess> next;
	for (int row : selectionModel->indices()) {
		const ItemIndex proxyIndex = observedProxy->index(row, 0);
		const ItemIndex sourceIndex = observedProxy->mapToSource(proxyIndex);
		if (sourceIndex.isValid()) {
			next.insert(sourceIndex);
		}
	}
	selectedSources = std::move(next);
}

void SelectionScope::restore()
{
	if (!selectionModel || !observedProxy) {
		return;
	}
	applying = true;
	std::vector<int> rows;
	for (const ItemIndex& source : selectedSources) {
		const ItemIndex proxyIndex = observedProxy->mapFromSource(source);
		if (proxyIndex.isValid()) {
			rows.push_back(proxyIndex.row());
		}
	}
	selectionModel->setRows(std::move(rows));
	applying = false;
}

void SelectionScope::onSelectionChanged()
{
	capture();
}

void SelectionScope::onProxyReset()
{
	restore();
}

} // namespace Gui
} // namespace Lotte
