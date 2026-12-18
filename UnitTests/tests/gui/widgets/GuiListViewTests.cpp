/**
 * @file GuiListViewTests.cpp
 * @brief `ListView`: columns, the header strip and the geometry a second row engine would get wrong.
 *
 * The view is a list with two overrides, so the tests are about the *seam*: the header is a strip the
 * list's arithmetic has to know about (`visibleCount`, `rowRect`, `indexAt`), a column is a width
 * plus whatever is left, and a row's text is its first cell. The selection itself is inherited and is
 * covered by `GuiListSelectionTests.cpp` - there is no second policy here to test.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Controls/LteListView.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/// @brief Renderer that records what the widget drew.
class Recorder : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	std::vector<ColouredTexturedQuad> textured;
	void render(const ColouredQuad& target) override { quads.push_back(target); }
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad& target) override { textured.push_back(target); }
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

/// @brief A view of three columns - one of them filling - and three rows, inside a 200x200 box.
void setup(ListView& view)
{
	ListViewColumn name;
	name.caption = "Name";
	name.width = 80.0f;
	ListViewColumn count;
	count.caption = "Count";
	count.width = 40.0f;
	count.align = LabelAlign::Right;
	ListViewColumn note;
	note.caption = "Note";
	note.width = 0.0f;   // fills whatever is left
	view.setColumns({ name, count, note });
	view.setRows({ { "Alpha", "1", "first" }, { "Beta", "2", "second" }, { "Gamma", "3", "third" } });
	view.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 200.0f));
}

} // namespace

TEST_CASE("A list view lays its columns out from the rows' own left edge", "[gui][listview]")
{
	ListView view;
	setup(view);
	REQUIRE(view.columnCount() == 3);

	// The rows start after the frame's band and the content padding, so the first column does too.
	const glm::fvec4 border = view.frameBorders();
	const glm::fvec2 padding = view.listBoxStyle().contentPadding;
	const float start = border.x + padding.x;
	const float end = 200.0f - border.z - padding.x;

	float left = 0.0f;
	float right = 0.0f;
	view.columnRect(0, left, right);
	CHECK(left == Catch::Approx(start));
	CHECK(right == Catch::Approx(start + 80.0f));

	view.columnRect(1, left, right);
	CHECK(left == Catch::Approx(start + 80.0f));
	CHECK(right == Catch::Approx(start + 120.0f));

	// The column that asked for no width takes the rest, and stops at the rows' right edge.
	view.columnRect(2, left, right);
	CHECK(left == Catch::Approx(start + 120.0f));
	CHECK(right == Catch::Approx(end));

	// A width change moves what follows it.
	view.setColumnWidth(1, 60.0f);
	view.columnRect(2, left, right);
	CHECK(left == Catch::Approx(start + 140.0f));
	CHECK(right == Catch::Approx(end));
	// Zero hands the remainder back to that column.
	view.setColumnWidth(1, 0.0f);
	view.columnRect(1, left, right);
	CHECK(right == Catch::Approx(end));
	CHECK(view.columnAt(left + 1.0f) == 1);
}

TEST_CASE("The header is a strip the list's own arithmetic knows about", "[gui][listview]")
{
	ListView view;
	setup(view);
	const float header = view.listViewStyle().headerHeight;
	REQUIRE(header > 0.0f);

	// One row less than the same box without a header would have shown.
	ListBox plain;
	plain.setItems({ "a", "b", "c" });
	plain.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 200.0f));
	CHECK(view.visibleCount() < plain.visibleCount());

	// A press in the header is not a press on a row, and the first row starts below it.
	CHECK(view.indexAt(glm::fvec2(10.0f, header * 0.5f)) == -1);
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	view.rowRect(0, topLeft, bottomRight);
	CHECK(topLeft.y == Catch::Approx(header + view.frameBorders().y
									 + view.listBoxStyle().contentPadding.y));
	CHECK(view.indexAt(glm::fvec2(10.0f, topLeft.y + 2.0f)) == 0);

	// No columns means no header: a view that was never given one lays its rows out like a list.
	ListView bare;
	bare.setRows({ { "only" } });
	bare.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 200.0f));
	bare.rowRect(0, topLeft, bottomRight);
	CHECK(topLeft.y == Catch::Approx(bare.frameBorders().y + bare.listBoxStyle().contentPadding.y));
}

TEST_CASE("A press on the header names the column and selects no row", "[gui][listview]")
{
	ListView view;
	setup(view);
	std::vector<int> clicked;
	view.columnClicked.connect([&clicked](int column) { clicked.push_back(column); });

	const float header = view.listViewStyle().headerHeight;
	float left = 0.0f;
	float right = 0.0f;
	view.columnRect(1, left, right);
	view.onClick(glm::fvec2((left + right) * 0.5f, header * 0.5f), 0, 1, 1);
	view.onClick(glm::fvec2((left + right) * 0.5f, header * 0.5f), 0, 0, 1);
	REQUIRE(clicked.size() == 1);
	CHECK(clicked[0] == 1);
	// The press stopped at the header: no row was picked, and nothing was committed.
	CHECK(view.currentIndex() == -1);
	CHECK(view.selectedIndices().empty());

	// A press on a row is the list's, exactly as before.
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	view.rowRect(1, topLeft, bottomRight);
	const glm::fvec2 point(20.0f, (topLeft.y + bottomRight.y) * 0.5f);
	view.onClick(point, 0, 1, 1);
	view.onClick(point, 0, 0, 1);
	CHECK(view.currentIndex() == 1);
	CHECK(view.selectedIndices() == std::vector<int>{ 1 });
	CHECK(clicked.size() == 1);
}

TEST_CASE("A row's text is its first cell, and a cell can be rewritten", "[gui][listview]")
{
	ListView view;
	setup(view);
	CHECK(view.rowCount() == 3);
	CHECK(view.itemCount() == 3);
	// The base class's notion of a row is the first cell, so everything inherited keeps meaning
	// something for a view.
	CHECK(view.itemText(0) == "Alpha");
	CHECK(view.cellText(0, 2) == "first");
	CHECK(view.cellText(9, 0).empty());
	CHECK(view.cellText(0, 9).empty());

	view.setCellText(0, 1, "42");
	CHECK(view.cellText(0, 1) == "42");
	CHECK(view.itemText(0) == "Alpha");
	// Rewriting the first cell is what changes the row's text.
	view.setCellText(0, 0, "Aleph");
	CHECK(view.itemText(0) == "Aleph");

	// A column past the end of a row is appended rather than dropped.
	view.setCellText(1, 7, "extra");
	CHECK(view.cellText(1, 7) == "extra");
	// A row that does not exist is ignored, not resized.
	view.setCellText(99, 0, "nowhere");
	CHECK(view.rowCount() == 3);
}

TEST_CASE("A list view draws its header and one block per non-empty cell", "[gui][listview]")
{
	ListView view;
	setup(view);
	std::vector<TextBlock> blocks;
	view.setTextPainter([&blocks](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); });

	Recorder renderer;
	view.render(renderer);

	// The header fill sits at the top of the frame's inner rectangle. It is not the first quad - the
	// body is - so the test looks for it rather than assuming a drawing order.
	const glm::fvec4 headerColour = view.listViewStyle().headerBackground;
	const float headerTop = view.frameBorders().y + view.listBoxStyle().contentPadding.y;
	const auto header = std::find_if(renderer.quads.begin(), renderer.quads.end(),
		[&](const ColouredQuad& quad) {
			return quad.topLeft.y == Catch::Approx(headerTop)   // Catch2's matcher, not a comparison
				&& quad.colour.r == Catch::Approx(headerColour.r);
		});
	REQUIRE(header != renderer.quads.end());

	// Three header captions, then three cells per row.
	REQUIRE(blocks.size() == 3u + std::size_t(view.rowCount()) * 3u);
	CHECK(blocks[0].text == "Name");
	CHECK(blocks[1].text == "Count");
	// The right-aligned column says so, so the painter can place it.
	CHECK(blocks[1].align == LabelAlign::Right);
	CHECK(blocks[3].text == "Alpha");
	CHECK(blocks[4].text == "1");
	CHECK(blocks[5].text == "first");
}
TEST_CASE("A virtual view asks for the rows it draws and holds none", "[gui][listview]")
{
	// A hundred thousand rows the view never stores: the whole point of virtual mode is that the
	// cost of a scroll is the cost of a screenful, not the cost of the data.
	constexpr int Rows = 100000;
	int asked = 0;
	std::vector<int> askedRows;

	ListView view;
	ListViewColumn name;
	name.caption = "Row";
	name.width = 0.0f;
	view.setColumns({ name });
	view.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 200.0f));
	view.setVirtualRows(Rows, [&](int index) {
		++asked;
		askedRows.push_back(index);
		return std::vector<std::string>{ "row " + std::to_string(index) };
	});
	// The rows are the source's, and the view's own vector stays empty.
	CHECK(view.isVirtual());
	CHECK(view.rowCount() == Rows);
	CHECK(view.itemCount() == std::size_t(Rows));
	CHECK(view.items().empty());

	// The first paint asks for the rows it can show, and for nothing else.
	std::vector<TextBlock> blocks;
	view.setTextPainter([&blocks](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); });
	Recorder renderer;
	view.render(renderer);
	const int visible = view.visibleCount();
	CHECK(asked > 0);
	CHECK(asked <= visible + 1);
	CHECK(asked < Rows);
	// One header caption plus one cell per row the view asked for. The loop draws one row past the
	// last whole one - the partial row at the bottom - which is exactly what was asked for.
	CHECK(blocks.size() == 1u + std::size_t(asked));

	// Jumping to the end asks for the last rows, not for everything on the way there.
	asked = 0;
	askedRows.clear();
	view.setCurrentIndex(Rows - 1);
	CHECK(view.currentIndex() == Rows - 1);
	blocks.clear();
	view.render(renderer);
	CHECK(asked <= visible + 1);
	REQUIRE_FALSE(askedRows.empty());
	CHECK(askedRows.back() == Rows - 1);
}

TEST_CASE("A virtual view re-clamps its selection when the source shrinks", "[gui][listview]")
{
	ListView view;
	ListViewColumn name;
	name.caption = "Row";
	name.width = 0.0f;
	view.setColumns({ name });
	view.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 200.0f));
	view.setSelectionMode(SelectionMode::MultiSimple);
	view.setVirtualRows(1000, [](int index) { return std::vector<std::string>{ std::to_string(index) }; });

	view.setCurrentIndex(500);
	CHECK(view.currentIndex() == 500);
	CHECK(view.selectedIndices() == std::vector<int>{ 500 });

	// The source shrank under the view: the keyboard row clamps to the last one that still exists, and
	// the selection it had is gone with the row it pointed at - a set cannot hold a row that is not
	// there, and pretending row 9 is selected because row 500 used to be would be a lie.
	view.setVirtualRows(10, [](int index) { return std::vector<std::string>{ std::to_string(index) }; });
	CHECK(view.rowCount() == 10);
	CHECK(view.currentIndex() == 9);
	CHECK(view.selectedIndices().empty());

	// Writing a row the view does not own is the source's business.
	view.setCellText(0, 0, "ignored");
	CHECK(view.cellText(0, 0) == "0");

	// Stored rows leave virtual mode again.
	view.setRows({ { "Alpha" }, { "Beta" } });
	CHECK_FALSE(view.isVirtual());
	CHECK(view.rowCount() == 2);
	CHECK(view.itemText(1) == "Beta");
}
namespace {

/**
 * @brief A measurer that makes the arithmetic obvious: every code point is 7 pixels wide.
 *
 * A real host measures with its font; a test wants a number it can predict, so the ellipsis rule is
 * checked against 7-pixel characters rather than against whatever face is installed.
 */
