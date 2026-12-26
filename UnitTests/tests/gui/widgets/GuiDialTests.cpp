/**
 * @file GuiDialTests.cpp
 * @brief `Dial`: the angle-to-value mapping, the drag and the fallback drawing.
 *
 * The angle arithmetic is the only new thing a dial brings, so the tests pin it at known points
 * of a 100x100 dial: straight up (half), 7:30 (minimum), 4:30 (maximum) and both sides of the
 * bottom gap. The rendering test counts the face and the tick/needle lines, which is what a
 * recording renderer can see without a GPU.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteDial.hpp>
#include <cmath>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that records the dial's quads and lines. */
class DialRenderer : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	std::vector<ColouredLine> lines;
	std::vector<ColouredTexturedQuadCorners> texturedCorners;

	void render(const ColouredQuad& target) override { quads.push_back(target); }
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine& target) override { lines.push_back(target); }
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad&) override {}
	void render(const GradientTexturedQuad&) override {}
	void render(const ColouredTexturedQuadCorners& target) override
	{
		texturedCorners.push_back(target);
	}
	void flush() override {}
};

/** @brief Places a widget on a fixed rectangle. */
template <typename WidgetT>
void place(WidgetT& widget, float left, float top, float right, float bottom)
{
	widget.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

/** @brief A point at @p degrees on a 100x100 dial whose top-left is the origin. */
glm::fvec2 atAngle(float degrees, float radius = 50.0f)
{
	const float radians = degrees * 3.14159265358979f / 180.0f;
	return glm::fvec2(50.0f + radius * std::cos(radians), 50.0f + radius * std::sin(radians));
}

} // namespace

TEST_CASE("A dial maps screen angles to its range", "[gui][dial]")
{
	Dial dial;
	place(dial, 0.0f, 0.0f, 100.0f, 100.0f);
	dial.setRange(0.0f, 100.0f);
	CHECK(dial.value() == Catch::Approx(0.0f));
	CHECK(dial.fraction() == Catch::Approx(0.0f));
	CHECK(dial.centre() == glm::fvec2(50.0f, 50.0f));
	CHECK(dial.radius() == Catch::Approx(50.0f));

	// 7:30 is the minimum, 12:00 is half, 4:30 is the maximum (y grows downwards).
	CHECK(dial.fractionAt(atAngle(135.0f)) == Catch::Approx(0.0f));
	CHECK(dial.fractionAt(atAngle(270.0f)) == Catch::Approx(0.5f));
	CHECK(dial.fractionAt(atAngle(360.0f)) == Catch::Approx(0.8333333f));
	CHECK(dial.fractionAt(atAngle(45.0f)) == Catch::Approx(1.0f));

	// The bottom gap snaps to the nearer end: 60 degrees is past the maximum, 110 is before the
	// minimum, and neither flips the value across the circle.
	CHECK(dial.fractionAt(atAngle(60.0f)) == Catch::Approx(1.0f));
	CHECK(dial.fractionAt(atAngle(110.0f)) == Catch::Approx(0.0f));

	// setValue snaps and clamps exactly like a slider.
	dial.setRange(0.0f, 100.0f, 10.0f);
	dial.setValue(37.0f);
	CHECK(dial.value() == Catch::Approx(40.0f));
	dial.setValue(1e6f);
	CHECK(dial.value() == Catch::Approx(100.0f));
	dial.setValue(-5.0f);
	CHECK(dial.value() == Catch::Approx(0.0f));
	CHECK(dial.fraction() == Catch::Approx(0.0f));
}

/** @brief Theme that supplies the generated dial face, tick and needle skins. */
class DialAssetTheme : public Theme {
public:
	std::string_view name() const override { return "DialAssetTheme"; }

	std::optional<ThemeSkin> skin(ThemeElement element, WidgetState state) const override
	{
		(void)state;
		if (element != ThemeElement::Dial && element != ThemeElement::DialTick &&
			element != ThemeElement::DialNeedle) {
			return std::nullopt;
		}
		ThemeSkin skin;
		skin.binding.texture = element == ThemeElement::Dial ? 21u
			: element == ThemeElement::DialTick ? 22u : 23u;
		skin.uv[0] = glm::fvec2(0.0f, 0.0f);
		skin.uv[1] = glm::fvec2(1.0f, 1.0f);
		return skin;
	}

