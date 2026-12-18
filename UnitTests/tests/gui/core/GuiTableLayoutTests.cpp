/**
 * @file GuiTableLayoutTests.cpp
 * @brief `TableLayout`: auto/absolute/percent/grow tracks, spans, fill and cell placement.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteTableLayout.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace {

using namespace Lotte::Gui;

/** @brief A child that answers a fixed preferred size and records clicks. */
class Box final : public Widget {
public:
	Box(float width, float height) : preferred(width, height)
	{
		setFlag<WidgetStateFlag::Enabled>(true);
	}
	void render(GuiRenderer&) override {}
	void timedUpdate(float) override {}
	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override
	{
		++clicks;
		return true;
	}
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}
	glm::fvec2 preferredSize() const override { return preferred; }
	glm::fvec2 preferred;
	int clicks = 0;
};

} // namespace

TEST_CASE("TableLayout sizes auto columns and rows from content", "[gui][layout][table]")
{
	TableLayout table;
	table.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	table.setGaps(10.0f, 5.0f);
	auto a = std::make_shared<Box>(50.0f, 20.0f);
	auto b = std::make_shared<Box>(80.0f, 20.0f);
	auto c = std::make_shared<Box>(30.0f, 40.0f);
	CHECK(table.addChild(a, 0, 0) == 0);
	CHECK(table.addChild(b, 1, 0) == 1);
	CHECK(table.addChild(c, 0, 1) == 2);
	CHECK(table.columnCount() == 2);
	CHECK(table.rowCount() == 2);

	// Column 0 is as wide as its widest cell, column 1 as wide as its only cell.
	CHECK(a->topLeft() == glm::fvec2(0.0f, 0.0f));
	CHECK(a->bottomRight() == glm::fvec2(50.0f, 20.0f));
	CHECK(b->topLeft() == glm::fvec2(60.0f, 0.0f));
	CHECK(b->bottomRight() == glm::fvec2(140.0f, 20.0f));
	// Row 1 starts below row 0 plus the row gap.
	CHECK(c->topLeft() == glm::fvec2(0.0f, 25.0f));
	CHECK(c->bottomRight() == glm::fvec2(30.0f, 65.0f));
	CHECK(table.preferredSize() == glm::fvec2(140.0f, 65.0f));
}

TEST_CASE("TableLayout honours absolute and percent tracks and grows the rest with weights",
		"[gui][layout][table]")
{
	TableLayout table;
	table.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 200.0f));
	table.setGaps(10.0f, 5.0f);
	auto a = std::make_shared<Box>(10.0f, 20.0f);
	auto b = std::make_shared<Box>(10.0f, 20.0f);
	auto c = std::make_shared<Box>(40.0f, 20.0f);
	table.addChild(a, 0, 0);
	table.addChild(b, 1, 0);
	table.addChild(c, 2, 0, 1, 1, true);
	table.setColumn(0, TableTrack { TableTrackMode::Absolute, 100.0f, false, 1.0f });
	table.setColumn(1, TableTrack { TableTrackMode::Percent, 25.0f, false, 1.0f });
	table.setColumn(2, TableTrack { TableTrackMode::Auto, 0.0f, true, 1.0f });
	CHECK(table.column(1).mode == TableTrackMode::Percent);
	CHECK(table.column(7).mode == TableTrackMode::Auto);

	// 100 absolute + 100 percent (25% of 400) + 40 content + 20 gaps leaves 140 for column 2.
	CHECK(a->topLeft() == glm::fvec2(0.0f, 0.0f));
	CHECK(b->topLeft() == glm::fvec2(110.0f, 0.0f));
	CHECK(c->topLeft() == glm::fvec2(220.0f, 0.0f));
	// A filled cell stretches the child to the grown cell.
	CHECK(c->bottomRight() == glm::fvec2(400.0f, 20.0f));

	// Grow weights share the leftover in proportion rather than equally.
	TableLayout weighted;
	weighted.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 100.0f));
	weighted.setGaps(0.0f, 0.0f);
	auto first = std::make_shared<Box>(20.0f, 10.0f);
	auto second = std::make_shared<Box>(20.0f, 10.0f);
	auto third = std::make_shared<Box>(20.0f, 10.0f);
	weighted.addChild(first, 0, 0);
	weighted.addChild(second, 1, 0);
	weighted.addChild(third, 2, 0);
	weighted.setColumn(0, TableTrack { TableTrackMode::Auto, 0.0f, true, 1.0f });
	weighted.setColumn(1, TableTrack { TableTrackMode::Auto, 0.0f, true, 3.0f });
	// Leftover 340 shared 1:3 gives 85 and 255, so columns are 105, 275 and 20 wide.
	CHECK(first->topLeft().x == Catch::Approx(0.0f));
	CHECK(second->topLeft().x == Catch::Approx(105.0f));
	CHECK(third->topLeft().x == Catch::Approx(380.0f));
}

