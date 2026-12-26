/**
 * @file GuiToolTipTests.cpp
 * @brief The tooltip clock, placement and click-through contract.
 *
 * The timer is the whole feature, so the cases drive `hover` and `tick` rather than a scene: initial
 * delay, auto-pop, suppression after a pop, the short reshow delay, placement flipping at the top
 * edge and the press that hides the hint without consuming the click.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteToolTip.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cstddef>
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

/** @brief Eight pixels per code point and sixteen per line, honouring explicit newlines. */
glm::fvec2 multilineMeasurer(const std::string& text, const Lotte::Text::TextAttributes&)
{
	std::size_t lines = 1;
	std::size_t widest = 0;
	std::size_t current = 0;
	for (char32_t codepoint : Lotte::Text::decodeUtf8(text)) {
		if (codepoint == U'\n') {
			widest = std::max(widest, current);
			current = 0;
			++lines;
		} else {
			++current;
		}
	}
	widest = std::max(widest, current);
	return glm::fvec2(float(widest) * 8.0f, float(lines) * 16.0f);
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

TEST_CASE("A tooltip wraps at its maximum width and breaks an over-wide word", "[gui][tooltip]")
{
	ToolTip tip;
	configure(tip);
	ToolTipStyle style = tip.toolTipStyle();
	style.maximumWidth = 100.0f;
	tip.setToolTipStyle(style);
	tip.setTextMeasurer(multilineMeasurer);
	Label target("target");
	place(target, 100.0f, 100.0f, 200.0f, 140.0f);
	target.setToolTip("one two three four");

	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	// 100 - 16 padding - 2 frame = 82 content pixels: "one two" fits, adding " three" does not.
	CHECK(tip.text() == "one two\nthree four");
	// 10 px is the widest line, so 80 + 16 + 2 = 98; two lines are 32 + 8 + 2 = 42.
	CHECK(tip.size().x == 98.0f);
	CHECK(tip.size().y == 42.0f);

	// A single word wider than the content is broken on code points, not bytes.
	style.maximumWidth = 60.0f; // 60 - 18 = 42 content pixels, five characters
	tip.setToolTipStyle(style);
	tip.hide();
	target.setToolTip("abcdefghijklm");
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK(tip.text() == "abcde\nfghij\nklm");

	// Zero disables wrapping; the input reaches the painter unchanged.
	style.maximumWidth = 0.0f;
	tip.setToolTipStyle(style);
	tip.hide();
	target.setToolTip("one two three four");
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK(tip.text() == "one two three four");
}

TEST_CASE("A tooltip title is a second line, and ShowAlways ignores the auto-pop",
		  "[gui][tooltip][title]")
{
	ToolTip tip;
	configure(tip);
	Label target;
	place(target, 100.0f, 100.0f, 200.0f, 130.0f);
	target.setToolTip("body");
	target.setToolTipTitle("Title");
	target.setShowToolTipAlways(true);

	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK(tip.title() == "Title");
	CHECK(tip.text() == "body");
	CHECK(tip.isShowAlways());
	// Title 16 + gap 2 + body 16 + padding 8 + frame 2 = 44, taller than a body-only 26.
	CHECK(tip.size().y == 44.0f);

	RecordingPainter painter;
	tip.setTextPainter(painter.painter());
	SilentRenderer renderer;
	tip.render(renderer);
	REQUIRE(painter.blocks.size() == 2);
	CHECK(painter.blocks[0].text == "Title");
	CHECK(painter.blocks[0].attributes.bold);
	CHECK(painter.blocks[1].text == "body");
	CHECK(painter.blocks[0].topLeft.y < painter.blocks[1].topLeft.y);

	// The auto-pop timer runs, but a ShowAlways hint stays put until the pointer leaves it.
	tip.tick(3.0f);
	CHECK(tip.isShown());

	tip.hide();
	target.setShowToolTipAlways(false);
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK_FALSE(tip.isShowAlways());
	tip.tick(3.0f);
	CHECK_FALSE(tip.isShown());

	// A title with no body is still a hint, and renders exactly one block.
	tip.hide();
	target.setToolTip("");
	target.setToolTipTitle("Only");
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK(tip.title() == "Only");
	CHECK(tip.text().empty());
	painter.blocks.clear();
	tip.render(renderer);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].text == "Only");
}

