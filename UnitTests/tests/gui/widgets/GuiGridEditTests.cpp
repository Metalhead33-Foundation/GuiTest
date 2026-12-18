/**
 * @file GuiGridEditTests.cpp
 * @brief `Grid`: cell editing and validation, clipboard and sort through the proxy.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteGrid.hpp>
#include <Lotte/Gui/Models/LteProxyModel.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief A small writable table model with header captions. */
class TestTable : public AbstractTableModel {
public:
	TestTable(std::vector<std::vector<std::string>> rows, std::vector<std::string> headers)
		: AbstractTableModel(int(headers.size())), rows_(std::move(rows)),
		  headers_(std::move(headers))
	{
	}
	int rowCount(const ItemIndex& parent = {}) const override
	{
		return parent.isValid() ? 0 : int(rows_.size());
	}
	ItemData data(const ItemIndex& index, ItemRole role) const override
	{
		if (role != ItemRole::Display && role != ItemRole::Edit) {
			return {};
		}
		if (!index.isValid() || index.row() < 0 || index.row() >= int(rows_.size())) {
			return {};
		}
		const std::vector<std::string>& row = rows_[std::size_t(index.row())];
		if (index.column() < 0 || index.column() >= int(row.size())) {
			return {};
		}
		return ItemData(row[std::size_t(index.column())]);
	}
	bool setData(const ItemIndex& index, ItemData value, ItemRole role) override
	{
		if (role != ItemRole::Edit || !isEditable || !index.isValid()) {
			return false;
		}
		if (index.row() < 0 || index.row() >= int(rows_.size())) {
			return false;
		}
		std::vector<std::string>& row = rows_[std::size_t(index.row())];
		if (index.column() < 0 || index.column() >= int(row.size())) {
			return false;
		}
		row[std::size_t(index.column())] = value.sortText();
		++writes;
		return true;
	}
	ItemFlags flags(const ItemIndex& index) const override
	{
		ItemFlags result = ItemFlag::Selectable | ItemFlag::Enabled;
		if (isEditable && index.column() >= 0
			&& (readOnlyColumns & (1u << std::min(index.column(), 30))) == 0) {
			result = result | ItemFlag::Editable;
		}
		return result;
	}
	std::string headerData(int section, ItemOrientation orientation, ItemRole role) const override
	{
		if (orientation != ItemOrientation::Horizontal || role != ItemRole::Display) {
			return {};
		}
		return section >= 0 && section < int(headers_.size()) ? headers_[std::size_t(section)]
															   : std::string();
	}

	std::vector<std::vector<std::string>> rows_;
	std::vector<std::string> headers_;
	bool isEditable = true;
	unsigned readOnlyColumns = 0;
	int writes = 0;
};

/** @brief Key event helper for the shortcut tests. */
KeyEvent characterKey(char character, KeyModifiers modifiers = 0)
{
	KeyEvent event;
	event.code = KeyCode::Unknown;
	event.character = static_cast<char32_t>(character);
	event.modifiers = modifiers;
	event.pressed = true;
	return event;
}

/** @brief A 3x3 editable grid at the origin. */
struct Fixture {
	std::shared_ptr<TestTable> model;
	std::shared_ptr<Grid> grid;

	Fixture()
	{
		model = std::make_shared<TestTable>(
			std::vector<std::vector<std::string>> { { "Alpha", "1", "first" },
				{ "Beta", "2", "second" }, { "Gamma", "3", "third" } },
			std::vector<std::string> { "Name", "Count", "Note" });
		grid = std::make_shared<Grid>();
		grid->setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(300.0f, 200.0f));
		grid->setModel(model);
	}
};

} // namespace

