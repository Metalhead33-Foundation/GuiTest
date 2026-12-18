/**
 * @file GuiGridTests.cpp
 * @brief `Grid` geometry, virtual model access, selection, keyboard, freezing and autosize.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteGrid.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that records what the grid drew. */
class Recorder : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	void render(const ColouredQuad& quad) override { quads.push_back(quad); }
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad&) override {}
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

/** @brief A small writable table model with header captions and call counters. */
class TestTable : public AbstractTableModel {
public:
	TestTable(std::vector<std::vector<std::string>> rows, std::vector<std::string> headers)
		: AbstractTableModel(int(headers.size())), rows_(std::move(rows)),
		  headers_(std::move(headers))
	{
	}
	int rowCount(const ItemIndex& parent = {}) const override
	{
		if (parent.isValid()) {
			return 0;
		}
		++rowCountCalls;
		return int(rows_.size());
	}
	ItemData data(const ItemIndex& index, ItemRole role) const override
	{
		++dataCalls;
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
	mutable int dataCalls = 0;
	mutable int rowCountCalls = 0;
	int writes = 0;
};

/** @brief A 3x3 grid at the origin. */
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

TEST_CASE("A grid is virtual: it asks the model only for what it draws", "[gui][grid]")
{
	auto model = std::make_shared<TestTable>(
		std::vector<std::vector<std::string>>(1000, { "text", "1", "note", "extra" }),
		std::vector<std::string> { "A", "B", "C", "D" });
	Grid grid;
	grid.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(220.0f, 100.0f));
	grid.setModel(model);
	// Header 24, row 22 -> three rows fit; two 100-pixel columns fit in 220.
	CHECK(grid.rowCount() == 1000);
	CHECK(grid.pageRows() == 3);
	CHECK(grid.visibleRowCount() == 3);
	CHECK(grid.visibleColumnCount() == 2);

	model->dataCalls = 0;
	Recorder recorder;
	grid.render(recorder);
	// Twelve cells (the edge row and column are partially visible) and two header captions,
	// not 1000 x 4 cells.
	CHECK(model->dataCalls > 0);
	CHECK(model->dataCalls <= 16);

	// Scrolling one row asks about the next row instead of re-reading the model.
	grid.setTopRow(1);
	CHECK(grid.cellText(1, 0) == "text");
	glm::fvec2 topLeft(0.0f);
	glm::fvec2 bottomRight(0.0f);
	CHECK(grid.cellRect(1, 0, topLeft, bottomRight));
	CHECK(topLeft.y == Catch::Approx(24.0f));
}

TEST_CASE("Grid geometry: header, uniform rows, columns and hit testing", "[gui][grid]")
{
	Fixture f;
	Grid& grid = *f.grid;
	grid.setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(210.0f, 120.0f));
	grid.setColumnWidth(0, 60.0f);

	glm::fvec2 a(0.0f);
	glm::fvec2 b(0.0f);
	// Local rectangle: column 0 is 60 wide, column 1 100, header 24, rows 22.
	REQUIRE(grid.cellRect(1, 1, a, b));
	CHECK(a == glm::fvec2(60.0f, 46.0f));
	CHECK(b == glm::fvec2(160.0f, 68.0f));
	// Column 2 starts at 160, inside the 200-pixel widget, so it is partially visible.
	REQUIRE(grid.cellRect(2, 2, a, b));
	CHECK(a == glm::fvec2(160.0f, 68.0f));
	CHECK(b == glm::fvec2(260.0f, 90.0f));
	// A cell below the visible rows is not in the view.
	CHECK_FALSE(grid.cellRect(5, 0, a, b));
	CHECK(a == glm::fvec2(0.0f));

	REQUIRE(grid.headerRect(1, a, b));
	CHECK(a == glm::fvec2(60.0f, 0.0f));
	CHECK(b == glm::fvec2(160.0f, 24.0f));

	CHECK(grid.cellAt(glm::fvec2(70.0f, 50.0f)) == (GridCell { 1, 1 }));
	CHECK(grid.cellAt(glm::fvec2(190.0f, 80.0f)) == (GridCell { 2, 2 }));
	CHECK_FALSE(grid.cellAt(glm::fvec2(5.0f, 10.0f)).isValid());
	CHECK_FALSE(grid.cellAt(glm::fvec2(5.0f, 150.0f)).isValid());
	// The offset is a widget-local point, as for every widget's click handling.
	CHECK(grid.cellAt(glm::fvec2(65.0f, 25.0f)) == (GridCell { 0, 1 }));
}

