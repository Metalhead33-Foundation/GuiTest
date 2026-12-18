#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteGroupBox.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <glm/glm.hpp>

using namespace Lotte::Gui;

TEST_CASE("A group box can place its children in a two-column grid", "[gui][groupbox][layout]")
{
	GroupBox group;
	group.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	auto first = std::make_shared<Label>();
	auto second = std::make_shared<Label>();
	auto third = std::make_shared<Label>();
	auto fourth = std::make_shared<Label>();
	first->setPosition(glm::fvec2(0.0f), glm::fvec2(40.0f, 10.0f));
	second->setPosition(glm::fvec2(0.0f), glm::fvec2(60.0f, 12.0f));
	third->setPosition(glm::fvec2(0.0f), glm::fvec2(50.0f, 10.0f));
	fourth->setPosition(glm::fvec2(0.0f), glm::fvec2(30.0f, 12.0f));
	group.addChild(first);
	group.addChild(second);
	group.addChild(third);
	group.addChild(fourth);

	group.setGridLayout(2, 10.0f, 5.0f);
	CHECK(group.layoutOptions().mode == GroupBoxLayout::Grid);
	// Content starts at padding (8, 8) plus the title band (18 vertically).
	CHECK(first->topLeft().x == Catch::Approx(8.0f));
	CHECK(first->topLeft().y == Catch::Approx(26.0f));
	CHECK(first->size().x == Catch::Approx(40.0f));
	CHECK(second->topLeft().x == Catch::Approx(8.0f + 87.0f + 10.0f));
	CHECK(second->size().x == Catch::Approx(60.0f));

	group.setFormLayout();
	CHECK(group.layoutOptions().mode == GroupBoxLayout::Form);
	// The label column is as wide as its widest label, and labels are right-aligned in it.
	CHECK(third->topLeft().x == Catch::Approx(8.0f));
	CHECK(first->topLeft().x == Catch::Approx(18.0f));
	CHECK(second->topLeft().x == Catch::Approx(68.0f));
	CHECK(fourth->topLeft().x == Catch::Approx(68.0f));

	// Absolute placement is the opt-out; an explicit layout call moves nothing.
	const glm::fvec2 before = first->topLeft();
	group.setAbsoluteLayout();
	group.layoutChildren();
	CHECK(first->topLeft() == before);
}