	Lotte::Text::TextAttributes textStyle(ThemeTextRole, WidgetState) const override
	{
		return Lotte::Text::TextAttributes {};
	}

	ThemeMetrics metrics(ThemeElement) const override { return ThemeMetrics {}; }
};

TEST_CASE("A themed dial draws SDF tick and needle sprites", "[gui][dial][sprites]")
{
	Dial dial;
	place(dial, 0.0f, 0.0f, 100.0f, 100.0f);
	dial.setRange(0.0f, 100.0f);
	dial.setValue(50.0f);
	DialAssetTheme theme;
	dial.setTheme(&theme);

	DialRenderer renderer;
	dial.render(renderer);
	// Nine ticks plus the needle, all as angled textured quads; the themed face replaces the
	// fallback ring, so no line primitive is submitted at all.
	CHECK(renderer.lines.empty());
	CHECK(renderer.texturedCorners.size() == 10u);
	CHECK(renderer.texturedCorners.back().binding.texture == 23u);
}

TEST_CASE("A dial can use explicit stops as its gear teeth", "[gui][dial][stops]")


{
	Dial dial;
	place(dial, 0.0f, 0.0f, 100.0f, 100.0f);
	dial.setStops({ 1.0f, 5.0f, 15.0f, 100.0f });
	CHECK(dial.discrete());
	CHECK(dial.stopCount() == 4u);
	CHECK(dial.minimum() == Catch::Approx(1.0f));
	CHECK(dial.maximum() == Catch::Approx(100.0f));

	dial.setValue(11.0f);
	CHECK(dial.value() == Catch::Approx(15.0f));
	CHECK(dial.fraction() == Catch::Approx(2.0f / 3.0f));
	CHECK(dial.valueAtFraction(0.5f) == Catch::Approx(15.0f));

	// One tick per stop instead of the continuous dial's evenly spaced tickCount, plus the needle.
	DialRenderer renderer;
	dial.render(renderer);
	CHECK(renderer.quads.size() == 1u);
	CHECK(renderer.lines.size() == 4u + 1u
		+ static_cast<std::size_t>(dial.dialStyle().ringSegments));

	dial.setRange(0.0f, 100.0f);
	CHECK_FALSE(dial.discrete());
	CHECK(dial.stopCount() == 0u);
}

TEST_CASE("A dial jumps and drags on the pointer angle", "[gui][dial]")
{
	Dial dial;
	place(dial, 0.0f, 0.0f, 100.0f, 100.0f);
	dial.setRange(0.0f, 100.0f);
	int changes = 0;
	dial.valueChanged.connect([&changes](float) { ++changes; });

	// A press at 12:00 is the half-way value and starts a drag.
	CHECK(dial.onClick(atAngle(270.0f), 0, 1, 1));
	CHECK(dial.value() == Catch::Approx(50.0f));
	CHECK(changes == 1);

	// Dragging follows the pointer while held.
	dial.onPointerMove(atAngle(135.0f));
	CHECK(dial.value() == Catch::Approx(0.0f));
	dial.onPointerMove(atAngle(45.0f));
	CHECK(dial.value() == Catch::Approx(100.0f));
	dial.onClick(atAngle(45.0f), 0, 0, 1);
	CHECK_FALSE(dial.isDown());

	// A release without a press does nothing, and a disabled dial ignores presses.
	dial.onPointerMove(atAngle(270.0f));
	CHECK(dial.value() == Catch::Approx(100.0f));
	dial.setFlag(false, WidgetStateFlag::Enabled);
	CHECK(dial.onClick(atAngle(270.0f), 0, 1, 1));
	CHECK(dial.value() == Catch::Approx(100.0f));
}