TEST_CASE("Grid selection is a cell and, in MultiExtended, a rectangle", "[gui][grid]")
{
	Fixture f;
	Grid& grid = *f.grid;
	grid.setCurrentCell(0, 0);
	CHECK(grid.currentCell() == (GridCell { 0, 0 }));
	CHECK(grid.selectionRange() == (GridRange { 0, 0, 0, 0 }));

	grid.setSelectionMode(SelectionMode::MultiExtended);
	grid.selectCell(0, 0);
	grid.selectCell(1, 1, true);
	CHECK(grid.selectionRange() == (GridRange { 0, 0, 1, 1 }));
	CHECK(grid.isCellSelected(0, 0));
	CHECK(grid.isCellSelected(1, 0));
	CHECK(grid.isCellSelected(0, 1));
	CHECK_FALSE(grid.isCellSelected(2, 2));

	// Shift+right grows from the anchor; a plain left collapses the rectangle.
	grid.setCurrentCell(1, 1);
	grid.setSelectionMode(SelectionMode::MultiExtended);
	grid.selectCell(0, 0);
	grid.selectCell(1, 1, true);
	KeyEvent right;
	right.code = KeyCode::Right;
	right.modifiers = static_cast<KeyModifiers>(KeyModifier::Shift);
	CHECK(grid.keyPress(right));
	CHECK(grid.currentCell() == (GridCell { 1, 2 }));
	CHECK(grid.selectionRange() == (GridRange { 0, 0, 1, 2 }));

	KeyEvent left;
	left.code = KeyCode::Left;
	CHECK(grid.keyPress(left));
	CHECK(grid.currentCell() == (GridCell { 1, 1 }));
	CHECK(grid.selectionRange() == (GridRange { 1, 1, 1, 1 }));

	// Out-of-range selection clears, like a list.
	grid.setCurrentCell(99, 99);
	CHECK_FALSE(grid.currentCell().isValid());
	CHECK_FALSE(grid.selectionRange().isValid());

	// NoSelection keeps a current cell but empties the range.
	grid.setSelectionMode(SelectionMode::One);
	grid.setCurrentCell(2, 2);
	grid.setSelectionMode(SelectionMode::NoSelection);
	CHECK(grid.currentCell() == (GridCell { 2, 2 }));
	CHECK_FALSE(grid.selectionRange().isValid());
	CHECK_FALSE(grid.isCellSelected(2, 2));
}

