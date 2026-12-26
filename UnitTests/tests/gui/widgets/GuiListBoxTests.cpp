/**
 * @file GuiListBoxTests.cpp
 * @brief `ListBox`: the row model, the viewport, the click hit test and the keyboard.
 *
 * A list has no drawing worth pinning beyond "the rows it shows are the rows it should"; what has
 * to be pinned is the arithmetic nobody can check by eye - which row a click lands on after a
 * scroll, how far a notch moves the viewport, and whether the selection can be moved out of it.
 */
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Ten rows in a 200x100 box: three whole rows of 26 fit, the fourth does not. */
void configure(ListBox& list)
{
	std::vector<std::string> rows;
	for (int index = 0; index < 10; ++index) {
		rows.push_back("Row " + std::to_string(index));
	}
	list.setItems(std::move(rows));
	list.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 100.0f));
}

/** @brief Builds a key event for @p code. */
KeyEvent key(KeyCode code)
{
	KeyEvent event;
	event.code = code;
	return event;
}

/**
 * @brief A point in the middle of the @p visibleRow-th row of @p list, scrolled to the top.
 *
 * The point is derived from the list's own geometry - the frame, the content padding and the pitch
 * - so a change to any of the three cannot silently turn a click test into a test of a different
 * row. Hard-coding "y = 30 is row 1" is how a padding change breaks six unrelated cases.
 */
glm::fvec2 rowPoint(const ListBox& list, int visibleRow)
{
	const ListBoxStyle& style = list.listBoxStyle();
	const glm::fvec4 border = list.frameBorders();
	const float top = border.y + std::max(style.contentPadding.y, 0.0f);
	return glm::fvec2(10.0f, top + (float(visibleRow) + 0.5f) * std::max(style.itemHeight, 1.0f));
}

} // namespace

TEST_CASE("A list box derives its viewport from the rectangle and the row pitch", "[gui][list]")
{
	ListBox list;
	configure(list);
	CHECK(list.itemCount() == 10);
	CHECK(list.visibleCount() == 3);
	CHECK(list.contentHeight() == Catch::Approx(260.0f));
	CHECK(list.maximumTopIndex() == 7);

	// Ten rows, three visible: the first row a click can land on is the top one, and the row under
	// the pointer follows the scroll. The frame and the content padding are part of the geometry, so
	// the row after the first is one pitch below it, not one row height from the top edge.
	list.setTopIndex(4);
	CHECK(list.indexAt(rowPoint(list, 0)) == 4);
	CHECK(list.indexAt(rowPoint(list, 1)) == 5);
	CHECK(list.indexAt(rowPoint(list, 2)) == 6);
	// A point in the padding above the first row is no row at all.
	CHECK(list.indexAt(glm::fvec2(10.0f, list.frameBorders().y + 1.0f)) == -1);
	list.setTopIndex(99);
	CHECK(list.topIndex() == 7);
	list.setTopIndex(-5);
	CHECK(list.topIndex() == 0);
}

TEST_CASE("A list overflow policy chooses scroll, truncation or legacy overdraw", "[gui][list][overflow]")
{
	ListBox list;
	configure(list);
	CHECK(list.overflowPolicy() == ListOverflow::Scroll);
	list.setTopIndex(4);
	CHECK(list.topIndex() == 4);

	list.setOverflowPolicy(ListOverflow::Truncate);
	CHECK(list.topIndex() == 0);
	CHECK(list.maximumTopIndex() == 0);
	list.setTopIndex(5);
	CHECK(list.topIndex() == 0);
	// A truncated list does not consume the wheel: an enclosing scroll area still gets it.
	CHECK_FALSE(list.onWheel(1.0f, rowPoint(list, 0)));

	list.setOverflowPolicy(ListOverflow::Expand);
	CHECK(list.maximumTopIndex() == 7);
	list.setTopIndex(4);
	CHECK(list.topIndex() == 4);
	CHECK(list.onWheel(1.0f, rowPoint(list, 0)));
}

