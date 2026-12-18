/**
 * @file GuiSkinDrawTests.cpp
 * @brief Nine-slicing a themed skin: the quads, the bands and the degenerate cases.
 *
 * The failure this pins is the one that produced "the plate looks transposed and the text bleeds
 * through": a themed part drawn as a single stretched quad scales its border with the destination,
 * so a 10-pixel rim becomes a quarter of a tall list and the art's middle shows whatever holes it
 * has. Nine quads fix that, and every property that makes it *fixed* is arithmetic, so it is checked
 * here rather than by eye: the corners keep their authored size, the bands do not follow the
 * destination, the nine tiles cover the rectangle exactly once, and a skin that is not a frame still
 * draws as one quad.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <algorithm>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that remembers every primitive it was handed. */
class RecordingRenderer : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	std::vector<ColouredTexturedQuad> texturedQuads;

	void render(const ColouredQuad& target) override { quads.push_back(target); }
	void render(const GradientQuad& target) override { (void)target; }
	void render(const ColouredTriangle& target) override { (void)target; }
	void render(const GradientTriangle& target) override { (void)target; }
	void render(const ColouredLine& target) override { (void)target; }
	void render(const GradientLine& target) override { (void)target; }
	void render(const TexturedQuad& target) override { (void)target; }
	void render(const ColouredTexturedQuad& target) override { texturedQuads.push_back(target); }
	void render(const GradientTexturedQuad& target) override { (void)target; }
	void flush() override {}
};

/** @brief A 64x84 part with 16-pixel bands on every side, sampling the whole atlas. */
ThemeSkin framedSkin()
{
	ThemeSkin skin;
	skin.binding.texture = 7u;
	skin.uv[0] = glm::fvec2(0.0f, 0.0f);
	skin.uv[1] = glm::fvec2(1.0f, 1.0f);
	skin.sourceSize = glm::fvec2(64.0f, 84.0f);
	skin.slice.left = 16.0f;
	skin.slice.top = 16.0f;
	skin.slice.right = 16.0f;
	skin.slice.bottom = 16.0f;
	return skin;
}

/** @brief Total area the recorded quads cover, to prove the nine tiles neither gap nor overlap. */
float coveredArea(const RecordingRenderer& renderer)
{
	float area = 0.0f;
	for (const ColouredTexturedQuad& quad : renderer.texturedQuads) {
		area += (quad.bottomRight.x - quad.topLeft.x) * (quad.bottomRight.y - quad.topLeft.y);
	}
	return area;
}

} // namespace

TEST_CASE("A skin with no slice draws as one quad", "[gui][skin]")
{
	RecordingRenderer renderer;
	ThemeSkin skin;
	skin.binding.texture = 3u;
	skin.uv[0] = glm::fvec2(0.25f, 0.5f);
	skin.uv[1] = glm::fvec2(0.75f, 1.0f);

	drawSkin(renderer, skin, glm::fvec2(10.0f, 20.0f), glm::fvec2(210.0f, 140.0f));
	REQUIRE(renderer.texturedQuads.size() == 1);
	const ColouredTexturedQuad& quad = renderer.texturedQuads.front();
	CHECK(quad.topLeft == glm::fvec2(10.0f, 20.0f));
	CHECK(quad.bottomRight == glm::fvec2(210.0f, 140.0f));
	CHECK(quad.uv[0] == glm::fvec2(0.25f, 0.5f));
	CHECK(quad.uv[1] == glm::fvec2(0.75f, 1.0f));
	CHECK(quad.binding.texture == 3u);
}

TEST_CASE("A nine-sliced skin draws nine quads that tile the destination", "[gui][skin]")
{
	RecordingRenderer renderer;
	const ThemeSkin skin = framedSkin();
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 120.0f));

	REQUIRE(renderer.texturedQuads.size() == 9);
	// 200x120 covered exactly once: no gap for the background to show through, no double blend.
	CHECK(coveredArea(renderer) == Catch::Approx(200.0f * 120.0f));
	// The outermost extent of the nine quads is the destination itself.
	float maxX = 0.0f;
	float maxY = 0.0f;
	for (const ColouredTexturedQuad& quad : renderer.texturedQuads) {
		maxX = std::max(maxX, quad.bottomRight.x);
		maxY = std::max(maxY, quad.bottomRight.y);
	}
	CHECK(maxX == Catch::Approx(200.0f));
	CHECK(maxY == Catch::Approx(120.0f));
}


