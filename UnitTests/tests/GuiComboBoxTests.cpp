/**
 * @file GuiComboBoxTests.cpp
 * @brief `ComboBox`: the selection, the popup's visibility, its z-index and its row hit test.
 *
 * Three things can go wrong in a combo and none of them is arithmetic: the header text can drift
 * from the selection, the list can be unclickable because it is not routed to, and the list can be
 * drawn under its siblings. The tests pin all three, plus the row geometry inside the
 * `ScrollArea` that the list is built on.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/LteComboBox.hpp>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Presses and releases a combo at a window-space point. */
void click(ComboBox& combo, const glm::fvec2& point)
{
	const glm::fvec2 local = point - combo.topLeft();
	REQUIRE(combo.onClick(local, 0, 1, 1));
	REQUIRE(combo.onClick(local, 0, 0, 1));
}

/** @brief Fills a combo with three items inside a 200x60 rectangle. */
void configure(ComboBox& combo)
{
	combo.setItems({ "Alpha", "Beta", "Gamma" });
	combo.setCurrentIndex(0);
	// Tall enough for the header and three rows: the list lives inside the rectangle, so a
	// combo that is shorter than its own list clips the choices away.
	combo.setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(210.0f, 180.0f));
}

} // namespace

TEST_CASE("A combo box shows the selected item in its header", "[gui][combo]")
{
	ComboBox combo({ "Alpha", "Beta", "Gamma" }, 1);
	CHECK(combo.itemCount() == 3);
	CHECK(combo.items().size() == 3);
	CHECK(combo.itemText(0) == "Alpha");
	CHECK(combo.itemText(3).empty());
	CHECK(combo.currentIndex() == 1);
	CHECK(combo.currentText() == "Beta");
	CHECK(combo.header().captionText() == "Beta");

	// Selecting another item updates the header and reports the change once.
	std::vector<int> reported;
	combo.currentChanged.connect([&reported](ComboBox*, int index) { reported.push_back(index); });
	combo.setCurrentIndex(2);
	CHECK(combo.currentText() == "Gamma");
	CHECK(combo.header().captionText() == "Gamma");
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == 2);
	combo.setCurrentIndex(2);
	CHECK(reported.size() == 1);

	// Out of range clears the selection rather than clamping to a neighbour.
	combo.setCurrentIndex(99);
	CHECK(combo.currentIndex() == -1);
	CHECK(combo.currentText().empty());
	CHECK(combo.header().captionText().empty());
	CHECK(reported.back() == -1);

	// A shorter item list clamps a selection that no longer exists.
	combo.setCurrentIndex(2);
	combo.setItems({ "Only" });
	CHECK(combo.itemCount() == 1);
	CHECK(combo.currentIndex() == -1);
	CHECK(combo.currentText().empty());
	CHECK(combo.row(1) == nullptr);
}

TEST_CASE("A combo box opens and closes its list", "[gui][combo]")
{
	ComboBox combo;
	configure(combo);
	const int closedZ = combo.zIndex();
	CHECK_FALSE(combo.isOpen());
	CHECK(combo.popup().hidden());

	combo.open();
	CHECK(combo.isOpen());
	CHECK_FALSE(combo.popup().hidden());
	// The list draws over its siblings while it is open, and stops doing so when closed.
	CHECK(combo.zIndex() == closedZ + combo.comboBoxStyle().openZIndexBoost);
	combo.close();
	CHECK_FALSE(combo.isOpen());
	CHECK(combo.popup().hidden());
	CHECK(combo.zIndex() == closedZ);

	// The header toggles the list, and an empty combo has nothing to show.
	click(combo, glm::fvec2(20.0f, 30.0f));
	CHECK(combo.isOpen());
	click(combo, glm::fvec2(20.0f, 30.0f));
	CHECK_FALSE(combo.isOpen());
	ComboBox empty;
	empty.open();
	CHECK_FALSE(empty.isOpen());
}

TEST_CASE("A combo box selects a row from the open list", "[gui][combo]")
{
	ComboBox combo;
	configure(combo);
	const ComboBoxStyle& style = combo.comboBoxStyle();
	combo.open();
	std::vector<int> reported;
	combo.currentChanged.connect([&reported](ComboBox*, int index) { reported.push_back(index); });

	// The rows are laid out in window space once the list is open: row N starts N rows below the
	// popup's top edge.
	Button* beta = combo.row(1);
	REQUIRE(beta != nullptr);
	CHECK(beta->topLeft().y == combo.popup().topLeft().y + style.rowHeight);
	CHECK(beta->size().y == style.rowHeight);
	CHECK(beta->size().x == combo.size().x);
	const glm::fvec2 rowCentre = (beta->topLeft() + beta->bottomRight()) * 0.5f;
	click(combo, rowCentre);
	CHECK(combo.currentIndex() == 1);
	CHECK(combo.currentText() == "Beta");
	CHECK(combo.header().captionText() == "Beta");
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == 1);
	// Choosing an item closes the list, which is the whole point of the interaction.
	CHECK_FALSE(combo.isOpen());

	// With the list closed the reserved rows are inert: a click there neither selects nor opens.
	click(combo, rowCentre);
	CHECK_FALSE(combo.isOpen());
	CHECK(combo.currentIndex() == 1);
	// The header band is what opens it again.
	click(combo, glm::fvec2(20.0f, 30.0f));
	CHECK(combo.isOpen());
}

TEST_CASE("A combo box keeps its list inside its own rectangle", "[gui][combo]")
{
	ComboBox combo;
	configure(combo);
	combo.open();
	const ComboBoxStyle& style = combo.comboBoxStyle();

	// The header is the top band, the popup is everything below it, and both are children.
	CHECK(combo.header().topLeft() == combo.topLeft());
	CHECK(combo.header().size().y == style.headerHeight);
	CHECK(combo.popup().topLeft().y == combo.topLeft().y + style.headerHeight);
	CHECK(combo.popup().bottomRight() == combo.bottomRight());
	CHECK(combo.popup().contentSize().y == style.rowHeight * 3.0f);

	// Opening scrolls the selection into view instead of always starting at the top.
	combo.setCurrentIndex(2);
	combo.close();
	combo.open();
	CHECK(combo.popup().scrollOffset().y == combo.popup().maximumScrollOffset().y);
}