glm::fvec2 sevenPixelText(const std::string& text, const Lotte::Text::TextAttributes&)
{
	return glm::fvec2(float(Lotte::Text::decodeUtf8(text).size()) * 7.0f, 20.0f);
}

} // namespace

TEST_CASE("A cell too wide for its column is shortened, and only with a measurer", "[gui][listview]")
{
	ListView view;
	ListViewColumn only;
	only.caption = "A very long header";
	// 40 px minus 6 px of padding on each side leaves 28 px, which is exactly four 7-pixel characters.
	only.width = 40.0f;
	view.setColumns({ only });
	view.setRows({ { "abcdefgh" }, { "abc" } });
	view.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 200.0f));

	std::vector<TextBlock> blocks;
	view.setTextPainter([&blocks](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); });
	Recorder renderer;

	// Without a measurer the view draws what it was given: guessing a width is worse than overflow.
	view.render(renderer);
	REQUIRE(blocks.size() == 3u);
	CHECK(blocks[0].text == "A very long header");
	CHECK(blocks[1].text == "abcdefgh");

	view.setTextMeasurer(sevenPixelText);
	blocks.clear();
	view.render(renderer);
	REQUIRE(blocks.size() == 3u);
	// The caption and the long cell are shortened the same way - as many whole characters as fit, plus
	// one ellipsis - and the cell that already fits is untouched.
	CHECK(blocks[0].text == "A v\xE2\x80\xA6");
	CHECK(blocks[1].text == "abc\xE2\x80\xA6");
	CHECK(blocks[2].text == "abc");

	// A view that was told not to shorten leaves the text alone even with a measurer installed.
	ListViewStyle style = view.listViewStyle();
	style.ellipsize = false;
	view.setListViewStyle(style);
	blocks.clear();
	view.render(renderer);
	CHECK(blocks[1].text == "abcdefgh");
}

