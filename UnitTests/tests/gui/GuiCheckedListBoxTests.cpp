/**
 * @file GuiCheckedListBoxTests.cpp
 * @brief CheckedListBox: three-state marks, click hit testing and signals.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteCheckedListBox.hpp>
#include <glm/glm.hpp>

namespace {
using namespace Lotte::Gui;
}

TEST_CASE("A checked list toggles the row under the box", "[gui][checkedlist][check]")
{
	CheckedListBox list;
	ListBoxStyle style;
	style.frameWidth = 0.0f;
	style.contentPadding = glm::fvec2(4.0f);
	style.itemHeight = 20.0f;
	style.textPadding = 6.0f;
	style.scrollIndicator = 0.0f;
	list.setListBoxStyle(style);
	list.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	list.setItems({ "zero", "one" });
	list.setCheckState(1, CheckState::Checked);
	CHECK(list.checkedCount() == 1);
	CHECK(list.checkStates().size() == 2u);
	CHECK(list.checkState(1) == CheckState::Checked);

	int changes = 0;
	list.itemCheckStateChanged.connect([&changes](CheckedListBox*, int, CheckState) { ++changes; });
	const auto box = list.checkRect(0);
	const glm::fvec2 point(box.x + box.width * 0.5f, box.y + box.height * 0.5f);
	CHECK(list.onClick(point, 0, 1, 1));
	CHECK(list.checkState(0) == CheckState::Checked);
	CHECK(changes == 1);
	CHECK(list.onClick(point, 0, 0, 1));
	CHECK(list.checkState(0) == CheckState::Checked);

	list.toggleCheck(1);
	CHECK(list.checkState(1) == CheckState::Unchecked);
	CHECK(list.checkedCount() == 1);
}
