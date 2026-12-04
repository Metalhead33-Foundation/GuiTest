/**
 * @file GuiTabberTests.cpp
 * @brief `Tabber`: the exclusive headers, the visible page and the tab bookkeeping.
 *
 * The tabber has no arithmetic of its own -- the interesting part is that the selection lives in
 * the `RadioGroup` and nothing else, so a click on a header and `setCurrentIndex` must reach the
 * same state, and removing a tab must keep the index pointing at something real. Pages are
 * `Label`s here: any widget can be a page, so the concrete type does not matter to the test.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteTabber.hpp>
#include <memory>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Presses and releases the tabber at a window-space point. */
void click(Tabber& tabber, const glm::fvec2& point)
{
	const glm::fvec2 local = point - tabber.topLeft();
	REQUIRE(tabber.onClick(local, 0, 1, 1));
	REQUIRE(tabber.onClick(local, 0, 0, 1));
}

/** @brief A widget that is only useful as a page. */
std::shared_ptr<Label> page(std::string text)
{
	auto label = std::make_shared<Label>();
	label->setText(std::move(text));
	return label;
}

} // namespace

TEST_CASE("A tabber shows its first page and stacks the headers", "[gui][tabber]")
{
	Tabber tabber;
	tabber.setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(310.0f, 220.0f));
	auto first = page("one");
	auto second = page("two");
	CHECK(tabber.addTab("First", first) == 0);
	CHECK(tabber.addTab("Second", second) == 1);

	CHECK(tabber.tabCount() == 2);
	CHECK(tabber.tabTitle(0) == "First");
	CHECK(tabber.tabTitle(2).empty());
	// The first added tab becomes current; the second must not steal it.
	CHECK(tabber.currentIndex() == 0);
	CHECK(tabber.header(0)->isChecked());
	CHECK_FALSE(tabber.header(1)->isChecked());

	// The strip is `tabHeight` tall at the tabber's top; the pages fill the rest.
	const TabberStyle& style = tabber.tabberStyle();
	CHECK(tabber.header(0)->topLeft() == glm::fvec2(10.0f, 20.0f));
	CHECK(tabber.header(0)->bottomRight().y == style.tabHeight + 20.0f);
	CHECK(tabber.header(1)->topLeft().x == tabber.header(0)->bottomRight().x + style.tabGap);
	CHECK(first->topLeft() == glm::fvec2(10.0f, 20.0f + style.tabHeight));
	CHECK(first->bottomRight() == glm::fvec2(310.0f, 220.0f));
	CHECK_FALSE(first->hidden());
	CHECK(second->hidden());
}

TEST_CASE("A tabber switches pages from a header click and from an index", "[gui][tabber]")
{
	Tabber tabber;
	tabber.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	auto first = page("one");
	auto second = page("two");
	tabber.addTab("First", first);
	tabber.addTab("Second", second);
	std::vector<int> reported;
	tabber.currentChanged.connect([&reported](Tabber*, int index) { reported.push_back(index); });

	// Clicking the second header switches the page and the group's check state.
	click(tabber, glm::fvec2(200.0f, 10.0f));
	CHECK(tabber.currentIndex() == 1);
	CHECK(tabber.header(1)->isChecked());
	CHECK_FALSE(tabber.header(0)->isChecked());
	CHECK(first->hidden());
	CHECK_FALSE(second->hidden());
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == 1);

	// Setting the index directly moves the check state the same way, and does not re-emit for a
	// value it already has.
	tabber.setCurrentIndex(0);
	CHECK(tabber.header(0)->isChecked());
	CHECK_FALSE(first->hidden());
	REQUIRE(reported.size() == 2);
	tabber.setCurrentIndex(0);
	CHECK(reported.size() == 2);

	// Out of range hides every page and unchecks the strip.
	tabber.setCurrentIndex(7);
	CHECK(tabber.currentIndex() == -1);
	CHECK(tabber.header(0)->isChecked() == false);
	CHECK(tabber.header(1)->isChecked() == false);
	CHECK(first->hidden());
	CHECK(second->hidden());
	CHECK(reported.back() == -1);
}

TEST_CASE("A tabber keeps its index valid when tabs are removed", "[gui][tabber]")
{
	Tabber tabber;
	tabber.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	tabber.addTab("A");
	tabber.addTab("B");
	tabber.addTab("C");
	tabber.setCurrentIndex(2);

	// Removing a tab before the current one shifts the index down, the same tab stays current.
	CHECK(tabber.removeTab(0));
	CHECK(tabber.tabCount() == 2);
	CHECK(tabber.currentIndex() == 1);
	CHECK(tabber.tabTitle(1) == "C");
	CHECK_FALSE(tabber.removeTab(5));

	// Removing the current tab clamps to the new last one.
	CHECK(tabber.removeTab(1));
	CHECK(tabber.currentIndex() == 0);
	CHECK(tabber.tabTitle(0) == "B");

	// Emptying the tabber leaves no selection and no checked header.
	CHECK(tabber.removeTab(0));
	CHECK(tabber.tabCount() == 0);
	CHECK(tabber.currentIndex() == -1);
	CHECK(tabber.header(0) == nullptr);

	// `clearTabs` is the same thing in one call.
	tabber.addTab("Only");
	tabber.clearTabs();
	CHECK(tabber.tabCount() == 0);
	CHECK(tabber.currentIndex() == -1);
}

