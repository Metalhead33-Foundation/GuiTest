/**
 * @file GuiListSelectionTests.cpp
 * @brief `ListBox` selection policies: one row, many rows, a range, and none at all.
 *
 * A list's selection is a *set*, and every mode is one policy over that set: what a press means,
 * what a modifier adds, what a step extends. The tests drive the two entry points the user has - a
 * press and a key - so the policies are pinned where they are decided, not where they are drawn.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <cmath>
#include <vector>

namespace {

using namespace Lotte::Gui;

/// @brief Renderer that records quads, so the highlight bars can be counted.
class QuadCounter : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	void render(const ColouredQuad& target) override { quads.push_back(target); }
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

/// @brief A list of five rows, tall enough to show them all.
void setup(ListBox& list)
{
	list.setItems({ "Alpha", "Beta", "Gamma", "Delta", "Epsilon" });
	list.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 200.0f));
}

/// @brief Centre of row @p row, in widget-local pixels, using the list's own geometry.
glm::fvec2 rowPoint(const ListBox& list, int row)
{
	(void)list;
	return glm::fvec2(20.0f, 6.0f + float(row) * 26.0f + 13.0f);
}

/// @brief Presses and releases one row, with @p modifiers held.
void clickRow(ListBox& list, int row, KeyModifiers modifiers = 0)
{
	list.setPointerModifiers(modifiers);
	const glm::fvec2 point = rowPoint(list, row);
	list.onClick(point, 0, 1, 1);
	list.onClick(point, 0, 0, 1);
	list.setPointerModifiers(0);
}

/// @brief Sends a press of @p code, optionally with a modifier held.
bool pressKey(ListBox& list, KeyCode code, KeyModifiers modifiers = 0)
{
	KeyEvent event;
	event.code = code;
	event.modifiers = modifiers;
	return list.keyPress(event);
}

constexpr KeyModifiers Shift = static_cast<KeyModifiers>(KeyModifier::Shift);
constexpr KeyModifiers Control = static_cast<KeyModifiers>(KeyModifier::Control);

TEST_CASE("A single-selection list holds one row, whatever the pointer does", "[gui][list]")
{
	ListBox list;
	setup(list);
	// One is the default: a combo box's drop-down depends on it and no caller asked for more.
	CHECK(list.selectionMode() == SelectionMode::One);

	clickRow(list, 1);
	CHECK(list.currentIndex() == 1);
	CHECK(list.selectedIndices() == std::vector<int>{ 1 });

	clickRow(list, 3);
	CHECK(list.currentIndex() == 3);
	CHECK(list.selectedIndices() == std::vector<int>{ 3 });

	// Shift and Control are a multi-select idea; in this mode they change nothing.
	clickRow(list, 0, Shift);
	CHECK(list.selectedIndices() == std::vector<int>{ 0 });
	clickRow(list, 4, Control);
	CHECK(list.selectedIndices() == std::vector<int>{ 4 });
}

TEST_CASE("A simple multi-select toggles rows and adds with the keyboard", "[gui][list]")
{
	ListBox list;
	setup(list);
	list.setSelectionMode(SelectionMode::MultiSimple);

	clickRow(list, 0);
	clickRow(list, 2);
	CHECK(list.selectedIndices() == std::vector<int>{ 0, 2 });
	// A press on a selected row takes it out again - which is the whole of this mode - and moves the
	// current row to where the press landed, because that is where the keyboard now works from.
	clickRow(list, 0);
	CHECK(list.currentIndex() == 0);
	CHECK(list.selectedIndices() == std::vector<int>{ 2 });

	// Arrow keys move the current row *and* add it; Space is the toggle.
	CHECK(pressKey(list, KeyCode::Down));
	CHECK(list.currentIndex() == 1);
	CHECK(list.selectedIndices() == std::vector<int>{ 1, 2 });
	CHECK(pressKey(list, KeyCode::Space));
	CHECK(list.selectedIndices() == std::vector<int>{ 2 });
}

TEST_CASE("An extended multi-select ranges with Shift, toggles with Control", "[gui][list]")
{
	ListBox list;
	setup(list);
	list.setSelectionMode(SelectionMode::MultiExtended);

	clickRow(list, 1);
	CHECK(list.selectedIndices() == std::vector<int>{ 1 });
	// Shift extends from the anchor, not from wherever the current row happens to be.
	clickRow(list, 3, Shift);
	CHECK(list.selectedIndices() == std::vector<int>{ 1, 2, 3 });
	// Control takes one row out without disturbing the rest.
	clickRow(list, 2, Control);
	CHECK(list.selectedIndices() == std::vector<int>{ 1, 3 });
	// A plain press starts over.
	clickRow(list, 0);
	CHECK(list.selectedIndices() == std::vector<int>{ 0 });

	// Shift+Down grows the range, Shift+Up shrinks it again: the anchor stays put.
	CHECK(pressKey(list, KeyCode::Down, Shift));
	CHECK(list.selectedIndices() == std::vector<int>{ 0, 1 });
	CHECK(pressKey(list, KeyCode::Down, Shift));
	CHECK(list.selectedIndices() == std::vector<int>{ 0, 1, 2 });
	CHECK(pressKey(list, KeyCode::Up, Shift));
	CHECK(list.selectedIndices() == std::vector<int>{ 0, 1 });
	// End with Shift reaches the last row in one step.
	CHECK(pressKey(list, KeyCode::End, Shift));
	CHECK(list.selectedIndices() == std::vector<int>{ 0, 1, 2, 3, 4 });
	// And a plain step collapses back to one row.
	CHECK(pressKey(list, KeyCode::Home));
	CHECK(list.selectedIndices() == std::vector<int>{ 0 });
}

TEST_CASE("Dragging a press is a scrub, and a scrub is a range", "[gui][list]")
{
	ListBox list;
	setup(list);
	list.setSelectionMode(SelectionMode::MultiExtended);

	// Press on row 1 and drag down to row 3: the anchor is where the press landed, so the range
	// grows and shrinks under the pointer instead of following it row by row.
	list.setPointerModifiers(0);
	list.onClick(rowPoint(list, 1), 0, 1, 1);
	list.onPointerMove(rowPoint(list, 2));
	list.onPointerMove(rowPoint(list, 3));
	CHECK(list.selectedIndices() == std::vector<int>{ 1, 2, 3 });
	list.onPointerMove(rowPoint(list, 2));
	CHECK(list.selectedIndices() == std::vector<int>{ 1, 2 });
	list.onClick(rowPoint(list, 2), 0, 0, 1);
	CHECK(list.currentIndex() == 2);
}

TEST_CASE("A list that selects nothing still tracks the keyboard row", "[gui][list]")
{
	ListBox list;
	setup(list);
	list.setSelectionMode(SelectionMode::NoSelection);

	clickRow(list, 2);
	CHECK(list.currentIndex() == 2);
	CHECK(list.selectedIndices().empty());
	CHECK_FALSE(list.isSelected(2));

	CHECK(pressKey(list, KeyCode::Down));
	CHECK(list.currentIndex() == 3);
	CHECK(list.selectedIndices().empty());
	// There is nothing to toggle, so Space stays unclaimed rather than pretending.
	CHECK_FALSE(pressKey(list, KeyCode::Space));
}

TEST_CASE("Changing the mode or the items leaves a selection the user can undo", "[gui][list]")
{
	ListBox list;
	setup(list);
	list.setSelectionMode(SelectionMode::MultiSimple);
	clickRow(list, 1);
	clickRow(list, 3);
	REQUIRE(list.selectedCount() == 2);

	// Back to one row: the current one stays and the rest cannot, or the next press would leave a
	// selection the mode cannot represent.
	list.setSelectionMode(SelectionMode::One);
	CHECK(list.selectedIndices() == std::vector<int>{ 3 });

	// The selection follows the item list: a row that no longer exists is not selected.
	list.setSelectionMode(SelectionMode::MultiSimple);
	list.selectAll();
	CHECK(list.selectedCount() == 5);
	list.setItems({ "Alpha", "Beta" });
	CHECK(list.selectedCount() == 2);
	CHECK(list.selectedIndices() == std::vector<int>{ 0, 1 });
}

TEST_CASE("The selection signal fires on the set, not on the current row", "[gui][list]")
{
	ListBox list;
	setup(list);
	list.setSelectionMode(SelectionMode::MultiSimple);

	int selectionChanges = 0;
	int currentChanges = 0;
	list.selectionChanged.connect([&selectionChanges] { ++selectionChanges; });
	list.currentChanged.connect([&currentChanges](int) { ++currentChanges; });

	clickRow(list, 1);
	CHECK(selectionChanges == 1);
	CHECK(currentChanges == 1);
	// The same row again toggles it off: the current row did not move, the set did.
	clickRow(list, 1);
	CHECK(selectionChanges == 2);
	CHECK(currentChanges == 1);

	// Clearing an already empty selection is not a change, so it stays quiet: a signal that fired on
	// every call would make a caller repaint for nothing.
	list.clearSelection();
	CHECK(selectionChanges == 2);
	clickRow(list, 3);
	CHECK(selectionChanges == 3);
	list.clearSelection();
	CHECK(selectionChanges == 4);
	list.clearSelection();
	CHECK(selectionChanges == 4);
}

TEST_CASE("Every selected row is drawn highlighted", "[gui][list]")
{
	ListBox list;
	setup(list);
	list.setSelectionMode(SelectionMode::MultiSimple);
	clickRow(list, 0);
	clickRow(list, 2);
	clickRow(list, 4);
	REQUIRE(list.selectedCount() == 3);

	QuadCounter renderer;
	list.render(renderer);

	// The highlight is the row's membership: three rows, three bars. One bar would be the old
	// "only the current row" behaviour showing through.
	const glm::fvec4 selection = list.listBoxStyle().selection;
	std::size_t highlighted = 0;
	for (const ColouredQuad& quad : renderer.quads) {
		if (std::abs(quad.colour.r - selection.r) < 0.01f
			&& std::abs(quad.colour.g - selection.g) < 0.01f
			&& std::abs(quad.colour.b - selection.b) < 0.01f) {
			++highlighted;
		}
	}
	CHECK(highlighted == 3);
}

} // namespace
