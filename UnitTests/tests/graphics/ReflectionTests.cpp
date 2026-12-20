/**
 * @file ReflectionTests.cpp
 * @brief Planar reflection mathematics, the bounded screen-space reflection reference and its
 *        op-stream recorder.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/LteKld.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <vector>

using namespace Lotte::Gfx;

namespace {

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

} // namespace

TEST_CASE("Planar reflection mirrors the camera across the plane", "[reflection][planar]")
{
	Camera camera;
	camera.lookAt(glm::vec3(0.0f, 2.0f, -5.0f), glm::vec3(0.0f));
	camera.setPerspective(1.0f, 16.0f / 9.0f, 0.1f, 100.0f);
	const PlanarReflection reflection =
		planarReflection(camera, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	REQUIRE(reflection.valid);
	CHECK(reflection.plane.w == Catch::Approx(0.0f));
	CHECK(reflection.virtualEye.y == Catch::Approx(-2.0f));
	CHECK(reflection.virtualEye.z == Catch::Approx(-5.0f));

	// The reflection is an involution, leaves plane points fixed and flips world height.
	const glm::vec3 above(1.0f, 2.0f, 3.0f);
	const glm::vec3 mirrored = reflectAcrossPlane(above, reflection.plane);
	CHECK(mirrored.x == Catch::Approx(1.0f));
	CHECK(mirrored.y == Catch::Approx(-2.0f));
	CHECK(mirrored.z == Catch::Approx(3.0f));
	CHECK(glm::length(reflectAcrossPlane(mirrored, reflection.plane) - above) < 1e-6f);
	const glm::vec3 onPlane(3.0f, 0.0f, -2.0f);
	CHECK(glm::length(reflectAcrossPlane(onPlane, reflection.plane) - onPlane) < 1e-6f);

	// A point on the mirror projects to the same pixel through the virtual and real cameras.
	const glm::vec4 realClip = camera.unjitteredViewProjection() * glm::vec4(onPlane, 1.0f);
	const glm::vec4 virtualClip =
		reflection.virtualViewProjection * glm::vec4(onPlane, 1.0f);
	REQUIRE(realClip.w > 1e-4f);
	REQUIRE(virtualClip.w > 1e-4f);
	CHECK(realClip.x / realClip.w == Catch::Approx(virtualClip.x / virtualClip.w).margin(1e-5f));
	CHECK(realClip.y / realClip.w == Catch::Approx(virtualClip.y / virtualClip.w).margin(1e-5f));

	// Degenerate normals are refused instead of producing NaNs.
	const PlanarReflection invalid =
		planarReflection(camera, glm::vec3(0.0f), glm::vec3(0.0f));
	CHECK_FALSE(invalid.valid);
}

TEST_CASE("Screen-space reflection hits geometry, misses and falls back", "[reflection][ssr]")
{
	const glm::mat4 viewProjection = glm::orthoRH_ZO(-2.0f, 2.0f, -2.0f, 2.0f, 1.0f, 11.0f);
	const std::uint32_t width = 16;
	const std::uint32_t height = 16;
	std::vector<float> depth(width * height, 1.0f);
	std::vector<glm::fvec3> colour(width * height, glm::fvec3(0.0f, 0.0f, 1.0f));
	for (std::uint32_t y = 0; y < height; ++y)
		for (std::uint32_t x = 11; x < 14; ++x)
			depth[std::size_t(y) * width + x] = 0.4f;
	for (std::uint32_t y = 0; y < height; ++y)
		for (std::uint32_t x = 11; x < 14; ++x)
			colour[std::size_t(y) * width + x] = glm::fvec3(1.0f, 0.0f, 0.0f);

	ReflectionFrame frame;
	frame.viewProjection = viewProjection;
	frame.width = width;
	frame.height = height;
	frame.depth = depth;
	frame.colour = colour;
	ReflectionSettings settings;
	settings.stepLength = 0.25f;
	settings.maxSteps = 8;
	settings.maxDistance = 2.5f;
	settings.hitTolerance = 0.01f;
	settings.thickness = 0.05f;

	// Starting at (0, 0, -5), moving +x reaches the red wall at depth 0.4.
	const glm::vec3 entry(0.0f, 0.0f, -5.0f);
	const ReflectionResult hit =
		marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f), entry, glm::vec3(1.0f, 0.0f, 0.0f),
			settings);
	CHECK(hit.hit);
	CHECK(hit.colour.r == Catch::Approx(1.0f));
	CHECK(hit.travelled > 0.0f);

	// Looking the other way finds no depth surface and returns the entry colour.
	const ReflectionResult miss = marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f), entry,
		glm::vec3(-1.0f, 0.0f, 0.0f), settings);
	CHECK_FALSE(miss.hit);
	CHECK(miss.colour.b == Catch::Approx(1.0f));
	CHECK(miss.uv == glm::fvec2(0.5f, 0.5f));

	// A ray leaving the screen stops and falls back rather than sampling outside the image.
	const ReflectionResult offScreen = marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f),
		entry, glm::vec3(0.0f, 1.0f, 0.0f), settings);
	CHECK_FALSE(offScreen.hit);
}

TEST_CASE("A screen-space reflection pass records one bounded fullscreen draw",
		  "[reflection][ssr][lotte]")
{
	ScreenSpaceReflectionPass empty;
	CHECK_FALSE(empty.isValid());
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	ScreenSpaceReflectionPass pass = ScreenSpaceReflectionPass::create(factory);
	REQUIRE(pass.isValid());
	const std::size_t before = writeOps(commands).size();
	pass.record(1, 2, 3, glm::inverse(glm::mat4(1.0f)), glm::vec3(0.0f), ReflectionSettings {},
		32, 16, 4);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(
		all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::DispatchCompute;
	}) == 1);
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BindStorageImage;
	}) == 1);
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BindTexture;
	}) == 5);
	// Without a surface pair the "no surface" fallbacks take slots 3 (normal) and 4 (depth).
	std::vector<Kld::GfxOp> textures;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindTexture) {
			textures.push_back(op);
		}
	}
	REQUIRE(textures.size() == 5u);
	CHECK(textures[3].opt.opBindTexture.slot == 3u);
	CHECK(textures[3].opt.opBindTexture.texture != 0u);
	CHECK(textures[4].opt.opBindTexture.slot == 4u);
	CHECK(textures[4].opt.opBindTexture.texture != 0u);
	// A surface pair (`WaterPass::recordSurface`) replaces both fallbacks.
	const std::size_t surfaceBefore = writeOps(commands).size();
	pass.record(1, 2, 3, glm::inverse(glm::mat4(1.0f)), glm::vec3(0.0f), ReflectionSettings {},
		32, 16, 4, 51, 52);
	const std::vector<Kld::GfxOp> surfaceAll = writeOps(commands);
	const std::vector<Kld::GfxOp> surfaceOps(
		surfaceAll.begin() + static_cast<std::ptrdiff_t>(surfaceBefore), surfaceAll.end());
	std::vector<Kld::GfxOp> surfaceTextures;
	for (const Kld::GfxOp& op : surfaceOps) {
		if (op.opcode == Kld::Opcode::BindTexture) {
			surfaceTextures.push_back(op);
		}
	}
	REQUIRE(surfaceTextures.size() == 5u);
	CHECK(surfaceTextures[3].opt.opBindTexture.texture == 51u);
	CHECK(surfaceTextures[4].opt.opBindTexture.texture == 52u);
	CHECK_THROWS(empty.record(1, 2, 3, glm::mat4(1.0f), glm::vec3(0.0f), ReflectionSettings {},
		32, 16, 4));
}