TEST_CASE("The corners keep their authored size and their own part of the atlas", "[gui][skin]")
{
	RecordingRenderer renderer;
	const ThemeSkin skin = framedSkin();
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 120.0f));

	// The top-left quad is the authored 16x16 corner and samples the authored 16x16 of the atlas.
	const ColouredTexturedQuad& corner = renderer.texturedQuads.front();
	CHECK(corner.topLeft == glm::fvec2(0.0f, 0.0f));
	CHECK(corner.bottomRight == glm::fvec2(16.0f, 16.0f));
	CHECK(corner.uv[0] == glm::fvec2(0.0f, 0.0f));
	CHECK(corner.uv[1].x == Catch::Approx(16.0f / 64.0f));
	CHECK(corner.uv[1].y == Catch::Approx(16.0f / 84.0f));

	// And the bottom-right one mirrors it, still 16x16, at the far corner of both the atlas and the
	// destination - which is what stops the art from looking transposed.
	const ColouredTexturedQuad& far = renderer.texturedQuads[3];
	CHECK(far.topLeft == glm::fvec2(184.0f, 104.0f));
	CHECK(far.bottomRight == glm::fvec2(200.0f, 120.0f));
	CHECK(far.uv[0].x == Catch::Approx(1.0f - 16.0f / 64.0f));
	CHECK(far.uv[0].y == Catch::Approx(1.0f - 16.0f / 84.0f));
	CHECK(far.uv[1] == glm::fvec2(1.0f, 1.0f));
}

TEST_CASE("The bands are authored pixels, not a proportion of the destination", "[gui][skin]")
{
	// The whole point: the same frame drawn short and drawn tall keeps the same 16-pixel rim, so a
	// widget can place rows inside it and know where they start.
	const ThemeSkin skin = framedSkin();
	const glm::fvec4 shortBands = clampedBorders(skin, glm::fvec2(200.0f, 60.0f));
	const glm::fvec4 tallBands = clampedBorders(skin, glm::fvec2(200.0f, 400.0f));
	CHECK(shortBands == glm::fvec4(16.0f));
	CHECK(tallBands == glm::fvec4(16.0f));

	// The middle quad is what grows: the destination less the two bands on each axis.
	RecordingRenderer renderer;
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 400.0f));
	const ColouredTexturedQuad& middle = renderer.texturedQuads.back();
	CHECK(middle.topLeft == glm::fvec2(16.0f, 16.0f));
	CHECK(middle.bottomRight == glm::fvec2(184.0f, 384.0f));
}

TEST_CASE("Bands shrink instead of inverting when the destination is too small", "[gui][skin]")
{
	// A 20x20 button cannot hold two 16-pixel bands: they halve, which keeps the frame a frame
	// instead of drawing quads with their corners swapped.
	const ThemeSkin skin = framedSkin();
	const glm::fvec4 bands = clampedBorders(skin, glm::fvec2(20.0f, 20.0f));
	CHECK(bands.x == Catch::Approx(10.0f));
	CHECK(bands.z == Catch::Approx(10.0f));
	CHECK(bands.y == Catch::Approx(10.0f));
	CHECK(bands.w == Catch::Approx(10.0f));

	RecordingRenderer renderer;
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(20.0f, 20.0f));
	CHECK(coveredArea(renderer) == Catch::Approx(400.0f));
	for (const ColouredTexturedQuad& quad : renderer.texturedQuads) {
		CHECK(quad.bottomRight.x >= quad.topLeft.x);
		CHECK(quad.bottomRight.y >= quad.topLeft.y);
	}
}