TEST_CASE("A tabber forwards clicks and hover to its headers and page", "[gui][tabber]")
{
	Tabber tabber;
	tabber.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	auto first = std::make_shared<Button>();
	int pageClicks = 0;
	first->clicked.connect([&pageClicks](AbstractButton*) { ++pageClicks; });
	tabber.addTab("First", first);
	tabber.addTab("Second");

	// A hover over a header marks exactly that header.
	tabber.onPointerMove(glm::fvec2(20.0f, 5.0f));
	CHECK(tabber.header(0)->isHovered());
	CHECK_FALSE(tabber.header(1)->isHovered());
	tabber.onPointerMove(glm::fvec2(280.0f, 5.0f));
	CHECK_FALSE(tabber.header(0)->isHovered());
	CHECK(tabber.header(1)->isHovered());

	// A click below the strip belongs to the page, not to the strip.
	CHECK(tabber.onClick(glm::fvec2(150.0f, 150.0f), 0, 1, 1));
	CHECK(tabber.onClick(glm::fvec2(150.0f, 150.0f), 0, 0, 1));
	CHECK(pageClicks == 1);
	// ...and the hidden page never sees one.
	tabber.setCurrentIndex(1);
	CHECK(tabber.onClick(glm::fvec2(150.0f, 150.0f), 0, 1, 1));
	CHECK(tabber.onClick(glm::fvec2(150.0f, 150.0f), 0, 0, 1));
	CHECK(pageClicks == 1);

	// A disabled tabber swallows input instead of dropping it.
	tabber.setFlag(false, WidgetStateFlag::Enabled);
	CHECK(tabber.onClick(glm::fvec2(20.0f, 5.0f), 0, 1, 1));
	CHECK_FALSE(tabber.header(0)->isDown());
}

TEST_CASE("A tabber's strip selects tabs with the keyboard", "[gui][tabber]")
{
	Tabber tabber;
	tabber.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	tabber.addTab("First", page("one"));
	tabber.addTab("Second", page("two"));
	tabber.addTab("Third", page("three"));

	auto press = [](KeyCode code, KeyModifiers modifiers = 0) {
		KeyEvent event;
		event.code = code;
		event.modifiers = modifiers;
		return event;
	};
	const KeyModifiers control = static_cast<KeyModifiers>(KeyModifier::Control);
	const KeyModifiers shift = static_cast<KeyModifiers>(KeyModifier::Shift);

	CHECK(tabber.keyPress(press(KeyCode::Right)));
	CHECK(tabber.currentIndex() == 1);
	CHECK(tabber.keyPress(press(KeyCode::Right)));
	CHECK(tabber.currentIndex() == 2);
	// The last tab does not wrap onto the first.
	CHECK(tabber.keyPress(press(KeyCode::Right)));
	CHECK(tabber.currentIndex() == 2);
	CHECK(tabber.keyPress(press(KeyCode::Left)));
	CHECK(tabber.currentIndex() == 1);
	CHECK(tabber.keyPress(press(KeyCode::Home)));
	CHECK(tabber.currentIndex() == 0);
	CHECK(tabber.keyPress(press(KeyCode::End)));
	CHECK(tabber.currentIndex() == 2);

	// Ctrl+Tab is the strip's shortcut when the focus policy lets it through; Shift reverses it.
	tabber.setCurrentIndex(0);
	CHECK(tabber.keyPress(press(KeyCode::Tab, control)));
	CHECK(tabber.currentIndex() == 1);
	CHECK(tabber.keyPress(press(KeyCode::Tab, static_cast<KeyModifiers>(control | shift))));
	CHECK(tabber.currentIndex() == 0);
	CHECK_FALSE(tabber.keyPress(press(KeyCode::Tab)));

	KeyEvent release = press(KeyCode::Right);
	release.pressed = false;
	CHECK_FALSE(tabber.keyPress(release));

	tabber.setFlag(false, WidgetStateFlag::Enabled);
	CHECK_FALSE(tabber.keyPress(press(KeyCode::Right)));
}

TEST_CASE("A tab strip can sit on another edge, wrap and close", "[gui][tabber][layout]")
{
	Tabber tabber;
	tabber.setPosition(glm::fvec2(0.0f), glm::fvec2(100.0f, 200.0f));
	TabberStyle style;
	style.alignment = TabAlignment::Bottom;
	style.tabHeight = 20.0f;
	style.multiline = false;
	tabber.setTabberStyle(style);
	tabber.addTab("A");
	tabber.addTab("B");
	auto first = tabber.tabHeaderRect(0);
	CHECK(first.y == 180.0f);
	CHECK(first.x == 0.0f);
	CHECK(first.width == 49.0f);

	style.multiline = true;
	style.minTabWidth = 40.0f;
	tabber.setTabberStyle(style);
	tabber.addTab("C");
	tabber.addTab("D");
	first = tabber.tabHeaderRect(0);
	const auto third = tabber.tabHeaderRect(2);
	CHECK(first.y == 158.0f);
	CHECK(third.y == 180.0f);
	CHECK(third.x == 0.0f);

	style.closable = true;
	style.multiline = false;
	tabber.setTabberStyle(style);
	int closeRequests = 0;
	tabber.tabCloseRequested.connect([&closeRequests](int index) {
		closeRequests += index + 1;
	});
	const auto close = tabber.closeRect(1);
	CHECK(close.width > 0.0f);
	const glm::fvec2 point(close.x + close.width * 0.5f, close.y + close.height * 0.5f);
	CHECK(tabber.onClick(point, 0, 1, 1));
	CHECK(closeRequests == 2);
}
