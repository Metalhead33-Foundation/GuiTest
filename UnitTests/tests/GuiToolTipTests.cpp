/**
 * @file GuiToolTipTests.cpp
 * @brief The tooltip clock, placement and click-through contract.
 *
 * The timer is the whole feature, so the cases drive `hover` and `tick` rather than a scene: initial
 * delay, auto-pop, suppression after a pop, the short reshow delay, placement flipping at the top
 * edge and the press that hides the hint without consuming the click.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/LteLabel.hpp>
#include <Lotte/Gui/LteToolTip.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that accepts every primitive and records none. */
class SilentRenderer : public GuiRenderer {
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

/** @brief Paints text by remembering the block. */
struct RecordingPainter {
	std::vector<TextBlock> blocks;
	TextPainter painter()
	{
		return [this](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); };
	}
};

/** @brief Every code point is eight pixels wide and one line is sixteen tall. */
glm::fvec2 eightBySixteen(const std::string& text, const Lotte::Text::TextAttributes&)
{
	return glm::fvec2(float(Lotte::Text::decodeUtf8(text).size()) * 8.0f, 16.0f);
}

/** @brief Places a widget on a fixed rectangle. */
void place(Widget& widget, float left, float top, float right, float bottom)
{
	widget.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

/** @brief A tooltip with a fast clock and a measurable body. */
void configure(ToolTip& tip)
{
	ToolTipStyle style;
	style.initialDelay = 0.5f;
	style.autoPopDelay = 2.0f;
	style.reshowDelay = 0.1f;
	style.offset = 8.0f;
	style.padding = glm::fvec2(8.0f, 4.0f);
	style.frameWidth = 1.0f;
	style.minimumWidth = 48.0f;
	style.minimumHeight = 22.0f;
	tip.setToolTipStyle(style);
	tip.setTextMeasurer(eightBySixteen);
	tip.setBounds(glm::fvec2(0.0f), glm::fvec2(800.0f, 600.0f));
}

} // namespace

TEST_CASE("A tooltip waits, then places itself above the hinted widget", "[gui][tooltip]")
{
	ToolTip tip; configure(tip);
	Label target("target");
	place(target, 100.0f, 100.0f, 200.0f, 140.0f);
	target.setToolTip("Hello");

	tip.hover(&target);
	CHECK_FALSE(tip.isShown());
	tip.tick(0.3f);
	CHECK_FALSE(tip.isShown());
	tip.tick(0.3f);
	REQUIRE(tip.isShown());
	CHECK(tip.text() == "Hello");
	CHECK(tip.target() == &target);

	// "Hello" is 40 px wide; 16 + 2*8 + 2 = 58, and the height is 16 + 2*4 + 2 = 26.
	CHECK(tip.size().x == 58.0f);
	CHECK(tip.size().y == 26.0f);
	CHECK(tip.topLeft().x == 121.0f); // centred over the 100-pixel target
	CHECK(tip.topLeft().y == 66.0f);  // 8 px above the target's top, 26 tall

	// The caption sits inside the frame and the padding.
	RecordingPainter painter;
	tip.setTextPainter(painter.painter());
	SilentRenderer renderer;
	tip.render(renderer);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].text == "Hello");
	CHECK(painter.blocks[0].topLeft == glm::fvec2(130.0f, 71.0f));
	CHECK(painter.blocks[0].bottomRight == glm::fvec2(170.0f, 87.0f));

	// A press hides it and reports "not consumed": the scene calls the widget underneath as well.
	CHECK_FALSE(tip.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1));
	CHECK_FALSE(tip.isShown());
	CHECK(tip.target() == nullptr);
}

TEST_CASE("A tooltip flips below near the top edge and clamps at the right", "[gui][tooltip]")
{
	ToolTip tip; configure(tip);
	Label high("high");
	place(high, 760.0f, 2.0f, 800.0f, 30.0f);
	high.setToolTip("Hello");
	tip.hover(&high);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	// No room above: below the widget. The body is 58 wide, so the centred x (751) would run past
	// 800 and is clamped to 800 - 58.
	CHECK(tip.topLeft().y == 38.0f);
	CHECK(tip.topLeft().x == 742.0f);
	CHECK(tip.bottomRight().x == 800.0f);
}

TEST_CASE("A tooltip auto-pops once, then stays away from the same widget", "[gui][tooltip]")
{
	ToolTip tip; configure(tip);
	Label target("target");
	place(target, 100.0f, 100.0f, 200.0f, 140.0f);
	target.setToolTip("Hello");

	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	tip.tick(2.0f);
	CHECK_FALSE(tip.isShown());

	// Still on the same widget: no second pop, however long the pointer rests.
	tip.hover(&target);
	tip.tick(10.0f);
	CHECK_FALSE(tip.isShown());

	// Leaving and coming back re-arms it after the full delay (the reshow window has passed).
	tip.hover(nullptr);
	tip.tick(0.2f);
	tip.hover(&target);
	tip.tick(0.4f);
	CHECK_FALSE(tip.isShown());
	tip.tick(0.2f);
	CHECK(tip.isShown());
}

TEST_CASE("A hinted widget that is re-entered quickly uses the reshow delay", "[gui][tooltip]")
{
	ToolTip tip; configure(tip);
	Label first("first");
	Label second("second");
	place(first, 100.0f, 100.0f, 200.0f, 140.0f);
	place(second, 300.0f, 100.0f, 400.0f, 140.0f);
	first.setToolTip("First");
	second.setToolTip("Second");

	tip.hover(&first);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK(tip.text() == "First");

	// Moving to another widget hides the first; coming straight back uses the 0.1 s reshow delay.
	tip.hover(&second);
	CHECK_FALSE(tip.isShown());
	tip.hover(&first);
	tip.tick(0.05f);
	CHECK_FALSE(tip.isShown());
	tip.tick(0.06f);
	CHECK(tip.isShown());
	CHECK(tip.text() == "First");

	// A widget with no hint arms nothing.
	tip.hover(&second);
	CHECK_FALSE(tip.isShown());
	second.setToolTip("");
	tip.hover(&second);
	tip.tick(5.0f);
	CHECK_FALSE(tip.isShown());
}

TEST_CASE("A tooltip hides on demand and draws nothing while idle", "[gui][tooltip]")
{
	ToolTip tip; configure(tip);
	Label target("target");
	place(target, 100.0f, 100.0f, 200.0f, 140.0f);
	target.setToolTip("Hello");
	RecordingPainter painter;
	tip.setTextPainter(painter.painter());
	SilentRenderer renderer;

	tip.render(renderer);
	CHECK(painter.blocks.empty());

	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	tip.hide();
	CHECK_FALSE(tip.isShown());
	CHECK(tip.text().empty());
	tip.render(renderer);
	CHECK(painter.blocks.empty());
}
