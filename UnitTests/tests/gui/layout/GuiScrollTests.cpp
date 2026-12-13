/**
 * @file GuiScrollTests.cpp
 * @brief `ScrollBar`'s page gesture and `ScrollArea`'s offset, layout and clip bracket.
 *
 * The scroll area is the first consumer of `GuiRenderer::pushClip`, so these tests use a renderer
 * that *honours* clipping and remembers the clip depth each quad was recorded at: that is the only
 * way to assert "the child was drawn inside the viewport" without a GPU.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Core/LteGuiRootNode.hpp>
#include <Lotte/Gui/Controls/LteScrollArea.hpp>
#include <Lotte/Gui/Controls/LteScrollBar.hpp>
#include <cstddef>
#include <memory>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that honours clips and remembers the depth of every quad. */
class ClippingRenderer : public GuiRenderer {
public:
	struct RecordedQuad {
		ColouredQuad quad;
		std::size_t clipDepth = 0;
	};

	std::vector<RecordedQuad> quads;
	std::vector<Lotte::Gfx::PixelRect> clips;
	int pushes = 0;
	int pops = 0;

	bool supportsClipping() const noexcept override { return true; }
	void pushClip(const Lotte::Gfx::PixelRect& rect) override
	{
		clips.push_back(rect);
		++pushes;
	}
	void popClip() override
	{
		if (!clips.empty()) {
			clips.pop_back();
		}
		++pops;
	}

	void render(const ColouredQuad& target) override
	{
		quads.push_back(RecordedQuad { target, clips.size() });
	}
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

/** @brief Places a widget on a fixed rectangle. */
template <typename WidgetT>
void place(WidgetT& widget, float left, float top, float right, float bottom)
{
	widget.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

} // namespace

TEST_CASE("A scroll bar pages on the groove and drags on the thumb", "[gui][scroll]")
{
	ScrollBar bar(SliderOrientation::Vertical);
	place(bar, 0.0f, 0.0f, 20.0f, 200.0f);
	bar.setRange(0.0f, 100.0f);
	bar.setPageFraction(0.5f);
	CHECK(bar.pageFraction() == Catch::Approx(0.5f));
	CHECK(bar.value() == Catch::Approx(0.0f));
	// The bar is a slider with the scrollbar parts, not a second widget.
	CHECK(bar.trackThemeElement() == ThemeElement::ScrollTrack);
	CHECK(bar.thumbThemeElement() == ThemeElement::ScrollThumb);
	// A vertical scroll bar's zero is the top edge; the same slider would put it at the bottom.
	CHECK(bar.fractionAt(glm::fvec2(10.0f, 0.0f)) == Catch::Approx(0.0f));
	CHECK(bar.fractionAt(glm::fvec2(10.0f, 199.0f)) == Catch::Approx(1.0f));

	// A press far below the thumb pages towards the pointer instead of jumping there.
	CHECK(bar.onClick(glm::fvec2(10.0f, 180.0f), 0, 1, 1));
	CHECK(bar.value() == Catch::Approx(50.0f));
	CHECK_FALSE(bar.pressed());
	bar.onClick(glm::fvec2(10.0f, 180.0f), 0, 0, 1);

	// ... and one near the other end pages back. A vertical scroll bar's fraction 0 is at
	// the top, so the "page up" press is near the top edge.
	CHECK(bar.onClick(glm::fvec2(10.0f, 4.0f), 0, 1, 1));
	CHECK(bar.value() == Catch::Approx(0.0f));
	bar.onClick(glm::fvec2(10.0f, 4.0f), 0, 0, 1);

	// pageUp/pageDown are the keyboard/arrow form of the same move.
	bar.pageDown();
	CHECK(bar.value() == Catch::Approx(50.0f));
	bar.pageUp();
	CHECK(bar.value() == Catch::Approx(0.0f));

	// A press inside the thumb's band starts a drag (the slider's own gesture), not a page.
	const float thumbMiddleY = bar.thumbSizePixels().y * 0.5f;
	CHECK(bar.onClick(glm::fvec2(10.0f, thumbMiddleY), 0, 1, 1));
	CHECK(bar.pressed());
	CHECK(bar.value() == Catch::Approx(0.0f));
	bar.onClick(glm::fvec2(10.0f, thumbMiddleY), 0, 0, 1);
}

TEST_CASE("A scroll area clamps its offset and moves its children", "[gui][scroll]")
{
	ScrollArea area;
	place(area, 100.0f, 100.0f, 300.0f, 300.0f);
	area.setContentSize(glm::fvec2(200.0f, 600.0f));

	auto child = std::make_shared<Button>();
	area.addChild(child, glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 600.0f));