TEST_CASE("Grid editing writes through the model and cancel leaves it unchanged",
	"[gui][grid]")
{
	Fixture f;
	Grid& grid = *f.grid;
	int editedCount = 0;
	int cancelledCount = 0;
	ItemIndex lastEdited;
	grid.cellEdited.connect([&editedCount, &lastEdited](ItemIndex index) {
		++editedCount;
		lastEdited = index;
	});
	grid.editCancelled.connect([&cancelledCount](ItemIndex) { ++cancelledCount; });

	grid.setCurrentCell(0, 0);
	CHECK(grid.isCellEditable(0, 0));
	CHECK(grid.beginEdit());
	CHECK(grid.isEditing());
	CHECK(grid.editingIndex().isValid());
	CHECK(grid.editingIndex().row() == 0);
	CHECK(grid.editingIndex().column() == 0);
	// The whole value is selected, so typed text replaces it.
	grid.insertText("New");
	CHECK(grid.commitEdit());
	CHECK_FALSE(grid.isEditing());
	CHECK(f.model->rows_[0][0] == "New");
	CHECK(grid.cellText(0, 0) == "New");
	CHECK(editedCount == 1);
	CHECK(lastEdited.row() == 0);
	CHECK(grid.lastEditError().empty());

	// Cancel leaves the model exactly as it was.
	grid.setCurrentCell(0, 1);
	CHECK(grid.beginEdit());
	grid.insertText("9");
	CHECK(grid.isEditing());
	grid.cancelEdit();
	CHECK_FALSE(grid.isEditing());
	CHECK(f.model->rows_[0][1] == "1");
	CHECK(grid.cellText(0, 1) == "1");
	CHECK(cancelledCount == 1);
	CHECK(grid.lastEditError().empty());

	// Enter starts editing on an editable cell and commits while editing.
	grid.setCurrentCell(1, 0);
	CHECK(grid.keyPress(KeyEvent { KeyCode::Enter, 0, 0, true, false }));
	CHECK(grid.isEditing());
	grid.insertText("X");
	CHECK(grid.keyPress(KeyEvent { KeyCode::Enter, 0, 0, true, false }));
	CHECK_FALSE(grid.isEditing());
	CHECK(f.model->rows_[1][0] == "X");

	// Escape cancels an edit started with Enter.
	CHECK(grid.keyPress(KeyEvent { KeyCode::Enter, 0, 0, true, false }));
	CHECK(grid.isEditing());
	grid.insertText("Z");
	CHECK(grid.keyPress(KeyEvent { KeyCode::Escape, 0, 0, true, false }));
	CHECK_FALSE(grid.isEditing());
	CHECK(f.model->rows_[1][0] == "X");

	// A cell the model does not mark editable is not edited.
	f.model->readOnlyColumns = 1u << 2;
	grid.setCurrentCell(0, 2);
	CHECK_FALSE(grid.isCellEditable(0, 2));
	CHECK_FALSE(grid.beginEdit());
	CHECK_FALSE(grid.isEditing());
}

TEST_CASE("A refused commit keeps the grid editing and exposes the error", "[gui][grid]")
{
	Fixture f;
	Grid& grid = *f.grid;
	int rejectedCount = 0;
	grid.editRejected.connect([&rejectedCount](ItemIndex) { ++rejectedCount; });
	grid.setCellValidator([](const ItemIndex&, const std::string& value, std::string* error) {
		if (value == "bad") {
			if (error != nullptr) {
				*error = "must be a number";
			}
			return false;
		}
		return true;
	});

	grid.setCurrentCell(0, 0);
	CHECK(grid.beginEdit());
	grid.insertText("bad");
	CHECK_FALSE(grid.commitEdit());
	CHECK(grid.isEditing());
	CHECK(grid.lastEditError() == "must be a number");
	CHECK(rejectedCount == 1);
	CHECK(f.model->rows_[0][0] == "Alpha");

	// A valid value after a cancel commits cleanly and clears the error.
	grid.cancelEdit();
	CHECK_FALSE(grid.isEditing());
	CHECK(grid.lastEditError().empty());
	CHECK(grid.beginEdit());
	grid.insertText("7");
	CHECK(grid.commitEdit());
	CHECK(grid.lastEditError().empty());
	CHECK(f.model->rows_[0][0] == "7");

	// A model-side refusal is a rejection too.
	grid.setCurrentCell(0, 1);
	CHECK(grid.beginEdit());
	f.model->isEditable = false;
	grid.insertText("5");
	CHECK_FALSE(grid.commitEdit());
	CHECK(grid.isEditing());
	CHECK(grid.lastEditError() == "the model refused the value");
	CHECK(rejectedCount == 2);
	CHECK(f.model->rows_[0][1] == "1");
	grid.cancelEdit();

	// A model reset during an edit cancels it and clears the selection.
	f.model->isEditable = true;
	grid.setCurrentCell(0, 0);
	CHECK(grid.beginEdit());
	f.model->rows_.clear();
	f.model->modelReset();
	CHECK_FALSE(grid.isEditing());
	CHECK_FALSE(grid.currentCell().isValid());
}