TEST_CASE("A tooltip can show an icon and a balloon tail", "[gui][tooltip][balloon]")
{
	class ShapeRecorder : public GuiRenderer {
	public:
		std::vector<ColouredQuad> quads;
		std::vector<ColouredTriangle> triangles;
		void render(const ColouredQuad& quad) override { quads.push_back(quad); }
		void render(const GradientQuad&) override {}
		void render(const ColouredTriangle& triangle) override { triangles.push_back(triangle); }
		void render(const GradientTriangle&) override {}
		void render(const ColouredLine&) override {}
		void render(const GradientLine&) override {}
		void render(const TexturedQuad&) override {}
		void render(const ColouredTexturedQuad&) override {}
		void render(const GradientTexturedQuad&) override {}
		void flush() override {}
	};

	ToolTip tip;
	ToolTipStyle style;
	style.initialDelay = 0.5f;
	style.autoPopDelay = 2.0f;
	style.reshowDelay = 0.1f;
	style.offset = 8.0f;
	style.padding = glm::fvec2(8.0f, 4.0f);
	style.frameWidth = 1.0f;
	style.minimumWidth = 48.0f;
	style.minimumHeight = 22.0f;
	style.balloon = true;
	style.tailHeight = 6.0f;
	style.tailWidth = 14.0f;
	tip.setToolTipStyle(style);
	tip.setTextMeasurer(eightBySixteen);
	tip.setBounds(glm::fvec2(0.0f), glm::fvec2(800.0f, 600.0f));

	Label target;
	place(target, 100.0f, 100.0f, 200.0f, 130.0f);
	target.setToolTip("body");
	target.setToolTipTitle("Title");
	target.setToolTipIcon(ToolTipIcon::Info);
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK(tip.icon() == ToolTipIcon::Info);
	CHECK(tip.isBalloon());
	CHECK(tip.size().y == 50.0f); // 44-pixel body + 6-pixel tail

	RecordingPainter painter;
	tip.setTextPainter(painter.painter());
	ShapeRecorder shapes;
	tip.render(shapes);
	REQUIRE(painter.blocks.size() == 3);
	CHECK(painter.blocks[0].text == "i");
	CHECK(painter.blocks[1].text == "Title");
	CHECK(painter.blocks[2].text == "body");
	CHECK(painter.blocks[0].topLeft.x < painter.blocks[1].topLeft.x);
	REQUIRE(shapes.triangles.size() == 1);
	// The body sits above the target, so the tail points down towards it.
	CHECK(shapes.triangles[0].position[2].y > shapes.triangles[0].position[0].y);

	// No room above: the balloon flips below and the tail points up.
	tip.hide();
	place(target, 100.0f, 10.0f, 200.0f, 40.0f);
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	shapes.triangles.clear();
	tip.render(shapes);
	REQUIRE(shapes.triangles.size() == 1);
	CHECK(shapes.triangles[0].position[2].y < shapes.triangles[0].position[0].y);
}

TEST_CASE("A widget can override the tooltip clock", "[gui][tooltip][delay]")
{
	ToolTip tip;
	configure(tip);
	Label target;
	place(target, 100.0f, 100.0f, 200.0f, 130.0f);
	target.setToolTip("body");
	target.setToolTipDelays(0.1f, 0.05f, 0.3f);
	CHECK(target.toolTipInitialDelay() == 0.1f);
	CHECK(target.toolTipReshowDelay() == 0.05f);
	CHECK(target.toolTipAutoPopDelay() == 0.3f);

	tip.hover(&target);
	tip.tick(0.1f);
	REQUIRE(tip.isShown());
	tip.tick(0.3f);
	CHECK_FALSE(tip.isShown());

	// A widget that says nothing keeps the shared style.
	Label defaultTarget;
	place(defaultTarget, 100.0f, 100.0f, 200.0f, 130.0f);
	defaultTarget.setToolTip("body");
	CHECK(defaultTarget.toolTipInitialDelay() < 0.0f);
	tip.hover(&defaultTarget);
	tip.tick(0.5f);
	CHECK(tip.isShown());
}