TEST_CASE("A clipped list keeps every row text inside its content rectangle", "[gui][list][overflow]")
{
	class ClipRenderer : public GuiRenderer {
	public:
		std::vector<Lotte::Gfx::PixelRect> clips;
		int pops = 0;
		bool supportsClipping() const noexcept override { return true; }
		void pushClip(const Lotte::Gfx::PixelRect& rect) override { clips.push_back(rect); }
		void popClip() override { ++pops; }
		void render(const ColouredQuad&) override {}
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

	class PlainRenderer : public GuiRenderer {
	public:
		void render(const ColouredQuad&) override {}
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

	std::vector<TextBlock> blocks;
	ListBox list;
	configure(list);
	list.setTextPainter([&blocks](const TextBlock& block, GuiRenderer&) {
		blocks.push_back(block);
	});

	ClipRenderer clipped;
	list.render(clipped);
	REQUIRE(clipped.clips.size() == 1);
	CHECK(clipped.pops == 1);
	const Lotte::Gfx::PixelRect clip = clipped.clips.front();
	CHECK(clip.width > 0.0f);
	CHECK(clip.height > 0.0f);
	// When clipping is available, the partial fourth row is emitted with its full row geometry so
	// the text pass clips it cleanly at the content edge instead of jumping its baseline.
	REQUIRE(blocks.size() == 4);
	for (int i = 0; i < 3; ++i) {
		CHECK(blocks[std::size_t(i)].topLeft.y >= clip.y - 0.01f);
		CHECK(blocks[std::size_t(i)].bottomRight.y <= clip.y + clip.height + 0.01f);
	}
	CHECK(blocks[3].bottomRight.y > clip.y + clip.height - 0.01f);

	// A renderer without a scissor must not spill the partially visible fourth row: the policy
	// falls back to drawing the whole rows only.
	blocks.clear();
	PlainRenderer plain;
	list.render(plain);
	CHECK(blocks.size() == 3);

	// The legacy mode is explicitly allowed to overdraw, and it is the only one that does.
	list.setOverflowPolicy(ListOverflow::Expand);
	blocks.clear();
	list.render(plain);
	CHECK(blocks.size() == 4);
}


TEST_CASE("A list box selects on press and drags the selection", "[gui][list]")
{
	ListBox list;
	configure(list);
	std::vector<int> reported;
	list.currentChanged.connect([&reported](int index) { reported.push_back(index); });

	// Press on row 1, drag to row 2, release there: two selection changes, no activation until the
	// release lands on the row the press started... on a different row, so it activates that one.
	CHECK(list.onClick(rowPoint(list, 1), 0, 1, 1));
	CHECK(list.currentIndex() == 1);
	list.onPointerMove(rowPoint(list, 2));
	CHECK(list.currentIndex() == 2);
	CHECK(list.onClick(rowPoint(list, 2), 0, 0, 1));
	REQUIRE(reported.size() == 2);
	CHECK(reported[0] == 1);
	CHECK(reported[1] == 2);
}

TEST_CASE("A list box scrolls three rows per notch and keeps the selection in view", "[gui][list]")
{
	ListBox list;
	configure(list);
	list.setCurrentIndex(0);
	CHECK(list.topIndex() == 0);

	CHECK(list.onWheel(-1.0f, glm::fvec2(10.0f, 10.0f)));
	CHECK(list.topIndex() == 3);
	CHECK(list.currentIndex() == 0);
	// The wheel is the viewport's, not the selection's: stepping back returns the view without
	// moving the current row. A positive wheel is away from the user, so it scrolls back up.
	CHECK(list.onWheel(1.0f, glm::fvec2(10.0f, 10.0f)));
	CHECK(list.topIndex() == 0);

	// Moving the selection past the viewport scrolls it, and no further.
	list.setCurrentIndex(9);
	CHECK(list.topIndex() == 7);
	CHECK(list.currentIndex() == 9);
	// A wheel outside the rectangle belongs to whatever is under it.
	CHECK_FALSE(list.onWheel(1.0f, glm::fvec2(400.0f, 400.0f)));
}

TEST_CASE("A list box moves its selection with the keyboard", "[gui][list]")
{
	ListBox list;
	configure(list);
	std::vector<int> activated;
	list.activated.connect([&activated](int index) { activated.push_back(index); });

	CHECK(list.keyPress(key(KeyCode::Down)));
	CHECK(list.currentIndex() == 0);
	CHECK(list.keyPress(key(KeyCode::Down)));
	CHECK(list.currentIndex() == 1);
	CHECK(list.keyPress(key(KeyCode::End)));
	CHECK(list.currentIndex() == 9);
	CHECK(list.topIndex() == 7);
	CHECK(list.keyPress(key(KeyCode::Home)));
	CHECK(list.currentIndex() == 0);
	CHECK(list.topIndex() == 0);
	CHECK(list.keyPress(key(KeyCode::PageDown)));
	CHECK(list.currentIndex() == 2);

	// Enter commits the current row; Escape is left for whoever opened the list.
	CHECK(list.keyPress(key(KeyCode::Enter)));
	REQUIRE(activated.size() == 1);
	CHECK(activated[0] == 2);
	CHECK_FALSE(list.keyPress(key(KeyCode::Escape)));

	// A release is not a press, and a disabled list ignores both.
	KeyEvent release = key(KeyCode::Down);
	release.pressed = false;
	CHECK_FALSE(list.keyPress(release));
	list.setFlag<WidgetStateFlag::Enabled>(false);
	CHECK_FALSE(list.keyPress(key(KeyCode::Down)));
}

TEST_CASE("A list box clamps its selection when the items shrink", "[gui][list]")
{
	ListBox list;
	configure(list);
	list.setCurrentIndex(9);
	list.setItems({ "Only" });
	CHECK(list.itemCount() == 1);
	CHECK(list.currentIndex() == 0);
	CHECK(list.topIndex() == 0);
	CHECK(list.maximumTopIndex() == 0);
	list.setItems({});
	CHECK(list.currentIndex() == -1);
	CHECK(list.itemCount() == 0);
}


TEST_CASE("A themed list wears its body nine-sliced and keeps its rows off the border", "[gui][list]")
{
	// The regression that made a drop-down look transposed: the body used to be drawn as one
	// stretched quad, so a 10 px rim became a fifth of a tall list and the rows ended up on top of it.
	// The body is nine quads now, and the rows start where those quads say the inner edge is.
	class BodyTheme : public Theme {
	public:
		std::string_view name() const override { return "BodyTheme"; }
		std::optional<ThemeSkin> skin(ThemeElement element, WidgetState state) const override
		{
			(void)state;
			if (element != ThemeElement::TableView) {
				return std::nullopt;
			}
			ThemeSkin skin;
			skin.binding.texture = 11u;
			skin.sourceSize = glm::fvec2(64.0f, 48.0f);
			skin.slice.left = 10.0f;
			skin.slice.top = 10.0f;
			skin.slice.right = 10.0f;
			skin.slice.bottom = 10.0f;
			return skin;
		}
		Lotte::Text::TextAttributes textStyle(ThemeTextRole role, WidgetState state) const override
		{
			(void)role;
			(void)state;
			return Lotte::Text::TextAttributes{};
		}
		ThemeMetrics metrics(ThemeElement element) const override
		{
			(void)element;
			return ThemeMetrics{};
		}
	};

	class RecordingRenderer : public GuiRenderer {
	public:
		std::vector<ColouredTexturedQuad> texturedQuads;
		void render(const ColouredQuad&) override {}
		void render(const GradientQuad&) override {}
		void render(const ColouredTriangle&) override {}
		void render(const GradientTriangle&) override {}
		void render(const ColouredLine&) override {}
		void render(const GradientLine&) override {}
		void render(const TexturedQuad&) override {}
		void render(const ColouredTexturedQuad& target) override { texturedQuads.push_back(target); }
		void render(const GradientTexturedQuad&) override {}
		void flush() override {}
	};

	BodyTheme theme;
	ListBox list;
	configure(list);
	list.setTheme(&theme);
	// A 200x100 body: the first row starts below the 10 px top band *and* below the content padding,
	// and the band is the authored 10 px even though the skin's source is 48 px tall - that is the
	// whole point of slicing.
	CHECK(list.frameBorders() == glm::fvec4(10.0f));
	CHECK(list.indexAt(rowPoint(list, 0)) == 0);
	CHECK(list.indexAt(rowPoint(list, 1)) == 1);
	// A point on the border, and a point in the padding just inside it, are no row at all: the gap
	// is the reason the first row does not sit on the art.
	CHECK(list.indexAt(glm::fvec2(10.0f, 8.0f)) == -1);
	CHECK(list.indexAt(glm::fvec2(10.0f, 12.0f)) == -1);

	RecordingRenderer renderer;
	list.render(renderer);
	CHECK(renderer.texturedQuads.size() >= 9);
	// The body's nine quads come first: the corners keep the authored 10 px, the middle stretches.
	const ColouredTexturedQuad& corner = renderer.texturedQuads.front();
	CHECK(corner.topLeft == glm::fvec2(0.0f, 0.0f));
	CHECK(corner.bottomRight == glm::fvec2(10.0f, 10.0f));

	// And the rows live strictly inside the frame plus its padding, which is what the highlight bar
	// is drawn in: the first row's top is the border and the padding below it, never the border
	// itself.
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	list.rowRect(0, topLeft, bottomRight);
	CHECK(topLeft.y == Catch::Approx(10.0f + list.listBoxStyle().contentPadding.y));
	CHECK(topLeft.x == Catch::Approx(10.0f + list.listBoxStyle().contentPadding.x));
	CHECK(bottomRight.x == Catch::Approx(200.0f - 10.0f - list.listBoxStyle().contentPadding.x));
}

TEST_CASE("A list can read its rows from an item model", "[gui][listbox][model]")
{
	auto model = std::make_shared<StringItemModel>(std::vector<std::string> { "one", "two" });
	ListBox list;
	list.setModel(model);
	CHECK(list.model() == model);
	CHECK(list.itemCount() == 2);
	CHECK(list.itemText(0) == "one");
	CHECK(list.itemText(1) == "two");
	CHECK(list.items().empty());
	list.setCurrentIndex(1);
	CHECK(list.currentIndex() == 1);

	// The host changes the backing store, then asks the list to re-clamp.
	model->setItems({ "one", "two", "three" });
	list.refreshModel();
	CHECK(list.itemCount() == 3);
	CHECK(list.itemText(2) == "three");

	// A model can answer heights; the fixed pitch is the fallback.
	struct TallModel : ItemModel {
		int count() const override { return 1; }
		std::string text(int) const override { return "tall"; }
		float height(int) const override { return 42.0f; }
	};
	list.setModel(std::make_shared<TallModel>());
	CHECK(list.rowHeight(0) == 42.0f);

	// Stored items are a row source too, and they clear the model.
	list.setItems({ "back" });
	CHECK_FALSE(list.model());
	CHECK(list.itemText(0) == "back");
}

TEST_CASE("MultiColumn flows rows into columns and pages sideways", "[gui][listbox][multicol]")
{
	ListBoxStyle style;
	style.frameWidth = 0.0f;
	style.contentPadding = glm::fvec2(0.0f);
	style.itemHeight = 20.0f;
	style.columnWidth = 100.0f;
	style.scrollIndicator = 0.0f;
	ListBox list;
	list.setListBoxStyle(style);
	list.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	list.setMultiColumn(true);
	list.setItems({ "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11" });
	CHECK(list.multiColumn());

	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	list.rowRect(0, topLeft, bottomRight);
	CHECK(topLeft == glm::fvec2(0.0f));
	CHECK(bottomRight == glm::fvec2(100.0f, 20.0f));
	list.rowRect(5, topLeft, bottomRight);
	CHECK(topLeft == glm::fvec2(100.0f, 0.0f));

	CHECK(list.indexAt(glm::fvec2(150.0f, 10.0f)) == 5);
	CHECK(list.indexAt(glm::fvec2(250.0f, 10.0f)) == -1);
	CHECK(list.indexAt(glm::fvec2(50.0f, 110.0f)) == -1);

	list.setFirstColumn(1);
	CHECK(list.firstColumn() == 1);
	list.rowRect(5, topLeft, bottomRight);
	CHECK(topLeft.x == 0.0f);
	CHECK(list.indexAt(glm::fvec2(50.0f, 10.0f)) == 5);
	list.onWheel(1.0f, glm::fvec2(50.0f, 10.0f));
	CHECK(list.firstColumn() == 1); // clamped: two columns fit
}

TEST_CASE("ListBoxStyle scales pixel dimensions and supports a separate row factor", "[gui][listbox]")
{
	ListBoxStyle base;
	const ListBoxStyle scaled = base.scaled(1.5f, 2.0f);
	CHECK(scaled.itemHeight == Catch::Approx(base.itemHeight * 2.0f));
	CHECK(scaled.contentPadding.x == Catch::Approx(base.contentPadding.x * 1.5f));
	CHECK(scaled.contentPadding.y == Catch::Approx(base.contentPadding.y * 1.5f));
	CHECK(scaled.textPadding == Catch::Approx(base.textPadding * 1.5f));
	CHECK(scaled.frameWidth == Catch::Approx(base.frameWidth * 1.5f));
}