TEST_CASE("Grid clipboard copies the selection with or without headers and pastes TSV",
	"[gui][grid]")
{
	Fixture f;
	Grid& source = *f.grid;
	source.setSelectionMode(SelectionMode::MultiExtended);
	CHECK(source.copySelection().empty());
	source.selectRange(GridCell { 0, 0 }, GridCell { 1, 1 });
	CHECK(source.copySelection(false) == "Alpha\t1\nBeta\t2");
	CHECK(source.copySelection(true) == "Name\tCount\nAlpha\t1\nBeta\t2");

	// Host clipboard callbacks, like TextInput's.
	std::string clipboard;
	source.setClipboard([&clipboard] { return clipboard; },
		[&clipboard](std::string_view text) { clipboard = std::string(text); });
	CHECK(source.copySelection(false) == "Alpha\t1\nBeta\t2");
	CHECK(clipboard == "Alpha\t1\nBeta\t2");

	// Control+C and Control+V go through the same path.
	auto model = std::make_shared<TestTable>(
		std::vector<std::vector<std::string>>(3, std::vector<std::string>(3, "x")),
		std::vector<std::string> { "Name", "Count", "Note" });
	Grid target;
	target.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(300.0f, 200.0f));
	target.setModel(model);
	target.setClipboard([&clipboard] { return clipboard; },
		[&clipboard](std::string_view text) { clipboard = std::string(text); });
	target.setCurrentCell(0, 0);
	CHECK(target.keyPress(characterKey('v', static_cast<KeyModifiers>(KeyModifier::Control))));
	CHECK(model->rows_[0][0] == "Alpha");
	CHECK(model->rows_[0][1] == "1");
	CHECK(model->rows_[1][0] == "Beta");
	CHECK(model->rows_[1][1] == "2");
	CHECK(model->rows_[0][2] == "x");

	// Pasting starts at the selection's top-left corner and skips read-only cells.
	target.setCurrentCell(1, 1);
	CHECK(target.pasteText("One\tTwo\nThree\tFour"));
	CHECK(model->rows_[1][1] == "One");
	CHECK(model->rows_[1][2] == "Two");
	CHECK(model->rows_[2][1] == "Three");
	CHECK(model->rows_[2][2] == "Four");

	model->readOnlyColumns = 1u << 1;
	model->rows_[0][0] = "old0";
	model->rows_[0][1] = "old1";
	target.setCurrentCell(0, 0);
	CHECK(target.pasteText("new0\tnew1"));
	CHECK(model->rows_[0][0] == "new0");
	CHECK(model->rows_[0][1] == "old1");
	// Without a reader the clipboard paste reports that there was nothing to paste.
	Grid bare;
	CHECK_FALSE(bare.pasteFromClipboard());
}

TEST_CASE("Grid sorting goes through the proxy and the current cell follows its item",
	"[gui][grid]")
{
	auto model = std::make_shared<TestTable>(
		std::vector<std::vector<std::string>> { { "Beta", "2" }, { "Alpha", "1" },
			{ "Delta", "4" }, { "Gamma", "3" } },
		std::vector<std::string> { "Name", "Count" });
	auto proxy = std::make_shared<SortFilterProxyModel>();
	proxy->setSourceModel(model);
	Grid grid;
	grid.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(300.0f, 200.0f));
	grid.setModel(proxy);
	CHECK(grid.rowCount() == 4);
	// The proxy sorts ascending on column 0 from the start: Alpha, Beta, Delta, Gamma.
	CHECK(grid.cellText(0, 0) == "Alpha");
	grid.setCurrentCell(1, 0);
	CHECK(grid.cellText(grid.currentCell().row, 0) == "Beta");

	// Sorting by another column reorders through the proxy and the cell follows its item.
	grid.sortByColumn(1);
	CHECK(proxy->sortColumn() == 1);
	CHECK(proxy->sortOrder() == SortFilterProxyModel::SortOrder::Ascending);
	// Counts ascending: Alpha(1), Beta(2), Gamma(3), Delta(4).
	CHECK(grid.cellText(0, 0) == "Alpha");
	CHECK(grid.currentCell().row == 1);
	CHECK(grid.cellText(grid.currentCell().row, 0) == "Beta");

	// A second call on the same column toggles descending: Delta, Gamma, Beta, Alpha.
	grid.sortByColumn(1);
	CHECK(proxy->sortOrder() == SortFilterProxyModel::SortOrder::Descending);
	CHECK(grid.cellText(0, 0) == "Delta");
	CHECK(grid.currentCell().row == 2);
	CHECK(grid.cellText(grid.currentCell().row, 0) == "Beta");

	// Filtering keeps the current cell on its item while it is visible...
	proxy->setSortColumn(0);
	proxy->setFilterText("ta");
	CHECK(grid.rowCount() == 2);
	CHECK(grid.currentCell().isValid());
	CHECK(grid.cellText(grid.currentCell().row, 0) == "Beta");
	// ...and clears it when the item is filtered out.
	proxy->setFilterText("zz");
	CHECK(grid.rowCount() == 0);
	CHECK_FALSE(grid.currentCell().isValid());
	CHECK_FALSE(grid.selectionRange().isValid());
}