TEST_CASE("Grid keyboard navigation scrolls the current cell into view", "[gui][grid]")
{
	auto model = std::make_shared<TestTable>(
		std::vector<std::vector<std::string>>(20, { "text", "1" }),
		std::vector<std::string> { "A", "B" });
	Grid grid;
	grid.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 90.0f));
	grid.setModel(model);
	// Body 66 -> three rows of 22.
	CHECK(grid.pageRows() == 3);
	grid.setCurrentCell(0, 0);
	CHECK(grid.topRow() == 0);

	CHECK(grid.keyPress(KeyEvent { KeyCode::Down, 0, 0, true, false }));
	CHECK(grid.currentCell() == (GridCell { 1, 0 }));
	CHECK(grid.keyPress(KeyEvent { KeyCode::End, 0, 0, true, false }));
	CHECK(grid.currentCell() == (GridCell { 1, 1 }));
	CHECK(grid.keyPress(KeyEvent { KeyCode::Home, 0, 0, true, false }));
	CHECK(grid.currentCell() == (GridCell { 1, 0 }));

	// PageDown moves by the visible rows and scrolls with the selection.
	CHECK(grid.keyPress(KeyEvent { KeyCode::PageDown, 0, 0, true, false }));
	CHECK(grid.currentCell() == (GridCell { 4, 0 }));
	CHECK(grid.topRow() == 2);
	CHECK(grid.keyPress(KeyEvent { KeyCode::PageUp, 0, 0, true, false }));
	CHECK(grid.currentCell() == (GridCell { 1, 0 }));
	CHECK(grid.topRow() == 1);

	// Control+End goes to the last cell and clamps the scroll so the last page shows.
	CHECK(grid.keyPress(KeyEvent { KeyCode::End, 0,
		static_cast<KeyModifiers>(KeyModifier::Control), true, false }));
	CHECK(grid.currentCell() == (GridCell { 19, 1 }));
	CHECK(grid.topRow() == 17);
	glm::fvec2 a(0.0f);
	glm::fvec2 b(0.0f);
	CHECK(grid.cellRect(19, 1, a, b));
	CHECK_FALSE(grid.cellRect(0, 0, a, b));

	// The wheel scrolls three rows per notch and stops at the top.
	CHECK(grid.onWheel(1.0f, glm::fvec2(10.0f, 40.0f)));
	CHECK(grid.topRow() == 14);
	CHECK(grid.onWheel(-1.0f, glm::fvec2(10.0f, 40.0f)));
	CHECK(grid.topRow() == 17);
}

TEST_CASE("Grid frozen rows and columns stay pinned while the rest scrolls", "[gui][grid]")
{
	auto model = std::make_shared<TestTable>(
		std::vector<std::vector<std::string>>(10, { "0", "1", "2", "3", "4", "5" }),
		std::vector<std::string> { "A", "B", "C", "D", "E", "F" });
	Grid grid;
	grid.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 160.0f));
	grid.setModel(model);
	grid.setColumnWidth(0, 50.0f);
	grid.setFrozenRows(1);
	grid.setFrozenColumns(1);
	CHECK(grid.frozenRows() == 1);
	CHECK(grid.frozenColumns() == 1);
	// Body 136: one frozen row plus five scrolling rows; the 150-pixel band fits one 100-pixel
	// scrolling column.
	CHECK(grid.pageRows() == 5);
	CHECK(grid.visibleRowCount() == 6);
	CHECK(grid.visibleColumnCount() == 2);

	grid.setTopRow(3);
	grid.setLeftColumn(2);
	glm::fvec2 a(0.0f);
	glm::fvec2 b(0.0f);
	// Row 0 and column 0 are pinned.
	REQUIRE(grid.cellRect(0, 0, a, b));
	CHECK(a == glm::fvec2(0.0f, 24.0f));
	CHECK(b == glm::fvec2(50.0f, 46.0f));
	// The first scrolling cell: column 2 starts after the 50-pixel frozen column, row 3 under
	// the header and the frozen row.
	REQUIRE(grid.cellRect(3, 2, a, b));
	CHECK(a == glm::fvec2(50.0f, 46.0f));
	CHECK(b == glm::fvec2(150.0f, 68.0f));
	// A frozen row with a scrolling column and vice versa both resolve.
	CHECK(grid.cellRect(0, 2, a, b));
	CHECK(a.y == Catch::Approx(24.0f));
	CHECK(grid.cellRect(3, 0, a, b));
	CHECK(a.x == Catch::Approx(0.0f));
	// A scrolling row above `top` is not in the view.
	CHECK_FALSE(grid.cellRect(1, 2, a, b));

	CHECK(grid.cellAt(glm::fvec2(60.0f, 50.0f)) == (GridCell { 3, 2 }));
	// ensureCellVisible moves the scroll bands so the cell appears.
	grid.ensureCellVisible(0, 5);
	CHECK(grid.leftColumn() == 5);
	grid.setLeftColumn(1);
	grid.ensureCellVisible(9, 0);
	CHECK(grid.topRow() == 5);
	// A frozen cell is always visible and does not scroll the view; top never enters the
	// frozen band.
	grid.setTopRow(0);
	CHECK(grid.topRow() == 1);
	grid.ensureCellVisible(0, 0);
	CHECK(grid.topRow() == 1);
}