	// Tall content: the vertical band appears, the horizontal one does not.
	area.layout();
	CHECK(area.verticalBarVisible());
	CHECK_FALSE(area.horizontalBarVisible());
	CHECK(area.maximumScrollOffset().y == Catch::Approx(400.0f));
	// The band is taken out of the viewport, so the clip is narrower than the widget.
	CHECK(area.viewportRect().width == Catch::Approx(200.0f - area.barThickness()));
	CHECK(area.viewportRect().height == Catch::Approx(200.0f));

	// The offset clamps to the scrollable extent and moves the child by exactly that much.
	area.setScrollOffset(glm::fvec2(0.0f, 1000.0f));
	CHECK(area.scrollOffset().y == Catch::Approx(400.0f));
	CHECK(child->topLeft().y == Catch::Approx(100.0f - 400.0f));
	CHECK(child->bottomRight().y == Catch::Approx(100.0f + 600.0f - 400.0f));

	area.scrollBy(glm::fvec2(0.0f, -150.0f));
	CHECK(area.scrollOffset().y == Catch::Approx(250.0f));
	CHECK(child->topLeft().y == Catch::Approx(100.0f - 250.0f));

	// The bar's range and value follow the offset; a page scroll moves by one viewport.
	CHECK(area.verticalBar().maximum() == Catch::Approx(400.0f));
	CHECK(area.verticalBar().value() == Catch::Approx(250.0f));
	area.verticalBar().pageDown();
	CHECK(area.scrollOffset().y > 250.0f);
	CHECK(area.scrollOffset().y <= 400.0f);

	// Wide content brings the horizontal band in as well, and both bands shrink the clip.
	area.setContentSize(glm::fvec2(900.0f, 600.0f));
	CHECK(area.horizontalBarVisible());
	CHECK(area.viewportRect().width == Catch::Approx(200.0f - area.barThickness()));
	CHECK(area.viewportRect().height == Catch::Approx(200.0f - area.barThickness()));

	// A content smaller than the viewport hides both bars and pins the offset.
	area.setContentSize(glm::fvec2(10.0f, 10.0f));
	CHECK_FALSE(area.verticalBarVisible());
	CHECK_FALSE(area.horizontalBarVisible());
	CHECK(area.scrollOffset() == glm::fvec2(0.0f));
}

TEST_CASE("A scroll area brackets its children with a clip", "[gui][scroll]")
{
	ClippingRenderer renderer;
	ScrollArea area;
	place(area, 0.0f, 0.0f, 100.0f, 100.0f);
	area.setContentSize(glm::fvec2(100.0f, 400.0f));

	auto child = std::make_shared<Button>();
	area.addChild(child, glm::fvec2(0.0f, 0.0f), glm::fvec2(50.0f, 50.0f));
	area.render(renderer);

	// One clip pair around the content; the bar is drawn after it.
	CHECK(renderer.pushes == 1);
	CHECK(renderer.pops == 1);
	REQUIRE_FALSE(renderer.quads.empty());
	CHECK(renderer.quads.front().clipDepth == 1);
	CHECK(renderer.quads.back().clipDepth == 0);
	CHECK(area.viewportRect().x == 0.0f);
	CHECK(area.viewportRect().y == 0.0f);

	// The area paints its own subtree, so the render list records only the area.
	CHECK(area.rendersOwnChildren());
	RenderList list;
	area.updateRenderList(list, 0, true, false);
	CHECK(list.size() == 1);

	// A renderer that cannot clip still draws the content, unclipped.
	class NoClipRenderer : public ClippingRenderer {
	public:
		bool supportsClipping() const noexcept override { return false; }
	};
	NoClipRenderer plain;
	area.render(plain);
	CHECK(plain.pushes == 0);
	CHECK_FALSE(plain.quads.empty());
}

