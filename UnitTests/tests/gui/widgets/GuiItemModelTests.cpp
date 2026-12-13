/**
 * @file GuiItemModelTests.cpp
 * @brief The model/index/role contract, the compatibility row source and the proxy mapping.
 *
 * The tests pin the things a view relies on rather than the storage: an invalid index is the root,
 * a flat index carries a stable row id, a role is one closed value type, and a source signal
 * reaches a widget that has subscribed through `ListBox::setModel()`.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LteListView.hpp>
#include <Lotte/Gui/Controls/LteTreeView.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Lotte/Gui/Models/LteHierarchicalSelection.hpp>
#include <Lotte/Gui/Models/LteProxyModel.hpp>
#include <Lotte/Gui/Models/LteSelectionModel.hpp>
#include <Lotte/Gui/Models/LteSelectionScope.hpp>
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Lotte::Gui;

/// @brief A flat model that can change its row count and emit the matching signal.
class MutableModel : public AbstractListModel {
public:
	int rows = 3;
	std::vector<std::string> values { "zero", "one", "two" };
	int resets = 0;

	MutableModel()
	{
		modelReset.connect([this] { ++resets; });
	}

	int rowCount(const ItemIndex& parent = {}) const override { return parent.isValid() ? 0 : rows; }
	ItemData data(const ItemIndex& index, ItemRole role = ItemRole::Display) const override
	{
		if (!index.isValid() || role != ItemRole::Display || index.row() >= int(values.size())) {
			return {};
		}
		return values[std::size_t(index.row())];
	}

	void setRows(int count)
	{
		rows = count;
		modelReset.emit();
	}

	void append(std::string value)
	{
		values.push_back(std::move(value));
		const int index = rows++;
		rowsInserted.emit(ItemIndex(), index, index);
	}
};

/// @brief The old row-source interface still works after the inheritance change.
class LegacyModel : public ItemModel {
public:
	int count() const override { return 1; }
	std::string text(int) const override { return "legacy"; }
	std::vector<std::string> cells(int) const override { return { "legacy", "42" }; }
};

} // namespace

TEST_CASE("An item index names its model, row, column and stable id", "[gui][model][index]")
{
	StringTableModel table(2);
	table.setRows({ { "Alice", "1" }, { "Bob", "2" } });
	REQUIRE(table.rowCount() == 2);
	REQUIRE(table.columnCount() == 2);

	const ItemIndex bob = table.index(1, 0);
	REQUIRE(bob.isValid());
	CHECK(bob.model() == &table);
	CHECK(bob.row() == 1);
	CHECK(bob.column() == 0);
	CHECK(bob.data().text() == "Bob");
	CHECK(bob.parent() == ItemIndex());
	CHECK(bob.sibling(0, 1).data().text() == "1");
	CHECK_FALSE(bob.sibling(9, 0).isValid());
	CHECK(table.index(-1, 0) == ItemIndex());
	CHECK(table.index(0, 2) == ItemIndex());

	// The flags are a bitmask, not an enum with one value.
	CHECK(hasItemFlag(bob.flags(), ItemFlag::Selectable));
	CHECK(hasItemFlag(bob.flags(), ItemFlag::Enabled));
}

TEST_CASE("Role data has a small closed value type", "[gui][model][role]")
{
	StringTableModel table(1);
	table.setRows({ { "text" } });
	const ItemIndex cell = table.index(0, 0);
	CHECK(cell.data(ItemRole::Display).isText());
	CHECK(cell.data(ItemRole::Display).text() == "text");
	CHECK(cell.data(ItemRole::ToolTip).text() == "text");
	CHECK_FALSE(cell.data(ItemRole::Decoration).isValid());
	CHECK_FALSE(ItemData(CheckState::Checked).isText());
	CHECK(ItemData(CheckState::Checked).number() == 1.0);
	CHECK(ItemData(12).isNumeric());
	CHECK(ItemData(12).number() == 12.0);
	CHECK(ItemData(12).sortText() == "12");
	CHECK_FALSE(ItemData("12").isNumeric());
}


TEST_CASE("The compatibility ItemModel is an AbstractItemModel", "[gui][model][compat]")
{
	auto model = std::make_shared<LegacyModel>();
	ListBox list;
	list.setModel(model);
	REQUIRE(list.itemCount() == 1);
	CHECK(list.itemText(0) == "legacy");

	const ItemIndex index = model->index(0, 1);
	REQUIRE(index.isValid());
	CHECK(index.data().text() == "42");

	// A compatibility model's icon, height and cells still map to roles.
	CHECK_FALSE(model->index(0, 0).data(ItemRole::Decoration).icon().visible());
	CHECK(model->index(0, 0).data(ItemRole::SizeHint).number() == 0.0);
}

TEST_CASE("A model reset re-clamps a subscribed list", "[gui][model][signal]")
{
	auto model = std::make_shared<MutableModel>();
	ListBox list;
	list.setModel(model);
	list.setCurrentIndex(2);
	CHECK(list.currentIndex() == 2);

	model->append("three");
	CHECK(list.itemCount() == 4);
	CHECK(list.itemText(3) == "three");

	model->setRows(1);
	CHECK(model->resets == 1);
	CHECK(list.itemCount() == 1);
	CHECK(list.currentIndex() == 0);

	model->setRows(0);
	CHECK(list.itemCount() == 0);
	CHECK(list.currentIndex() == -1);
}

TEST_CASE("A list view reads cells and headers from a table model", "[gui][model][listview]")
{
	auto model = std::make_shared<StringTableModel>(2);
	model->setRows({ { "A", "1" }, { "B", "2" } });
	ListView view;
	view.setColumns({ { "Name", 80.0f, LabelAlign::Left },
					  { "Count", 50.0f, LabelAlign::Right } });
	view.setModel(model);
	CHECK(view.itemCount() == 2);
	CHECK(view.cellText(0, 0) == "A");
	CHECK(view.cellText(1, 1) == "2");
	CHECK(view.itemText(0) == "A");

	model->setRows({ { "C", "3" } });
	CHECK(view.itemCount() == 1);
	CHECK(view.cellText(0, 0) == "C");
}

TEST_CASE("A combo box can display a model column", "[gui][model][combo]")
{
	auto model = std::make_shared<StringTableModel>(2);
	model->setRows({ { "Alpha", "1" }, { "Beta", "2" } });
	ComboBox combo;
	combo.setModel(model, 1);
	CHECK(combo.itemCount() == 2);
	CHECK(combo.itemText(0) == "1");
	CHECK(combo.itemText(1) == "2");
	combo.setCurrentIndex(0);
	CHECK(combo.currentIndex() == 0);
	CHECK(combo.currentText() == "1");
	combo.setModelColumn(0);
	CHECK(combo.currentText() == "Alpha");
}

TEST_CASE("A sort/filter proxy maps both directions", "[gui][model][proxy]")
{
	auto source = std::make_shared<StringTableModel>(1);
	source->setRows({ { "Bravo" }, { "Alpha" }, { "Charlie" }, { "Amber" } });
	SortFilterProxyModel proxy;
	proxy.setSourceModel(source);
	REQUIRE(proxy.rowCount() == 4);

	proxy.setSortOrder(SortFilterProxyModel::SortOrder::Ascending);
	CHECK(proxy.index(0, 0).data().text() == "Alpha");
	CHECK(proxy.index(3, 0).data().text() == "Charlie");
	CHECK(proxy.mapToSource(proxy.index(0, 0)).row() == 1);

	proxy.setFilterText("am");
	REQUIRE(proxy.rowCount() == 1);
	CHECK(proxy.index(0, 0).data().text() == "Amber");
	CHECK(proxy.mapToSource(proxy.index(0, 0)).row() == 3);
	CHECK(proxy.mapFromSource(source->index(0, 0)) == ItemIndex());
	CHECK(proxy.mapFromSource(source->index(3, 0)) == proxy.index(0, 0));

	int resets = 0;
	proxy.modelReset.connect([&resets] { ++resets; });
	source->setRows({ { "Amber" }, { "Zulu" } });
	CHECK(resets == 1);
	CHECK(proxy.rowCount() == 1);
	CHECK(proxy.index(0, 0).data().text() == "Amber");
}


TEST_CASE("A selection scope follows a source item through a proxy sort", "[gui][selection][proxy]")
{
	auto source = std::make_shared<StringTableModel>(1);
	source->setRows({ { "C" }, { "A" }, { "B" } });
	auto proxy = std::make_shared<SortFilterProxyModel>();
	proxy->setSourceModel(source);
	proxy->setSortOrder(SortFilterProxyModel::SortOrder::Descending);
	ListBox list;
	list.setModel(proxy);
	auto selection = std::make_shared<SelectionModel>();
	list.setSelectionModel(selection);
	SelectionScope scope(selection, proxy);

	// Proxy row 0 is source row 0 ("C").
	list.setSelected(0, true);
	REQUIRE(selection->isSelected(0));
	REQUIRE(scope.sourceIndexes().size() == 1u);
	CHECK(scope.sourceIndexes().front().row() == 0);

	// Sorting moves C to the end; the row number changes, the source item does not.
	proxy->setSortOrder(SortFilterProxyModel::SortOrder::Ascending);
	CHECK(list.itemText(0) == "A");
	CHECK(list.itemText(2) == "C");
	CHECK(list.isSelected(2));
	CHECK_FALSE(list.isSelected(0));
	CHECK(selection->indices() == std::vector<int>{ 2 });
	CHECK(scope.sourceIndexes().front().row() == 0);

	// Descending returns C to the front and the selection follows it back.
	proxy->setSortOrder(SortFilterProxyModel::SortOrder::Descending);
	CHECK(list.isSelected(0));
	CHECK(list.itemText(0) == "C");
}

TEST_CASE("A hierarchical selection scope remembers full parent chains", "[gui][selection][hierarchy]")
{
	auto a = StringTreeNode::make("A");
	auto a1 = StringTreeNode::make("A1");
	auto a2 = StringTreeNode::make("A2");
	a->children = { a1, a2 };
	auto b = StringTreeNode::make("B");
	auto model = std::make_shared<StringTreeModel>(
		std::vector<std::shared_ptr<StringTreeNode>> { a, b });

	auto selection = std::make_shared<ItemSelectionModel>();
	HierarchicalSelectionScope scope(selection, model);
	const ItemIndex aIndex = model->index(0, 0);
	const ItemIndex a1Index = model->index(0, 0, aIndex);
	const ItemIndex bIndex = model->index(1, 0);
	REQUIRE(a1Index.isValid());
	REQUIRE(bIndex.isValid());

	selection->setIndexes({ a1Index, bIndex });
	REQUIRE(scope.sourcePaths().size() == 2);
	// The child's path is [A, A1], not a bare row number.
	const auto childPath = std::find_if(scope.sourcePaths().begin(), scope.sourcePaths().end(),
		[&](const HierarchicalSelectionScope::Path& path) { return path.size() == 2; });
	REQUIRE(childPath != scope.sourcePaths().end());
	CHECK(childPath->front().internalId() == aIndex.internalId());
	CHECK(childPath->back().internalId() == a1Index.internalId());

	// Reordering the roots keeps the node identities. The selection has to follow A1 and B to
	// their new rows, which only a parent-chain scope can do.
	model->setRoots(std::vector<std::shared_ptr<StringTreeNode>> { b, a });
	const ItemIndex movedA = model->index(1, 0);
	const ItemIndex movedA1 = model->index(0, 0, movedA);
	const ItemIndex movedB = model->index(0, 0);
	REQUIRE(movedA1.isValid());
	REQUIRE(movedB.isValid());

	const std::vector<ItemIndex> selected = selection->indexes();
	CHECK(selected.size() == 2);
	CHECK(selection->isSelected(movedA1));
	CHECK(selection->isSelected(movedB));
	CHECK_FALSE(selection->isSelected(model->index(1, 0, movedA))); // A2 is still unselected
}

TEST_CASE("A tree preserves node identity across a source reset", "[gui][tree][model]")
{
	auto root = StringTreeNode::make("root");
	auto child = StringTreeNode::make("child");
	root->children = { child };
	auto model = std::make_shared<StringTreeModel>(std::vector<std::shared_ptr<StringTreeNode>> { root });

	const ItemIndex rootIndex = model->index(0, 0);
	const ItemIndex childIndex = model->index(0, 0, rootIndex);
	REQUIRE(rootIndex.isValid());
	REQUIRE(childIndex.isValid());
	CHECK(childIndex.parent() == rootIndex);
	CHECK(childIndex.data().text() == "child");

	TreeView tree;
	tree.setModel(model);
	CHECK(tree.model() == model);
	tree.setExpanded(tree.nodeAt(0), true);
	REQUIRE(tree.visibleNodeCount() == 2u);
	TreeNode* const rootNode = tree.nodeAt(0);
	TreeNode* const childNode = tree.nodeAt(1);

	// The same source node keeps its ItemIndex id, so the adapter keeps the TreeNode and the
	// expanded state instead of rebuilding a fresh tree.
	model->setRoots({ root });
	REQUIRE(tree.visibleNodeCount() == 2u);
	CHECK(tree.nodeAt(0) == rootNode);
	CHECK(tree.nodeAt(1) == childNode);
	CHECK(tree.isExpanded(rootNode));

	// A genuinely new source node gets a new TreeNode.
	auto replacement = StringTreeNode::make("replacement");
	model->setRoots({ replacement });
	REQUIRE(tree.visibleNodeCount() == 1u);
	CHECK(tree.nodeAt(0)->text == "replacement");
	CHECK(tree.nodeAt(0) != rootNode);

	// Manual roots detach the model again.
	tree.setRoots({ TreeNode::make("manual") });
	CHECK_FALSE(tree.model());
	CHECK(tree.nodeAt(0)->text == "manual");
}