TEST_CASE("Grid click, drag, double click and header click do what they say", "[gui][grid]")
{
	Fixture f;
	Grid& grid = *f.grid;
	grid.setSelectionMode(SelectionMode::MultiExtended);
	int headerColumn = -1;
	grid.headerClicked.connect([&headerColumn](int column) { headerColumn = column; });
	int sortColumn = -1;
	bool sortedAscending = false;
	grid.sortChanged.connect([&sortColumn, &sortedAscending](int column, bool ascending) {
		sortColumn = column;
		sortedAscending = ascending;
	});

	// Press inside cell (1, 2): columns are 100 wide, header 24, rows 22.
	CHECK(grid.onClick(glm::fvec2(210.0f, 56.0f), 0, 1, 1));
	CHECK(grid.currentCell() == (GridCell { 1, 2 }));
	// Dragging to row 2, column 1 extends the rectangle from the press anchor.
	grid.onPointerMove(glm::fvec2(110.0f, 80.0f));
	CHECK(grid.currentCell() == (GridCell { 2, 1 }));
	CHECK(grid.selectionRange() == (GridRange { 1, 1, 2, 2 }));
	CHECK(grid.onClick(glm::fvec2(110.0f, 80.0f), 0, 0, 1));
	// After the release a move no longer extends.
	grid.onPointerMove(glm::fvec2(10.0f, 30.0f));
	CHECK(grid.currentCell() == (GridCell { 2, 1 }));

	// The header strip presses select the column's header and sort it, toggling direction.
	CHECK(grid.onClick(glm::fvec2(110.0f, 10.0f), 0, 1, 1));
	CHECK(headerColumn == 1);
	CHECK(sortColumn == 1);
	CHECK(sortedAscending);
	CHECK(grid.sortColumn() == 1);
	CHECK(grid.sortAscending());
	CHECK(grid.onClick(glm::fvec2(110.0f, 10.0f), 0, 1, 1));
	CHECK_FALSE(grid.sortAscending());

	// A double click on an editable cell starts editing.
	CHECK(grid.onClick(glm::fvec2(10.0f, 30.0f), 0, 1, 2));
	CHECK(grid.isEditing());
	grid.cancelEdit();
}

TEST_CASE("Grid autosize samples the header and the visible rows through the measurer",
	"[gui][grid]")
{
	auto model = std::make_shared<TestTable>(
		std::vector<std::vector<std::string>>(100, { "Alpha", "1" }),
		std::vector<std::string> { "Name", "Count" });
	Grid grid;
	grid.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 100.0f));
	grid.setModel(model);
	CHECK_FALSE(grid.autoSizeColumn(0));

	int measureCalls = 0;
	grid.setTextMeasurer([&measureCalls](const std::string& text,
							 const Lotte::Text::TextAttributes&) {
		++measureCalls;
		return glm::fvec2(float(text.size()) * 10.0f, 16.0f);
	});
	CHECK(grid.autoSizeColumn(0));
	// Header "Name" is 40; the three visible rows are 50 each -> 50 + 12 padding.
	CHECK(grid.columnWidth(0) == Catch::Approx(62.0f));
	// Four measurements (header + three rows), not a hundred rows.
	CHECK(measureCalls == 4);
	// A different column gets its own answer from its own texts.
	measureCalls = 0;
	CHECK(grid.autoSizeColumn(1));
	CHECK(measureCalls == 4);
	CHECK(grid.columnWidth(1) == Catch::Approx(62.0f));

	grid.autoSizeColumns();
	CHECK(grid.columnWidth(0) == Catch::Approx(62.0f));
	CHECK(grid.columnWidth(1) == Catch::Approx(62.0f));
}