TEST_CASE("A list view cell can carry an icon that shifts its text", "[gui][listview][icon]")
{
	ListView view;
	setup(view);
	std::vector<TextBlock> blocks;
	view.setTextPainter([&blocks](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); });

	ListRowIcon icon;
	icon.binding.texture = 11u;
	icon.coordinates.first = glm::fvec2(0.0f, 0.0f);
	icon.coordinates.second = glm::fvec2(0.5f, 0.5f);
	icon.size = glm::fvec2(16.0f);
	view.setCellIcon(0, 0, icon);
	CHECK(view.cellIcon(0, 0).visible());
	CHECK_FALSE(view.cellIcon(1, 0).visible());

	Recorder renderer;
	view.render(renderer);
	REQUIRE(renderer.textured.size() == 1);
	CHECK(renderer.textured[0].binding.texture == 11u);

	float left = 0.0f;
	float right = 0.0f;
	view.columnRect(0, left, right);
	glm::fvec2 rowTopLeft;
	glm::fvec2 rowBottomRight;
	view.rowRect(0, rowTopLeft, rowBottomRight);
	const float iconX = left + view.listViewStyle().columnPadding;
	const float iconY = rowTopLeft.y + (rowBottomRight.y - rowTopLeft.y - 16.0f) * 0.5f;
	CHECK(renderer.textured[0].topLeft == glm::fvec2(iconX, iconY));
	CHECK(renderer.textured[0].bottomRight == glm::fvec2(iconX + 16.0f, iconY + 16.0f));

	REQUIRE_FALSE(blocks.empty());
	const auto alpha = std::find_if(blocks.begin(), blocks.end(),
		[](const TextBlock& block) { return block.text == "Alpha"; });
	REQUIRE(alpha != blocks.end());
	CHECK(alpha->topLeft.x == iconX + 16.0f + view.listBoxStyle().rowIconGap);

	// The map is cleared with the row set, so a reused view cannot show a stale image.
	view.setRows({ { "New", "4", "row" } });
	CHECK_FALSE(view.cellIcon(0, 0).visible());
}