TEST_CASE("A skin without geometry draws nothing to slice", "[gui][skin]")
{
	// A gem or an icon has no bands and no source size: it is one quad, never nine.
	ThemeSkin skin;
	skin.binding.texture = 9u;
	skin.sourceSize = glm::fvec2(0.0f);
	skin.slice.left = 8.0f;
	skin.slice.top = 8.0f;
	skin.slice.right = 8.0f;
	skin.slice.bottom = 8.0f;
	CHECK(skin.borderWidths(glm::fvec2(100.0f, 100.0f)) == glm::fvec4(0.0f));

	RecordingRenderer renderer;
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(32.0f, 32.0f));
	CHECK(renderer.texturedQuads.size() == 1);

	// An untextured skin produces no draw call at all: the fallback colour is the caller's job.
	skin.binding.texture = 0u;
	renderer.texturedQuads.clear();
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(32.0f, 32.0f));
	CHECK(renderer.texturedQuads.empty());

	// A destination with no extent is skipped too.
	skin.binding.texture = 9u;
	drawSkin(renderer, skin, glm::fvec2(10.0f, 10.0f), glm::fvec2(10.0f, 40.0f));
	CHECK(renderer.texturedQuads.empty());
}

TEST_CASE("The tint multiplies into the skin's own colour", "[gui][skin]")
{
	ThemeSkin skin = framedSkin();
	skin.tint = glm::fvec4(0.5f, 0.5f, 0.5f, 0.5f);

	RecordingRenderer renderer;
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(100.0f, 100.0f),
			 glm::fvec4(2.0f, 1.0f, 0.0f, 1.0f));
	REQUIRE(renderer.texturedQuads.size() == 9);
	CHECK(renderer.texturedQuads.front().colour == glm::fvec4(1.0f, 0.5f, 0.0f, 0.5f));

}

TEST_CASE("Bands yield to the content when the middle would be too small", "[gui][skin]")
{
	// The other half of the contract, and the one a text field needs: a frame is allowed to be
	// drawn only where its central slice can hold what goes in it. 35 px of field, 14 px bands: the
	// middle would be 7 px, and a centred 22 px line would hang over both bands.
	const ThemeSkin skin = framedSkin();
	const glm::fvec4 bands = fittedBorders(skin, glm::fvec2(200.0f, 35.0f), glm::fvec2(22.0f));
	CHECK(bands.y == Catch::Approx(6.5f));
	CHECK(bands.w == Catch::Approx(6.5f));
	CHECK(35.0f - bands.y - bands.w == Catch::Approx(22.0f));
	// The axis with room keeps its authored bands: only the short one gives way.
	CHECK(bands.x == Catch::Approx(16.0f));
	CHECK(bands.z == Catch::Approx(16.0f));
}

TEST_CASE("A frame with room for its content is drawn exactly as authored", "[gui][skin]")
{
	const ThemeSkin skin = framedSkin();
	CHECK(fittedBorders(skin, glm::fvec2(200.0f, 120.0f), glm::fvec2(22.0f)) ==
		  clampedBorders(skin, glm::fvec2(200.0f, 120.0f)));
	// When the content wants the whole axis the bands collapse on that axis and only there: the
	// sides keep their authored 16 because the width still has room for them.
	const glm::fvec4 collapsed = fittedBorders(skin, glm::fvec2(100.0f, 20.0f), glm::fvec2(40.0f, 20.0f));
	CHECK(collapsed.x == Catch::Approx(16.0f));
	CHECK(collapsed.z == Catch::Approx(16.0f));
	CHECK(collapsed.y == Catch::Approx(0.0f));
	CHECK(collapsed.w == Catch::Approx(0.0f));
	// And a demand larger than the destination at all leaves no bands anywhere: clipping the text is
	// worse than a frame without a rim.
	CHECK(fittedBorders(skin, glm::fvec2(40.0f, 20.0f), glm::fvec2(60.0f, 20.0f)) == glm::fvec4(0.0f));
}

TEST_CASE("Explicitly fitted bands are what gets drawn", "[gui][skin]")
{
	// A widget that has already measured its content needs the drawing to use *its* numbers, or the
	// text box and the frame drift apart at the first size where the bands yield.
	RecordingRenderer renderer;
	const ThemeSkin skin = framedSkin();
	const glm::fvec4 bands(16.0f, 6.5f, 16.0f, 6.5f);
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 35.0f), glm::fvec4(1.0f),
			 bands);

	REQUIRE(renderer.texturedQuads.size() == 9);
	const ColouredTexturedQuad& middle = renderer.texturedQuads.back();
	CHECK(middle.topLeft == glm::fvec2(16.0f, 6.5f));
	CHECK(middle.bottomRight == glm::fvec2(184.0f, 28.5f));
	// The UVs still come from the authored slice: only the destination rectangles shrank, so the
	// corner art is scaled down rather than sampled from somewhere else.
	const ColouredTexturedQuad& corner = renderer.texturedQuads.front();
	CHECK(corner.uv[1].x == Catch::Approx(16.0f / 64.0f));
	CHECK(corner.uv[1].y == Catch::Approx(16.0f / 84.0f));
	// And the nine pieces still tile the rectangle exactly once.
	CHECK(coveredArea(renderer) == Catch::Approx(200.0f * 35.0f));
}