TEST_CASE("A dial draws its face, its ticks and its needle", "[gui][dial]")
{
	DialRenderer renderer;
	Dial dial;
	place(dial, 0.0f, 0.0f, 120.0f, 120.0f);
	dial.setRange(0.0f, 100.0f);
	dial.setValue(50.0f);
	dial.render(renderer);

	// One face quad, one line per tick and one needle.
	CHECK(renderer.quads.size() == 1);
	const std::size_t ticks = static_cast<std::size_t>(dial.dialStyle().tickCount);
	REQUIRE(renderer.lines.size() == ticks + 1u
		+ static_cast<std::size_t>(dial.dialStyle().ringSegments));
	CHECK(renderer.lines.back().colour == dial.dialStyle().pointer);
	// The needle points straight up at half, in screen space that is a negative y offset.
	CHECK(renderer.lines.back().position[1].x == Catch::Approx(dial.centre().x).margin(0.5f));
	CHECK(renderer.lines.back().position[1].y < dial.centre().y);

	// The tip agrees with the recorded needle.
	CHECK(dial.pointerTip().y < dial.centre().y);

	// A disabled dial paints the disabled face.
	dial.setFlag(false, WidgetStateFlag::Enabled);
	renderer.quads.clear();
	dial.render(renderer);
	REQUIRE(renderer.quads.size() == 1);
	CHECK(renderer.quads[0].colour == dial.dialStyle().faceDisabled);
}

TEST_CASE("A themed dial maps tick and needle sprites to their atlas sub-rectangles", "[gui][dial][sprites]")
{
	class SubRectDialTheme : public Theme {
	public:
		std::string_view name() const override { return "SubRectDialTheme"; }
		std::optional<ThemeSkin> skin(ThemeElement element, WidgetState) const override
		{
			ThemeSkin out;
			if (element == ThemeElement::Dial) {
				out.binding.texture = 31u;
				out.uv[0] = glm::fvec2(0.0f, 0.0f);
				out.uv[1] = glm::fvec2(0.5f, 0.5f);
				return out;
			}
			if (element == ThemeElement::DialTick) {
				out.binding.texture = 32u;
				out.uv[0] = glm::fvec2(0.25f, 0.10f);
				out.uv[1] = glm::fvec2(0.35f, 0.40f);
				return out;
			}
			if (element == ThemeElement::DialNeedle) {
				out.binding.texture = 33u;
				out.uv[0] = glm::fvec2(0.60f, 0.20f);
				out.uv[1] = glm::fvec2(0.70f, 0.80f);
				return out;
			}
			return std::nullopt;
		}
		Lotte::Text::TextAttributes textStyle(ThemeTextRole, WidgetState) const override { return {}; }
		ThemeMetrics metrics(ThemeElement) const override { return {}; }
	};

	Dial dial;
	place(dial, 0.0f, 0.0f, 100.0f, 100.0f);
	dial.setRange(0.0f, 100.0f);
	dial.setValue(50.0f);
	SubRectDialTheme theme;
	dial.setTheme(&theme);

	DialRenderer renderer;
	dial.render(renderer);
	REQUIRE(renderer.texturedCorners.size() == 10u);

	const ColouredTexturedQuadCorners& tick = renderer.texturedCorners.front();
	CHECK(tick.binding.texture == 32u);
	CHECK(tick.uv[0] == glm::fvec2(0.25f, 0.10f));
	CHECK(tick.uv[1] == glm::fvec2(0.35f, 0.10f));
	CHECK(tick.uv[2] == glm::fvec2(0.25f, 0.40f));
	CHECK(tick.uv[3] == glm::fvec2(0.35f, 0.40f));

	const ColouredTexturedQuadCorners& needle = renderer.texturedCorners.back();
	CHECK(needle.binding.texture == 33u);
	CHECK(needle.uv[0] == glm::fvec2(0.60f, 0.20f));
	CHECK(needle.uv[1] == glm::fvec2(0.70f, 0.20f));
	CHECK(needle.uv[2] == glm::fvec2(0.60f, 0.80f));
	CHECK(needle.uv[3] == glm::fvec2(0.70f, 0.80f));

	const DialStyle scaled = dial.dialStyle().scaled(2.0f);
	CHECK(scaled.pointerThickness == Catch::Approx(dial.dialStyle().pointerThickness * 2.0f));
	CHECK(scaled.tickThickness == Catch::Approx(dial.dialStyle().tickThickness * 2.0f));
	CHECK(scaled.ringThickness == Catch::Approx(dial.dialStyle().ringThickness * 2.0f));
}
