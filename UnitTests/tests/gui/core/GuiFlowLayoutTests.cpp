/**
 * @file GuiFlowLayoutTests.cpp
 * @brief `FlowLayout`: left-to-right packing, wrapping, row alignment, padding and clicks.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteFlowLayout.hpp>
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

TEST_CASE("FlowLayout places children left to right and wraps at the inner edge",
		"[gui][layout][flow]")
{
	FlowLayout flow;
	flow.setPosition(glm::fvec2(0.0f), glm::fvec2(250.0f, 200.0f));
	flow.setGaps(10.0f, 5.0f);
	flow.setPadding(glm::fvec2(5.0f, 5.0f));
	auto a = std::make_shared<Box>(80.0f, 20.0f);
	auto b = std::make_shared<Box>(90.0f, 30.0f);
	auto c = std::make_shared<Box>(100.0f, 25.0f);
	flow.addChild(a);
	flow.addChild(b);
	flow.addChild(c);

	// Inner width is 240: 80 + 10 + 90 fits, 90 + 10 + 100 does not.
	CHECK(a->topLeft() == glm::fvec2(5.0f, 5.0f));
	CHECK(a->bottomRight() == glm::fvec2(85.0f, 25.0f));
	CHECK(b->topLeft() == glm::fvec2(95.0f, 5.0f));
	CHECK(b->bottomRight() == glm::fvec2(185.0f, 35.0f));
	// The second row starts below the tallest child of the first row plus the vertical gap.
	CHECK(c->topLeft() == glm::fvec2(5.0f, 40.0f));
	CHECK(c->bottomRight() == glm::fvec2(105.0f, 65.0f));

	// Wider window: all three fit on one row.
	flow.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 200.0f));
	flow.layout();
	CHECK(c->topLeft() == glm::fvec2(195.0f, 5.0f));
	CHECK(c->bottomRight() == glm::fvec2(295.0f, 30.0f));

	// Wrapping off keeps everything on one row even when it overflows.
	flow.setPosition(glm::fvec2(0.0f), glm::fvec2(250.0f, 200.0f));
	flow.setWrap(false);
	flow.layout();
	CHECK(a->topLeft() == glm::fvec2(5.0f, 5.0f));
	CHECK(b->topLeft().x == Catch::Approx(95.0f));
	CHECK(c->topLeft().x == Catch::Approx(195.0f));
	CHECK(c->topLeft().y == Catch::Approx(5.0f));
}

TEST_CASE("FlowLayout row alignment offsets a row without stretching its children",
		"[gui][layout][flow]")
{
	FlowLayout flow;
	flow.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 100.0f));
	flow.setGaps(10.0f, 4.0f);
	flow.setPadding(glm::fvec2(5.0f, 5.0f));
	auto a = std::make_shared<Box>(80.0f, 20.0f);
	auto b = std::make_shared<Box>(100.0f, 20.0f);
	flow.addChild(a);
	flow.addChild(b);
	// Inner width 290, row width 190: centre leaves 50 on each side.
	flow.setRowAlignment(FlowAlignment::Center);
	flow.layout();
	CHECK(a->topLeft().x == Catch::Approx(55.0f));
	CHECK(b->topLeft().x == Catch::Approx(145.0f));
	CHECK(a->size() == glm::fvec2(80.0f, 20.0f));
	CHECK(b->size() == glm::fvec2(100.0f, 20.0f));

	flow.setRowAlignment(FlowAlignment::Trailing);
	flow.layout();
	CHECK(a->topLeft().x == Catch::Approx(105.0f));
	CHECK(b->topLeft().x == Catch::Approx(195.0f));

	flow.setRowAlignment(FlowAlignment::Leading);
	flow.layout();
	CHECK(a->topLeft().x == Catch::Approx(5.0f));
}

TEST_CASE("FlowLayout clamps an oversized child and skips hidden ones", "[gui][layout][flow]")
{
	FlowLayout flow;
	flow.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	flow.setPadding(glm::fvec2(10.0f, 0.0f));
	auto huge = std::make_shared<Box>(500.0f, 20.0f);
	auto hidden = std::make_shared<Box>(50.0f, 20.0f);
	flow.addChild(huge);
	flow.addChild(hidden);
	hidden->setHidden(true);
	// Inner width is 180: the oversized child is clamped to it and the hidden one takes no room.
	CHECK(huge->topLeft() == glm::fvec2(10.0f, 0.0f));
	CHECK(huge->bottomRight() == glm::fvec2(190.0f, 20.0f));

	flow.setGaps(0.0f, 0.0f);
	flow.setPadding(glm::fvec2(4.0f, 3.0f));
	flow.clear();
	auto small = std::make_shared<Box>(50.0f, 10.0f);
	auto tall = std::make_shared<Box>(70.0f, 20.0f);
	auto gone = std::make_shared<Box>(30.0f, 40.0f);
	gone->setHidden(true);
	flow.addChild(small);
	flow.addChild(tall);
	flow.addChild(gone);
	// The single-row strip: padding twice plus both visible children and one gap (still 0 here).
	CHECK(flow.preferredSize() == glm::fvec2(8.0f + 50.0f + 70.0f, 6.0f + 20.0f));
}

TEST_CASE("FlowLayout maintains parents, forwards clicks and reports its strip size",
		"[gui][layout][flow]")
{
	FlowLayout flow;
	flow.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 100.0f));
	flow.setGaps(6.0f, 2.0f);
	flow.setPadding(glm::fvec2(4.0f, 3.0f));
	auto a = std::make_shared<Box>(50.0f, 10.0f);
	auto b = std::make_shared<Box>(70.0f, 20.0f);
	CHECK(flow.addChild(a) == 0);
	CHECK(flow.addChild(b) == 1);
	CHECK(a->parent() == &flow);
	CHECK(flow.preferredSize() == glm::fvec2(8.0f + 50.0f + 6.0f + 70.0f, 6.0f + 20.0f));

	// A press inside the second child reaches it; the release goes to the same child.
	const glm::fvec2 insideB = b->topLeft() + glm::fvec2(5.0f, 5.0f);
	CHECK(flow.onClick(insideB - flow.topLeft(), 0, 1, 1));
	CHECK(b->clicks == 1);
	CHECK(a->clicks == 0);
	CHECK(flow.onClick(insideB - flow.topLeft(), 0, 0, 1));
	CHECK(b->clicks == 2);

	CHECK(flow.removeChild(b.get()));
	CHECK(b->parent() == nullptr);
	CHECK_FALSE(flow.removeChild(b.get()));
	flow.addChild(a);
	flow.clear();
	CHECK(a->parent() == nullptr);
	CHECK(flow.children().empty());
}
