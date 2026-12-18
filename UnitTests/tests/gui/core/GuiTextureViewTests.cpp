/**
 * @file GuiTextureViewTests.cpp
 * @brief CPU tests for the texture presenter, fitting and V-flip.
 *
 * The view submits one `ColouredTexturedQuad`; a recording renderer captures every number, so the
 * UV window, letterbox rectangle and flip are testable without a GPU or a render target.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteTextureView.hpp>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Records the one primitive a TextureView is allowed to submit. */
class RecordingRenderer : public GuiRenderer {
public:
	std::vector<ColouredTexturedQuad> quads;

	void render(const ColouredQuad&) override {}
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad& target) override { quads.push_back(target); }
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

void makeView(TextureView& view, float left, float top, float right, float bottom)
{
	view.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
	GuiTextureBinding binding;
	binding.texture = 9u;
	binding.sampler = 3u;
	view.setBinding(binding);
}

} // namespace

TEST_CASE("A texture view submits one tinted textured quad", "[gui][textureview]")
{
	TextureView view;
	makeView(view, 10.0f, 20.0f, 110.0f, 70.0f);
	view.setTint(glm::fvec4(0.2f, 0.4f, 0.6f, 0.8f));
	RecordingRenderer renderer;
	view.render(renderer);

	REQUIRE(renderer.quads.size() == 1u);
	const ColouredTexturedQuad& quad = renderer.quads.front();
	CHECK(quad.topLeft == glm::fvec2(10.0f, 20.0f));
	CHECK(quad.bottomRight == glm::fvec2(110.0f, 70.0f));
	CHECK(quad.uv[0] == glm::fvec2(0.0f, 0.0f));
	CHECK(quad.uv[1] == glm::fvec2(1.0f, 1.0f));
	CHECK(quad.binding.texture == 9u);
	CHECK(quad.binding.sampler == 3u);
	CHECK(quad.colour == glm::fvec4(0.2f, 0.4f, 0.6f, 0.8f));
}

TEST_CASE("A texture view can flip V for a render target", "[gui][textureview]")
{
	TextureView view;
	makeView(view, 0.0f, 0.0f, 64.0f, 32.0f);
	view.setFlipV(true);
	RecordingRenderer renderer;
	view.render(renderer);

	REQUIRE(renderer.quads.size() == 1u);
	CHECK(renderer.quads[0].uv[0].y == Catch::Approx(1.0f));
	CHECK(renderer.quads[0].uv[1].y == Catch::Approx(0.0f));
}

TEST_CASE("A texture view samples a sub-window", "[gui][textureview]")
{
	TextureView view;
	makeView(view, 0.0f, 0.0f, 100.0f, 100.0f);
	view.setSourceWindow(TextureCoordDuo { glm::fvec2(0.2f, 0.3f), glm::fvec2(0.6f, 0.8f) });
	RecordingRenderer renderer;
	view.render(renderer);

	REQUIRE(renderer.quads.size() == 1u);
	CHECK(renderer.quads[0].uv[0] == glm::fvec2(0.2f, 0.3f));
	CHECK(renderer.quads[0].uv[1] == glm::fvec2(0.6f, 0.8f));
}

TEST_CASE("Contain preserves the source aspect inside the view", "[gui][textureview]")
{
	TextureView view;
	makeView(view, 0.0f, 0.0f, 100.0f, 100.0f);
	view.setSourceSize(glm::fvec2(200.0f, 100.0f));
	view.setFit(TextureFit::Contain);
	RecordingRenderer renderer;
	view.render(renderer);

	REQUIRE(renderer.quads.size() == 1u);
	const ColouredTexturedQuad& quad = renderer.quads.front();
	CHECK(quad.topLeft.x == Catch::Approx(0.0f));
	CHECK(quad.topLeft.y == Catch::Approx(25.0f));
	CHECK(quad.bottomRight.x == Catch::Approx(100.0f));
	CHECK(quad.bottomRight.y == Catch::Approx(75.0f));
	CHECK(quad.uv[0] == glm::fvec2(0.0f, 0.0f));
	CHECK(quad.uv[1] == glm::fvec2(1.0f, 1.0f));
}

TEST_CASE("Cover crops the source window instead of letterboxing", "[gui][textureview]")
{
	TextureView view;
	makeView(view, 0.0f, 0.0f, 100.0f, 100.0f);
	view.setSourceSize(glm::fvec2(200.0f, 100.0f));
	view.setFit(TextureFit::Cover);
	RecordingRenderer renderer;
	view.render(renderer);

	REQUIRE(renderer.quads.size() == 1u);
	const ColouredTexturedQuad& quad = renderer.quads.front();
	CHECK(quad.topLeft == glm::fvec2(0.0f, 0.0f));
	CHECK(quad.bottomRight == glm::fvec2(100.0f, 100.0f));
	CHECK(quad.uv[0].x == Catch::Approx(0.25f));
	CHECK(quad.uv[1].x == Catch::Approx(0.75f));
	CHECK(quad.uv[0].y == Catch::Approx(0.0f));
	CHECK(quad.uv[1].y == Catch::Approx(1.0f));
}

TEST_CASE("Cover crops the vertical axis when the source is tall", "[gui][textureview]")
{
	TextureView view;
	makeView(view, 0.0f, 0.0f, 100.0f, 100.0f);
	view.setSourceSize(glm::fvec2(100.0f, 200.0f));
	view.setFit(TextureFit::Cover);
	RecordingRenderer renderer;
	view.render(renderer);

	REQUIRE(renderer.quads.size() == 1u);
	const ColouredTexturedQuad& quad = renderer.quads.front();
	CHECK(quad.uv[0].y == Catch::Approx(0.25f));
	CHECK(quad.uv[1].y == Catch::Approx(0.75f));
	CHECK(quad.uv[0].x == Catch::Approx(0.0f));
	CHECK(quad.uv[1].x == Catch::Approx(1.0f));
}

TEST_CASE("An empty or hidden texture view submits nothing", "[gui][textureview]")
{
	TextureView empty;
	RecordingRenderer renderer;
	empty.render(renderer);
	CHECK(renderer.quads.empty());

	TextureView hidden;
	makeView(hidden, 0.0f, 0.0f, 32.0f, 32.0f);
	hidden.setHidden(true);
	hidden.render(renderer);
	CHECK(renderer.quads.empty());
}

TEST_CASE("Texture fit names round-trip", "[gui][textureview]")
{
	CHECK(std::string(textureFitName(TextureFit::Stretch)) == "stretch");
	CHECK(std::string(textureFitName(TextureFit::Contain)) == "contain");
	CHECK(std::string(textureFitName(TextureFit::Cover)) == "cover");
}
