/**
 * @file GuiListRowTests.cpp
 * @brief Variable row heights and per-row icons in `ListBox`.
 *
 * The fixed-pitch list is covered by `GuiListBoxTests`; these cases pin the two extensions the
 * reference calls `MeasureItem` and an image column: the same row index, a different height, and an
 * atlas region that shifts the caption instead of overlapping it.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that records the two primitives a row icon and a highlight use. */
class RowRecorder : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	std::vector<ColouredTexturedQuad> textured;
	void render(const ColouredQuad& quad) override { quads.push_back(quad); }
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad& quad) override { textured.push_back(quad); }
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

/** @brief Records the text blocks the list paints. */
struct Painter {
	std::vector<TextBlock> blocks;
	TextPainter painter()
	{
		return [this](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); };
	}
};

/** @brief A list with no frame or padding, so the arithmetic is the rows alone. */
void configurePlainList(ListBox& list)
{
	ListBoxStyle style;
	style.frameWidth = 0.0f;
	style.contentPadding = glm::fvec2(0.0f);
	style.textPadding = 8.0f;
	style.rowIconGap = 6.0f;
	style.itemHeight = 26.0f;
	style.scrollIndicator = 0.0f;
	list.setListBoxStyle(style);
	list.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
}

} // namespace

TEST_CASE("A row-height provider changes the geometry without changing the row indices",
		  "[gui][list][rows]")
{
	ListBox list;
	configurePlainList(list);
	list.setRowHeightProvider([](int index) {
		static const float heights[] = { 20.0f, 40.0f, 30.0f };
		return index >= 0 && index < 3 ? heights[index] : 26.0f;
	});
	list.setItems({ "a", "b", "c" });

	CHECK(list.rowHeight(0) == 20.0f);
	CHECK(list.rowHeight(1) == 40.0f);
	CHECK(list.contentHeight() == 90.0f);
	CHECK(list.visibleCount() == 3);

	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	list.rowRect(0, topLeft, bottomRight);
	CHECK(topLeft.y == 0.0f);
	CHECK(bottomRight.y == 20.0f);
	list.rowRect(1, topLeft, bottomRight);
	CHECK(topLeft.y == 20.0f);
	CHECK(bottomRight.y == 60.0f);
	list.rowRect(2, topLeft, bottomRight);
	CHECK(topLeft.y == 60.0f);
	CHECK(bottomRight.y == 90.0f);

	CHECK(list.indexAt(glm::fvec2(10.0f, 5.0f)) == 0);
	CHECK(list.indexAt(glm::fvec2(10.0f, 25.0f)) == 1);
	CHECK(list.indexAt(glm::fvec2(10.0f, 61.0f)) == 2);
	CHECK(list.indexAt(glm::fvec2(10.0f, 85.0f)) == 2);
	CHECK(list.indexAt(glm::fvec2(10.0f, 95.0f)) == -1);
	CHECK(list.indexAt(glm::fvec2(10.0f, 100.0f)) == -1);

	// Everything fits, so there is nothing to scroll: the maximum top is zero.
	CHECK(list.maximumTopIndex() == 0);

	// A shorter viewport scrolls. The top row moves; the rows keep their own heights and the
	// offsets follow from them.
	list.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 50.0f));
	list.setTopIndex(1);
	list.rowRect(0, topLeft, bottomRight);
	CHECK(topLeft.y == -20.0f);
	list.rowRect(1, topLeft, bottomRight);
	CHECK(topLeft.y == 0.0f);
	list.rowRect(2, topLeft, bottomRight);
	CHECK(topLeft.y == 40.0f);

	// A viewport too short for row 2 from the top scrolls just enough to keep it whole.
	list.setTopIndex(0);
	list.setCurrentIndex(2, true);
	CHECK(list.topIndex() == 2);
	list.rowRect(2, topLeft, bottomRight);
	CHECK(topLeft.y == 0.0f);
	CHECK(bottomRight.y == 30.0f);

	// Changing the provider re-derives the content height; the item vector is untouched.
	list.setRowHeightProvider([](int) { return 50.0f; });
	CHECK(list.contentHeight() == 150.0f);
	CHECK(list.rowHeight(1) == 50.0f);
}

TEST_CASE("A row icon is drawn at the row's left and shifts its caption", "[gui][list][icon]")
{
	ListBox list;
	configurePlainList(list);
	list.setItems({ "Alpha", "Beta" });
	Painter painter;
	list.setTextPainter(painter.painter());

	ListRowIcon icon;
	icon.binding.texture = 42u;
	icon.coordinates.first = glm::fvec2(0.25f, 0.5f);
	icon.coordinates.second = glm::fvec2(0.75f, 0.75f);
	icon.size = glm::fvec2(16.0f);
	REQUIRE(icon.visible());
	list.setRowIcon(0, icon);
	CHECK(list.rowIcon(0).visible());
	CHECK_FALSE(list.rowIcon(1).visible());
	CHECK_FALSE(list.rowIcon(9).visible());

	RowRecorder renderer;
	list.render(renderer);
	REQUIRE(renderer.textured.size() == 1);
	CHECK(renderer.textured[0].binding.texture == 42u);
	CHECK(renderer.textured[0].uv[0] == glm::fvec2(0.25f, 0.5f));
	CHECK(renderer.textured[0].uv[1] == glm::fvec2(0.75f, 0.75f));
	CHECK(renderer.textured[0].topLeft == glm::fvec2(8.0f, 5.0f));
	CHECK(renderer.textured[0].bottomRight == glm::fvec2(24.0f, 21.0f));

	// The icon is 16 wide plus the six-pixel gap; the row without one starts at the padding.
	REQUIRE(painter.blocks.size() == 2);
	CHECK(painter.blocks[0].text == "Alpha");
	CHECK(painter.blocks[0].topLeft.x == 30.0f);
	CHECK(painter.blocks[1].text == "Beta");
	CHECK(painter.blocks[1].topLeft.x == 8.0f);

	// A new item list keeps the icons it still has room for and drops the rest.
	list.setItems({ "Only" });
	CHECK(list.rowIcon(0).visible());
	CHECK_FALSE(list.rowIcon(1).visible());
	CHECK(list.rowIcon(0).binding.texture == 42u);
}