TEST_CASE("A themed balloon draws its tail from the tooltip skin", "[gui][tooltip][balloon][theme]")
{
	class TailTheme : public Theme {
	public:
		std::string_view name() const override { return "tail"; }
		std::optional<ThemeSkin> skin(ThemeElement element, WidgetState) const override
		{
			if (element != ThemeElement::ToolTip) {
				return std::nullopt;
			}
			ThemeSkin value;
			value.binding.texture = 1u;
			value.uv[0] = glm::fvec2(0.0f);
			value.uv[1] = glm::fvec2(1.0f);
			value.tint = glm::fvec4(0.8f, 0.9f, 1.0f, 1.0f);
			value.sourceSize = glm::fvec2(32.0f);
			return value;
		}
		Lotte::Text::TextAttributes textStyle(ThemeTextRole, WidgetState) const override
		{
			return {};
		}
		ThemeMetrics metrics(ThemeElement) const override { return {}; }
	};
	class TextureRecorder : public GuiRenderer {
	public:
		std::vector<ColouredTexturedQuad> textured;
		std::vector<ColouredTriangle> triangles;
		void render(const ColouredQuad&) override {}
		void render(const GradientQuad&) override {}
		void render(const ColouredTriangle& triangle) override { triangles.push_back(triangle); }
		void render(const GradientTriangle&) override {}
		void render(const ColouredLine&) override {}
		void render(const GradientLine&) override {}
		void render(const TexturedQuad&) override {}
		void render(const ColouredTexturedQuad& quad) override { textured.push_back(quad); }
		void render(const GradientTexturedQuad&) override {}
		void flush() override {}
	};

	TailTheme theme;
	ToolTip tip;
	ToolTipStyle style;
	style.initialDelay = 0.5f;
	style.balloon = true;
	style.tailHeight = 6.0f;
	style.tailWidth = 14.0f;
	style.minimumWidth = 48.0f;
	style.minimumHeight = 22.0f;
	tip.setToolTipStyle(style);
	tip.setTextMeasurer(eightBySixteen);
	tip.setTheme(&theme);
	tip.setBounds(glm::fvec2(0.0f), glm::fvec2(800.0f, 600.0f));
	Label target;
	place(target, 100.0f, 100.0f, 200.0f, 130.0f);
	target.setToolTip("body");
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());

	RecordingPainter painter;
	tip.setTextPainter(painter.painter());
	TextureRecorder shapes;
	tip.render(shapes);
	CHECK(shapes.triangles.empty());
	// The body's skin plus the one-per-row textured tail.
	CHECK(shapes.textured.size() >= 7u);
	CHECK(shapes.textured.back().binding.texture == 1u);
	CHECK(shapes.textured.back().colour == glm::fvec4(0.8f, 0.9f, 1.0f, 1.0f));
}

TEST_CASE("A tooltip clips painted text to its inner content rect and scales its style", "[gui][tooltip][clip]")
{
	class ClipRecorder : public GuiRenderer {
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

	ToolTip tip;
	configure(tip);
	Label target("target");
	place(target, 100.0f, 100.0f, 200.0f, 140.0f);
	target.setToolTip("Hello");
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());

	RecordingPainter painter;
	tip.setTextPainter(painter.painter());
	ClipRecorder clipped;
	tip.render(clipped);
	REQUIRE(clipped.clips.size() == 1u);
	CHECK(clipped.pops == 1);
	REQUIRE(painter.blocks.size() == 1u);
	CHECK(clipped.clips[0].x == painter.blocks[0].topLeft.x);
	CHECK(clipped.clips[0].y == painter.blocks[0].topLeft.y);
	CHECK(clipped.clips[0].right() == painter.blocks[0].bottomRight.x);
	CHECK(clipped.clips[0].bottom() == painter.blocks[0].bottomRight.y);

	ToolTipStyle base;
	const ToolTipStyle scaled = base.scaled(1.5f);
	CHECK(scaled.maximumWidth == base.maximumWidth * 1.5f);
	CHECK(scaled.padding.x == base.padding.x * 1.5f);
	CHECK(scaled.padding.y == base.padding.y * 1.5f);
	CHECK(scaled.iconSize == base.iconSize * 1.5f);
	CHECK(scaled.offset == base.offset * 1.5f);
}