TEST_CASE("A scroll area forwards input to the child under the pointer", "[gui][scroll]")
{
	ScrollArea area;
	place(area, 0.0f, 0.0f, 200.0f, 200.0f);
	area.setContentSize(glm::fvec2(200.0f, 600.0f));
	auto button = std::make_shared<Button>();
	area.addChild(button, glm::fvec2(0.0f, 0.0f), glm::fvec2(100.0f, 40.0f));
	int clicks = 0;
	button->clicked.connect([&clicks](AbstractButton*) { ++clicks; });
	area.layout();

	// Press and release inside the button, expressed as area-local offsets.
	CHECK(area.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1));
	CHECK(area.onClick(glm::fvec2(10.0f, 10.0f), 0, 0, 1));
	CHECK(clicks == 1);

	// A click on the empty part of the viewport is nobody's.
	CHECK_FALSE(area.onClick(glm::fvec2(150.0f, 150.0f), 0, 1, 1));

	// Scrolling moves the child out from under the pointer, and the click finds nothing.
	area.setScrollOffset(glm::fvec2(0.0f, 150.0f));
	CHECK_FALSE(area.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1));
	CHECK(clicks == 1);
}

TEST_CASE("A wheel notch scrolls a tenth of the viewport", "[gui][scroll]")
{
	ScrollArea area;
	place(area, 0.0f, 0.0f, 200.0f, 200.0f);
	area.setContentSize(glm::fvec2(200.0f, 600.0f));
	area.layout();

	// One notch is a tenth of the viewport. A positive wheel is away from the user (up), so it
	// is the negative notch that moves further down the content.
	CHECK(area.onWheel(1.0f, glm::fvec2(10.0f, 10.0f)));
	CHECK(area.scrollOffset().y == Catch::Approx(0.0f));
	CHECK(area.onWheel(-1.0f, glm::fvec2(10.0f, 10.0f)));
	CHECK(area.scrollOffset().y == Catch::Approx(20.0f));
	CHECK(area.onWheel(1.0f, glm::fvec2(10.0f, 10.0f)));
	CHECK(area.scrollOffset().y == Catch::Approx(0.0f));

	// A wheel outside the area belongs to whatever is under it.
	CHECK_FALSE(area.onWheel(1.0f, glm::fvec2(400.0f, 400.0f)));
	// And the top of the content cannot scroll up further, but the notch is still consumed.
	CHECK(area.onWheel(1.0f, glm::fvec2(10.0f, 10.0f)));
	CHECK(area.scrollOffset().y == Catch::Approx(0.0f));
}

TEST_CASE("A hidden container takes its subtree out of the render list", "[gui][scroll]")
{
	ScrollArea area;
	place(area, 0.0f, 0.0f, 200.0f, 200.0f);
	area.setContentSize(glm::fvec2(200.0f, 600.0f));
	auto child = std::make_shared<Button>();
	area.addChild(child, glm::fvec2(0.0f, 0.0f), glm::fvec2(100.0f, 40.0f));

	RenderList list;
	area.updateRenderList(list, 0, true, false);
	REQUIRE(list.size() == 1);

	// A combo box used to leave its header and rows on the screen after its screen was hidden,
	// because only the node's own render() honoured `hidden`.
area.setHidden(true);
list.clear();
area.updateRenderList(list, 0, true, false);
CHECK(list.empty());
CHECK_FALSE(area.visible());

area.setHidden(false);
list.clear();
area.updateRenderList(list, 0, true, false);
CHECK(list.size() == 1);
}
