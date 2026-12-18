/**
 * @file GuiRenderSurfaceViewTests.cpp
 * @brief Tests for the Sandbox surface presenter without a GPU.
 *
 * A fake `RenderSurface` records renders/resizes and exposes a texture handle, so the bridge's
 * prepass, caching and target-resize policy are testable with a recording GUI renderer.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Sandbox/RenderSurfaceView.hpp>
#include <memory>
#include <vector>

namespace {

using namespace Lotte::Gui;

class FakeSurface : public Lotte::Gfx::RenderSurface {
public:
	bool valid = true;
	glm::uvec2 extents { 64u, 32u };
	Kld::HandleId image = 41u;
	std::uint64_t version = 1u;
	int renders = 0;
	int resizes = 0;

	bool isValid() const noexcept override { return valid; }
	glm::uvec2 size() const noexcept override { return extents; }
	void resize(glm::uvec2 size) override
	{
		++resizes;
		extents = size;
		++version;
	}
	void render() override
	{
		++renders;
	}
	Kld::HandleId presentImage() const noexcept override { return image; }
	std::uint64_t revision() const noexcept override { return version; }
};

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

} // namespace

TEST_CASE("A render surface view renders before presenting and resizes its target",
		  "[gui][textureview][surface]")
{
	auto surface = std::make_shared<FakeSurface>();
	Sandbox::RenderSurfaceView view(surface);
	view.setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(74.0f, 52.0f));

	CHECK(view.prepare());
	CHECK(surface->renders == 1);
	CHECK(surface->resizes == 0);
	CHECK(view.binding().texture == 41u);
	CHECK(view.sourceSize() == glm::fvec2(64.0f, 32.0f));
	CHECK(view.flipV());

	// A live view renders every prepass, even when the surface revision has not changed.
	CHECK(view.prepare());
	CHECK(surface->renders == 2);

	// A cached view skips a clean revision and renders again when the surface changes.
	view.setLive(false);
	CHECK_FALSE(view.prepare());
	CHECK(surface->renders == 2);
	surface->version += 1u;
	CHECK(view.prepare());
	CHECK(surface->renders == 3);
}

TEST_CASE("A render surface view follows a changed widget rectangle", "[gui][textureview][surface]")
{
	auto surface = std::make_shared<FakeSurface>();
	Sandbox::RenderSurfaceView view(surface);
	view.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(100.0f, 40.0f));

	CHECK(view.prepare());
	CHECK(surface->resizes == 1);
	CHECK(surface->size() == glm::uvec2(100u, 40u));
	CHECK(view.sourceSize() == glm::fvec2(100.0f, 40.0f));

	view.setAutoResize(false);
	view.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 80.0f));
	CHECK(view.prepare());
	CHECK(surface->resizes == 1);
	CHECK(view.sourceSize() == glm::fvec2(100.0f, 40.0f));
}

TEST_CASE("A surface view draws the cached image as one V-flipped quad", "[gui][textureview][surface]")
{
	auto surface = std::make_shared<FakeSurface>();
	Sandbox::RenderSurfaceView view(surface);
	view.setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(74.0f, 52.0f));
	REQUIRE(view.prepare());

	RecordingRenderer renderer;
	view.render(renderer);
	REQUIRE(renderer.quads.size() == 1u);
	const ColouredTexturedQuad& quad = renderer.quads.front();
	CHECK(quad.binding.texture == 41u);
	CHECK(quad.topLeft == glm::fvec2(10.0f, 20.0f));
	CHECK(quad.bottomRight == glm::fvec2(74.0f, 52.0f));
	CHECK(quad.uv[0].y == Catch::Approx(1.0f));
	CHECK(quad.uv[1].y == Catch::Approx(0.0f));
}