TEST_CASE("A spanning cell distributes its shortfall across the Auto tracks it covers",
		"[gui][layout][table]")
{
	TableLayout table;
	table.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	table.setGaps(10.0f, 0.0f);
	auto a = std::make_shared<Box>(50.0f, 20.0f);
	auto b = std::make_shared<Box>(50.0f, 20.0f);
	auto wide = std::make_shared<Box>(150.0f, 20.0f);
	table.addChild(a, 0, 0);
	table.addChild(b, 1, 0);
	table.addChild(wide, 0, 1, 2, 1);
	// Two 50-pixel Auto columns with a 10-pixel gap span 110; the 150-pixel cell adds 40,
	// shared equally so both columns end at 70.
	CHECK(a->topLeft() == glm::fvec2(0.0f, 0.0f));
	CHECK(a->bottomRight() == glm::fvec2(50.0f, 20.0f));
	CHECK(b->topLeft() == glm::fvec2(80.0f, 0.0f));
	CHECK(wide->topLeft() == glm::fvec2(0.0f, 20.0f));
	CHECK(wide->bottomRight() == glm::fvec2(150.0f, 40.0f));

	// A span with no Auto track in it leaves the tracks alone: a fixed column cannot grow.
	TableLayout fixed;
	fixed.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	fixed.setGaps(10.0f, 0.0f);
	auto left = std::make_shared<Box>(20.0f, 10.0f);
	auto right = std::make_shared<Box>(30.0f, 10.0f);
	auto spanning = std::make_shared<Box>(120.0f, 10.0f);
	fixed.addChild(left, 0, 0);
	fixed.addChild(right, 1, 0);
	fixed.addChild(spanning, 0, 1, 2, 1);
	fixed.setColumn(0, TableTrack { TableTrackMode::Absolute, 40.0f, false, 1.0f });
	// Column 0 stays 40; the shortfall lands on the Auto column 1, which becomes 70.
	CHECK(right->topLeft().x == Catch::Approx(50.0f));
	CHECK(spanning->bottomRight() == glm::fvec2(120.0f, 20.0f));
}

TEST_CASE("TableLayout stretches only cells marked fill", "[gui][layout][table]")
{
	TableLayout table;
	table.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	table.setGaps(0.0f, 0.0f);
	auto plain = std::make_shared<Box>(40.0f, 20.0f);
	auto filled = std::make_shared<Box>(40.0f, 20.0f);
	table.addChild(plain, 0, 0);
	table.addChild(filled, 1, 0, 1, 1, true);
	table.setColumn(1, TableTrack { TableTrackMode::Auto, 0.0f, true, 1.0f });
	table.setRow(0, TableTrack { TableTrackMode::Percent, 100.0f, false, 1.0f });

	// Column 1 grew to the 160-pixel leftover, the row to the full 100-pixel height.
	CHECK(plain->topLeft() == glm::fvec2(0.0f, 0.0f));
	CHECK(plain->bottomRight() == glm::fvec2(40.0f, 20.0f));
	CHECK(filled->topLeft() == glm::fvec2(40.0f, 0.0f));
	CHECK(filled->bottomRight() == glm::fvec2(200.0f, 100.0f));
}

TEST_CASE("TableLayout ignores hidden cells and cells outside the track counts",
		"[gui][layout][table]")
{
	TableLayout table;
	table.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	table.setGaps(10.0f, 0.0f);
	auto a = std::make_shared<Box>(50.0f, 20.0f);
	auto b = std::make_shared<Box>(60.0f, 20.0f);
	table.addChild(a, 0, 0);
	table.addChild(b, 1, 0);
	b->setHidden(true);
	b->setPosition(glm::fvec2(9.0f, 9.0f), glm::fvec2(19.0f, 19.0f));
	table.layout();
	// The hidden cell contributes no column width and keeps its own rectangle.
	CHECK(a->bottomRight() == glm::fvec2(50.0f, 20.0f));
	CHECK(b->topLeft() == glm::fvec2(9.0f, 9.0f));

	// Shrinking the column count forgets the track a cell lives in; the cell is left alone.
	b->setHidden(false);
	table.setColumnCount(1);
	CHECK(table.columnCount() == 1);
	CHECK(b->topLeft() == glm::fvec2(9.0f, 9.0f));
	CHECK(a->bottomRight() == glm::fvec2(50.0f, 20.0f));
}

TEST_CASE("TableLayout preferred size counts auto and absolute tracks, gaps and padding",
		"[gui][layout][table]")
{
	TableLayout table;
	table.setGaps(4.0f, 2.0f);
	table.setPadding(glm::fvec2(5.0f, 5.0f));
	auto a = std::make_shared<Box>(40.0f, 10.0f);
	auto b = std::make_shared<Box>(20.0f, 10.0f);
	auto c = std::make_shared<Box>(30.0f, 15.0f);
	table.addChild(a, 0, 0);
	table.addChild(b, 1, 0);
	table.addChild(c, 2, 0);
	table.setColumn(0, TableTrack { TableTrackMode::Absolute, 30.0f, false, 1.0f });
	table.setColumn(1, TableTrack { TableTrackMode::Percent, 50.0f, false, 1.0f });
	// Column 0 is 30, column 1 contributes nothing as a percentage, column 2 is its 30-pixel
	// content: 30 + 30 + two 4-pixel gaps + two 5-pixel paddings = 78. Height: 15 + 10 = 25.
	CHECK(table.preferredSize() == glm::fvec2(78.0f, 25.0f));
}

TEST_CASE("TableLayout maintains parents and forwards clicks to the cell's child",
		"[gui][layout][table]")
{
	TableLayout table;
	table.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 100.0f));
	table.setGaps(0.0f, 0.0f);
	auto a = std::make_shared<Box>(50.0f, 20.0f);
	auto b = std::make_shared<Box>(50.0f, 20.0f);
	table.addChild(a, 0, 0);
	table.addChild(b, 1, 0);
	CHECK(a->parent() == &table);
	CHECK(table.cells().size() == 2);

	const glm::fvec2 insideB = b->topLeft() + glm::fvec2(4.0f, 4.0f);
	CHECK(table.onClick(insideB - table.topLeft(), 0, 1, 1));
	CHECK(b->clicks == 1);
	CHECK(a->clicks == 0);
	CHECK(table.onClick(insideB - table.topLeft(), 0, 0, 1));
	CHECK(b->clicks == 2);

	CHECK(table.removeChild(b.get()));
	CHECK(b->parent() == nullptr);
	CHECK(table.cells().size() == 1);
	table.clear();
	CHECK(a->parent() == nullptr);
	CHECK(table.cells().empty());
}