TEST_CASE("The content rectangle clamps its bands to the destination", "[gui][skin][content]")
{
	ThemeSkin skin = framedSkin();
	skin.slice = ThemeSlice { 30.0f, 30.0f, 30.0f, 30.0f };
	glm::fvec2 innerTopLeft;
	glm::fvec2 innerBottomRight;
	skin.contentRect(glm::fvec2(0.0f), glm::fvec2(20.0f, 20.0f), innerTopLeft,
					 innerBottomRight);
	// Two 30 px bands cannot fit a 20 px box: they scale to 10 each, leaving an empty middle
	// rather than a rectangle whose top-left is past its bottom-right.
	CHECK(innerTopLeft == glm::fvec2(10.0f, 10.0f));
	CHECK(innerBottomRight == glm::fvec2(10.0f, 10.0f));
}

TEST_CASE("Mirror transforms reverse the sampled UVs without changing coverage", "[gui][skin][mirror]")
{
	ThemeSkin skin = framedSkin();
	skin.flipHorizontal = true;
	skin.flipVertical = true;
	RecordingRenderer renderer;
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 120.0f));
	REQUIRE(renderer.texturedQuads.size() == 9);
	CHECK(coveredArea(renderer) == Catch::Approx(200.0f * 120.0f));
	for (const ColouredTexturedQuad& quad : renderer.texturedQuads) {
		CHECK(quad.uv[0].x > quad.uv[1].x);
		CHECK(quad.uv[0].y > quad.uv[1].y);
	}
}

TEST_CASE("Tiled edges and middle repeat in source-sized pieces and still cover once", "[gui][skin][tile]")
{
	ThemeSkin skin = framedSkin();
	skin.tileHorizontal = true;
	skin.tileVertical = true;
	RecordingRenderer renderer;
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 120.0f));
	REQUIRE(renderer.texturedQuads.size() > 9);
	CHECK(coveredArea(renderer) == Catch::Approx(200.0f * 120.0f));
	for (const ColouredTexturedQuad& quad : renderer.texturedQuads) {
		CHECK(quad.topLeft.x >= 0.0f);
		CHECK(quad.topLeft.y >= 0.0f);
		CHECK(quad.bottomRight.x <= 200.0f + 1.0e-4f);
		CHECK(quad.bottomRight.y <= 120.0f + 1.0e-4f);
	}
}

TEST_CASE("Compact symmetric slice sources mirror their right/bottom bands", "[gui][skin][mirror]")
{
	ThemeSkin skin;
	skin.binding.texture = 7u;
	skin.sourceSize = glm::fvec2(32.0f, 48.0f); // left 16 + middle 16, top 16 + middle 32
	skin.uv[0] = glm::fvec2(0.0f, 0.0f);
	skin.uv[1] = glm::fvec2(1.0f, 1.0f);
	skin.slice.left = 16.0f;
	skin.slice.top = 16.0f;
	skin.slice.right = 16.0f;
	skin.slice.bottom = 16.0f;
	skin.sliceMirrorHorizontal = true;
	skin.sliceMirrorVertical = true;
	RecordingRenderer renderer;
	drawSkin(renderer, skin, glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 120.0f));
	REQUIRE(renderer.texturedQuads.size() == 9);
	CHECK(coveredArea(renderer) == Catch::Approx(200.0f * 120.0f));
	// The right-side top corner samples the compact left band with reversed U.
	const auto& topRight = renderer.texturedQuads[1];
	CHECK(topRight.uv[0].x > topRight.uv[1].x);
	CHECK(topRight.uv[1].x == Catch::Approx(0.0f));
}
