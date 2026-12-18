/**
 * @file GuiSplitterTests.cpp
 * @brief The two-pane container: geometry, the clamp, the drag and the keyboard.
 *
 * A splitter has no content model to test; what it has is arithmetic that must agree with the
 * mouse and the arrow keys. These cases pin the pane rectangles, the minimum clamp, the grab offset,
 * the forwarding of a press that did not land on the divider, and the divider the painter sees.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that records the quads the splitter submits. */
class QuadRecorder : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	void render(const ColouredQuad& quad) override { quads.push_back(quad); }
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
void place(Widget& widget, float left, float top, float right, float bottom)
{
	widget.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

/** @brief A key press with optional modifiers. */
KeyEvent key(KeyCode code, KeyModifiers modifiers = 0)
{
	KeyEvent event;
	event.code = code;
	event.modifiers = modifiers;
	return event;
}

/** @brief A splitter with an 8-pixel divider and 40-pixel minimums. */
void configure(Splitter& splitter)
{
	SplitterStyle style;
	style.dividerThickness = 8.0f;
	style.minSize = 40.0f;
	style.minExtra = 40.0f;
	style.gripThickness = 2.0f;
	style.gripSpread = 12.0f;
	style.keyboardStep = 8.0f;
	splitter.setSplitterStyle(style);
}

} // namespace

TEST_CASE("A splitter places its panes around the divider and clamps the position", "[gui][splitter]")
{
	Splitter splitter;
	configure(splitter);
	place(splitter, 0.0f, 0.0f, 400.0f, 200.0f);
	splitter.setSplitPosition(120.0f);

	CHECK(splitter.splitPosition() == 120.0f);
	const Lotte::Gfx::PixelRect first = splitter.paneRect(0);
	CHECK(first.x == 0.0f);
	CHECK(first.y == 0.0f);
	CHECK(first.width == 120.0f);
	CHECK(first.height == 200.0f);
	const Lotte::Gfx::PixelRect divider = splitter.dividerRect();
	CHECK(divider.x == 120.0f);
	CHECK(divider.y == 0.0f);
	CHECK(divider.width == 8.0f);
	CHECK(divider.height == 200.0f);
	const Lotte::Gfx::PixelRect second = splitter.paneRect(1);
	CHECK(second.x == 128.0f);
	CHECK(second.width == 272.0f);

	// Both minimums are honoured: 40 on the left, 40 plus the divider on the right.
	splitter.setSplitPosition(-10.0f);
	CHECK(splitter.splitPosition() == 40.0f);
	splitter.setSplitPosition(1000.0f);
	CHECK(splitter.splitPosition() == 352.0f);

	// A fresh splitter centres the divider on its first layout.
	Splitter centred;
	configure(centred);
	place(centred, 0.0f, 0.0f, 400.0f, 200.0f);
	centred.layout();
	CHECK(centred.splitPosition() == 196.0f);

	// Horizontal reverses the axes: the first pane is on top.
	Splitter horizontal;
	configure(horizontal);
	horizontal.setOrientation(SplitOrientation::Horizontal);
	place(horizontal, 0.0f, 0.0f, 400.0f, 200.0f);
	horizontal.setSplitPosition(80.0f);
	const Lotte::Gfx::PixelRect top = horizontal.paneRect(0);
	CHECK(top.width == 400.0f);
	CHECK(top.height == 80.0f);
	const Lotte::Gfx::PixelRect horizontalDivider = horizontal.dividerRect();
	CHECK(horizontalDivider.y == 80.0f);
	CHECK(horizontalDivider.height == 8.0f);
	const Lotte::Gfx::PixelRect bottom = horizontal.paneRect(1);
	CHECK(bottom.y == 88.0f);
	CHECK(bottom.height == 112.0f);

	// The ratio is taken over the movable span, not the whole widget.
	Splitter ratio;
	configure(ratio);
	place(ratio, 0.0f, 0.0f, 400.0f, 200.0f);
	ratio.setSplitRatio(0.25f);
	CHECK(ratio.splitPosition() == Catch::Approx(98.0f)); // (400 - 8) * 0.25
	CHECK(ratio.splitRatio() == Catch::Approx(0.25f));
	ratio.setSplitRatio(-1.0f);
	CHECK(ratio.splitPosition() == 40.0f);
	CHECK(ratio.splitRatio() == Catch::Approx(40.0f / 392.0f));
}

TEST_CASE("A splitter squeezes the second pane when the minimums cannot both fit", "[gui][splitter]")
{
	Splitter splitter;
	configure(splitter);
	place(splitter, 0.0f, 0.0f, 30.0f, 20.0f);
	splitter.setSplitPosition(15.0f);
	// 30 - 8 - 40 is negative, so the position clamps to zero and the second pane is what is left.
	CHECK(splitter.splitPosition() == 0.0f);
	const Lotte::Gfx::PixelRect first = splitter.paneRect(0);
	CHECK(first.width == 0.0f);
	const Lotte::Gfx::PixelRect divider = splitter.dividerRect();
	CHECK(divider.width == 8.0f);
	const Lotte::Gfx::PixelRect second = splitter.paneRect(1);
	CHECK(second.x == 8.0f);
	CHECK(second.width == 22.0f);
}

