/**
 * @file GuiComboBoxTests.cpp
 * @brief `ComboBox`: the selection, the drop-down surface, its placement and its input.
 *
 * A combo box is two widgets and a surface, and every way it goes wrong lives on a boundary
 * between them: the header can drift from the selection, the list can open off-screen, a press on a
 * row can fail to commit, and a press *outside* the list can also press the control it covers. The
 * tests pin those four, because none of them is arithmetic.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/LteComboBox.hpp>
#include <Lotte/Gui/LtePopupHost.hpp>
#include <Lotte/Gui/LteKeyEvent.hpp>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Delivers a press and a release the way the scene would: popup first. */
void click(ComboBox& combo, PopupHost& host, const glm::fvec2& point)
{
	if (host.isOpen()) {
		// An open popup is modal: the press goes to it, and so does the release that completes the
		// gesture. A press outside the content closes it and the release has nowhere to go.
		host.onClick(point, 0, 1, 1);
		host.onClick(point, 0, 0, 1);
		return;
	}
	const glm::fvec2 local = point - combo.topLeft();
	REQUIRE(combo.onClick(local, 0, 1, 1));
	REQUIRE(combo.onClick(local, 0, 0, 1));
}

/** @brief A combo with three items and a header at `(10, 20)`-`(210, 50)`. */
void configure(ComboBox& combo, PopupHost& host)
{
	combo.setItems({ "Alpha", "Beta", "Gamma" });
	combo.setCurrentIndex(0);
	combo.setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(210.0f, 50.0f));
	combo.setPopupHost(&host);
}

} // namespace

TEST_CASE("A combo box shows the selected item in its header", "[gui][combo]")
{
	ComboBox combo({ "Alpha", "Beta", "Gamma" }, 1);
	CHECK(combo.itemCount() == 3);
	CHECK(combo.itemText(0) == "Alpha");
	CHECK(combo.itemText(3).empty());
	CHECK(combo.currentIndex() == 1);
	CHECK(combo.currentText() == "Beta");
	CHECK(combo.captionText() == "Beta");

	std::vector<int> reported;
	combo.currentChanged.connect([&reported](ComboBox*, int index) { reported.push_back(index); });
	combo.setCurrentIndex(2);
	CHECK(combo.captionText() == "Gamma");
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == 2);
	combo.setCurrentIndex(2);
	CHECK(reported.size() == 1);

	// Out of range clears the selection, which is what a caller that emptied a list expects.
	combo.setCurrentIndex(9);
	CHECK(combo.currentIndex() == -1);
	CHECK(combo.captionText().empty());
}

TEST_CASE("A combo box opens below its header, or above when there is no room", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);

	// Below: the header ends at 50 and three rows of 26 start there, inside the list's own frame.
	const glm::fvec4 border = combo.list().frameBorders();
	const float expectedHeight = 3.0f * 26.0f + border.y + border.w;
	const Lotte::Gfx::PixelRect below = combo.popupRect();
	CHECK(below.x == 10.0f);
	CHECK(below.y == 50.0f);
	CHECK(below.width == 200.0f);
	CHECK(below.height == Catch::Approx(expectedHeight));

	combo.open();
	REQUIRE(host.isOpen());
	CHECK(host.content() == &combo.list());
	CHECK(combo.list().topLeft().y == 50.0f);
	combo.close();
	CHECK_FALSE(host.isOpen());

	// A header near the bottom flips the list above itself instead of running off the window.
	combo.setPosition(glm::fvec2(10.0f, 540.0f), glm::fvec2(210.0f, 570.0f));
	const Lotte::Gfx::PixelRect above = combo.popupRect();
	CHECK(above.y == Catch::Approx(540.0f - expectedHeight));
	CHECK_FALSE(combo.isOpen());
}

TEST_CASE("A press on a row selects, commits and closes the list", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);
	std::vector<int> reported;
	combo.currentChanged.connect([&reported](ComboBox*, int index) { reported.push_back(index); });

	// The header toggles the list.
	click(combo, host, glm::fvec2(100.0f, 35.0f));
	REQUIRE(combo.isOpen());

	// Row 1 of the open list: the list starts at y=50 and is 26 pixels per row.
	click(combo, host, glm::fvec2(100.0f, 50.0f + 26.0f * 1.5f));

	CHECK(combo.currentIndex() == 1);
	CHECK(combo.captionText() == "Beta");
	CHECK_FALSE(combo.isOpen());
	CHECK_FALSE(host.isOpen());
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == 1);
}

TEST_CASE("A press outside the list dismisses it and reaches nothing else", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);
	combo.open();
	REQUIRE(host.isOpen());

	// The host consumes the press, so the scene never offers it to the combo or to the page.
	CHECK(host.onClick(glm::fvec2(350.0f, 500.0f), 0, 1, 1));
	CHECK_FALSE(host.isOpen());
	CHECK_FALSE(combo.isOpen());
	CHECK(combo.currentIndex() == 0);
}

TEST_CASE("Keys move the selection while closed, the list takes them while open", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);

	KeyEvent down;
	down.code = KeyCode::Down;
	REQUIRE(combo.keyPress(down));
	CHECK(combo.currentIndex() == 1);
	KeyEvent end;
	end.code = KeyCode::End;
	REQUIRE(combo.keyPress(end));
	CHECK(combo.currentIndex() == 2);
	// Already at the last item: the key is still used, so it does not leak to a parent.
	CHECK(combo.keyPress(down));

	KeyEvent enter;
	enter.code = KeyCode::Enter;
	REQUIRE(combo.keyPress(enter));
	REQUIRE(combo.isOpen());
	// While open the list owns the keys: one step down moves the highlight, Enter commits it.
	CHECK(host.keyPress(down));
	CHECK(host.keyPress(enter));
	CHECK_FALSE(combo.isOpen());
}