TEST_CASE("A list view reads its cells from an item model", "[gui][listview][model]")
{
	struct CellModel : ItemModel {
		int count() const override { return 1; }
		std::string text(int) const override { return "Alpha"; }
		std::vector<std::string> cells(int) const override { return { "Alpha", "7", "row" }; }
	};
	ListView view;
	view.setColumns({ { "Name", 100.0f, LabelAlign::Left },
					  { "Count", 60.0f, LabelAlign::Right } });
	view.setModel(std::make_shared<CellModel>());
	CHECK(view.itemCount() == 1);
	CHECK(view.cellText(0, 0) == "Alpha");
	CHECK(view.cellText(0, 1) == "7");
	CHECK(view.itemText(0) == "Alpha");
	// A model is read-only through the view; the host owns the cells.
	view.setCellText(0, 0, "changed");
	CHECK(view.cellText(0, 0) == "Alpha");
}

TEST_CASE("A list view groups rows and reorders columns", "[gui][listview][groups]")
{
	ListView view;
	ListViewStyle style;
	style.headerHeight = 24.0f;
	style.blockHeaderHeight = 20.0f;
	style.separators = false;
	view.setListViewStyle(style);
	view.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 220.0f));
	view.setColumns({ { "Name", 100.0f, LabelAlign::Left },
					  { "Value", 80.0f, LabelAlign::Left } });
	view.setRows({ { "zero", "0" }, { "one", "1" }, { "two", "2" } });
	view.setGroups({ { "Group", { 2, 0 } } });
	REQUIRE(view.rowCount() == 4);
	CHECK(view.isGroupRow(0));
	CHECK_FALSE(view.isGroupRow(1));
	CHECK(view.itemText(0) == "Group");
	CHECK(view.itemText(1) == "two");
	CHECK(view.cellText(2, 0) == "zero");
	CHECK(view.itemText(3) == "one");

	view.moveColumn(1, 0);
	CHECK(view.columnOrder() == std::vector<int> { 1, 0 });
	float left = 0.0f;
	float right = 0.0f;
	view.columnRect(1, left, right);
	CHECK(left == 5.0f);
	view.columnRect(0, left, right);
	CHECK(left == 85.0f);

	view.setColumnBlocks({ { "Both", 0, 0 } });
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	view.rowRect(0, topLeft, bottomRight);
	CHECK(topLeft.y >= 44.0f);
	view.columnBlockRect(0, left, right);
	CHECK(right - left == 180.0f);
}