TEST_CASE("Dragging the divider preserves the grab offset and reports each move", "[gui][splitter]")
{
	Splitter splitter;
	configure(splitter);
	place(splitter, 100.0f, 50.0f, 500.0f, 250.0f);
	splitter.setSplitPosition(150.0f);
	std::vector<float> reported;
	splitter.splitPositionChanged.connect(
		[&reported](Splitter*, float value) { reported.push_back(value); });

	// Grab the divider two pixels past its left edge: the pointer is at 252, the divider at 250..
	CHECK(splitter.onClick(glm::fvec2(152.0f, 100.0f), 0, 1, 1));
	CHECK(splitter.getFlag(WidgetStateFlag::Clicked));
	splitter.onPointerMove(glm::fvec2(192.0f, 100.0f));
	CHECK(splitter.splitPosition() == 190.0f); // +40, not +42: the grab offset is kept
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == 190.0f);

	// Motion outside the widget while the drag is live still moves it, and clamps at the end.
	splitter.onPointerMove(glm::fvec2(600.0f, 100.0f));
	CHECK(splitter.splitPosition() == 352.0f);
	CHECK(splitter.onClick(glm::fvec2(600.0f, 100.0f), 0, 0, 1));
	CHECK_FALSE(splitter.getFlag(WidgetStateFlag::Clicked));

	// A press on a pane is not a divider press, and a press in a pane with no pane widget is not
	// consumed by the splitter.
	splitter.setSplitPosition(150.0f);
	CHECK_FALSE(splitter.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1));
}

TEST_CASE("A splitter forwards a pane click and lays the panes out on a resize", "[gui][splitter]")
{
	Splitter splitter;
	configure(splitter);
	auto first = std::make_shared<Button>();
	auto second = std::make_shared<Button>();
	int clicks = 0;
	first->clicked.connect([&clicks](AbstractButton*) { ++clicks; });
	splitter.setPanes(first, second);
	place(splitter, 0.0f, 0.0f, 400.0f, 200.0f);
	splitter.setSplitPosition(120.0f);

	REQUIRE(splitter.firstPane() == first.get());
	REQUIRE(splitter.secondPane() == second.get());
	CHECK(first->topLeft() == glm::fvec2(0.0f, 0.0f));
	CHECK(first->bottomRight() == glm::fvec2(120.0f, 200.0f));
	CHECK(second->topLeft() == glm::fvec2(128.0f, 0.0f));

	// A full press/release inside the first pane goes through the splitter to the button.
	CHECK(splitter.onClick(glm::fvec2(60.0f, 100.0f), 0, 1, 1));
	CHECK(splitter.onClick(glm::fvec2(60.0f, 100.0f), 0, 0, 1));
	CHECK(clicks == 1);

	// A press on the divider is a drag, not a pane click.
	CHECK(splitter.onClick(glm::fvec2(124.0f, 100.0f), 0, 1, 1));
	CHECK(splitter.onClick(glm::fvec2(124.0f, 100.0f), 0, 0, 1));
	CHECK(clicks == 1);

	// A resize clamps the stored position and moves both panes with it.
	place(splitter, 0.0f, 0.0f, 150.0f, 100.0f);
	splitter.layout();
	CHECK(splitter.splitPosition() == 102.0f); // 150 - 8 - 40
	CHECK(second->bottomRight() == glm::fvec2(150.0f, 100.0f));

	std::vector<Widget*> children;
	splitter.iterateOverChildren([&children](Renderable& child) {
		children.push_back(dynamic_cast<Widget*>(&child));
	});
	REQUIRE(children.size() == 2);
	CHECK(children[0] == first.get());
	CHECK(children[1] == second.get());
}


TEST_CASE("A splitter moves with the arrows and draws a grip", "[gui][splitter]")
{
	Splitter splitter;
	configure(splitter);
	place(splitter, 0.0f, 0.0f, 400.0f, 200.0f);
	splitter.setSplitPosition(100.0f);

	CHECK(splitter.keyPress(key(KeyCode::Right)));
	CHECK(splitter.splitPosition() == 108.0f);
	CHECK(splitter.keyPress(key(KeyCode::Right, static_cast<KeyModifiers>(KeyModifier::Shift))));
	CHECK(splitter.splitPosition() == 140.0f);
	CHECK(splitter.keyPress(key(KeyCode::End)));
	CHECK(splitter.splitPosition() == 352.0f);
	CHECK(splitter.keyPress(key(KeyCode::Home)));
	CHECK(splitter.splitPosition() == 40.0f);
	CHECK_FALSE(splitter.keyPress(key(KeyCode::Up)));

	splitter.setOrientation(SplitOrientation::Horizontal);
	CHECK(splitter.keyPress(key(KeyCode::Down)));
	CHECK(splitter.splitPosition() == 48.0f);
	CHECK_FALSE(splitter.keyPress(key(KeyCode::Right)));

	// The divider is one quad and the grip is three more. Without panes, nothing else is drawn.
	Splitter painted;
	configure(painted);
	place(painted, 10.0f, 20.0f, 110.0f, 120.0f);
	painted.setSplitPosition(50.0f);
	QuadRecorder renderer;
	painted.render(renderer);
	REQUIRE(renderer.quads.size() == 4);
	CHECK(renderer.quads[0].topLeft == glm::fvec2(60.0f, 20.0f));
	CHECK(renderer.quads[0].bottomRight == glm::fvec2(68.0f, 120.0f));

	painted.setHidden(true);
	renderer.quads.clear();
	painted.render(renderer);
	CHECK(renderer.quads.empty());
}

TEST_CASE("A splitter asks for the resize cursor that matches its divider", "[gui][splitter][cursor]")
{
	Splitter vertical;
	CHECK(vertical.orientation() == SplitOrientation::Vertical);
	CHECK(vertical.pointerCursor() == PointerCursor::ResizeHorizontal);
	vertical.setOrientation(SplitOrientation::Horizontal);
	CHECK(vertical.pointerCursor() == PointerCursor::ResizeVertical);
}
