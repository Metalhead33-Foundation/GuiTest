#include <Lotte/Gui/Models/LteHierarchicalSelection.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

bool ItemIndexLess::operator()(const ItemIndex& left, const ItemIndex& right) const noexcept
{
	if (left.model() != right.model()) {
		return std::less<const AbstractItemModel*>()(left.model(), right.model());
	}
	if (left.row() != right.row()) return left.row() < right.row();
	if (left.column() != right.column()) return left.column() < right.column();
	return left.internalId() < right.internalId();
}

bool ItemSelectionModel::isSelected(const ItemIndex& index) const
{
	return index.isValid() && selectedIndexes.count(index) != 0;
}

void ItemSelectionModel::setSelected(const ItemIndex& index, bool selected)
{
	if (!index.isValid()) return;
	const bool changedNow = selected
		? selectedIndexes.insert(index).second
		: selectedIndexes.erase(index) != 0;
	if (changedNow) changed.emit();
}

void ItemSelectionModel::setIndexes(std::vector<ItemIndex> indexes)
{
	std::set<ItemIndex, ItemIndexLess> next;
	for (const ItemIndex& index : indexes) {
		if (index.isValid()) next.insert(index);
	}
	if (next == selectedIndexes) return;
	selectedIndexes = std::move(next);
	changed.emit();
}

void ItemSelectionModel::clear()
{
	if (selectedIndexes.empty()) return;
	selectedIndexes.clear();
	changed.emit();
}

std::vector<ItemIndex> ItemSelectionModel::indexes() const
{
	return std::vector<ItemIndex>(selectedIndexes.begin(), selectedIndexes.end());
}

HierarchicalSelectionScope::HierarchicalSelectionScope(
	std::shared_ptr<ItemSelectionModel> selection,
	std::shared_ptr<AbstractItemModel> model)
{
	setSelectionModel(std::move(selection));
	setModel(std::move(model));
}

HierarchicalSelectionScope::~HierarchicalSelectionScope() = default;

void HierarchicalSelectionScope::setSelectionModel(std::shared_ptr<ItemSelectionModel> value)
{
	selectionLink.disconnect();
	selectionModel = std::move(value);
	selectedPaths.clear();
	if (selectionModel) {
		selectionLink = Elv::Util::ScopedConnection<>(
			selectionModel->changed.connect([this] { onSelectionChanged(); }));
		capture();
	}
}

void HierarchicalSelectionScope::setModel(std::shared_ptr<AbstractItemModel> value)
{
	modelResetLink.disconnect();
	sourceModel = std::move(value);
	selectedPaths.clear();
	if (sourceModel) {
		modelResetLink = Elv::Util::ScopedConnection<>(
			sourceModel->modelReset.connect([this] { onModelReset(); }));
		capture();
	}
}

void HierarchicalSelectionScope::setProxy(std::shared_ptr<AbstractProxyModel> value)
{
	proxyResetLink.disconnect();
	observedProxy = std::move(value);
	selectedPaths.clear();
	if (observedProxy) {
		proxyResetLink = Elv::Util::ScopedConnection<>(
			observedProxy->modelReset.connect([this] { onModelReset(); }));
	}
	capture();
}

void HierarchicalSelectionScope::capture()
{
	if (applying || !selectionModel || !sourceModel) return;
	std::vector<Path> paths;
	for (const ItemIndex& selected : selectionModel->indexes()) {
		ItemIndex source = selected;
		if (observedProxy) {
			source = observedProxy->mapToSource(selected);
		}
		if (!source.isValid() || source.model() != sourceModel.get()) continue;
		Path path;
		ItemIndex current = source;
		while (current.isValid() && path.size() < 1024) {
			path.push_back(current);
			current = sourceModel->parent(current);
		}
		if (current.isValid()) continue; // a cycle or an absurd depth: do not remember it
		std::reverse(path.begin(), path.end());
		paths.push_back(std::move(path));
	}
	selectedPaths = std::move(paths);
}

void HierarchicalSelectionScope::restore()
{
	if (!selectionModel || !sourceModel) return;
	applying = true;
	std::vector<ItemIndex> restored;
	for (const Path& path : selectedPaths) {
		ItemIndex current;
		bool valid = true;
		for (const ItemIndex& step : path) {
			current = resolveStep(step, current);
			if (!current.isValid()) {
				valid = false;
				break;
			}
		}
		if (!valid) continue;
		if (observedProxy) {
			current = observedProxy->mapFromSource(current);
		}
		if (current.isValid()) {
			restored.push_back(current);
		}
	}
	selectionModel->setIndexes(std::move(restored));
	applying = false;
}

ItemIndex HierarchicalSelectionScope::resolveStep(const ItemIndex& step, const ItemIndex& parent) const
{
	if (!sourceModel) return {};
	if (step.internalId() != 0) {
		const int rows = sourceModel->rowCount(parent);
		for (int row = 0; row < rows; ++row) {
			const ItemIndex candidate = sourceModel->index(row, step.column(), parent);
			if (candidate.isValid() && candidate.internalId() == step.internalId()) {
				return candidate;
			}
		}
	}
	// A model without stable ids (or a new node) still maps by its parent-local position.
	return sourceModel->index(step.row(), step.column(), parent);
}

void HierarchicalSelectionScope::onSelectionChanged()
{
	capture();
}

void HierarchicalSelectionScope::onModelReset()
{
	restore();
}

} // namespace Gui
} // namespace Lotte
