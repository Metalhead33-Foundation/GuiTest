/**
 * @file ReflectionTests.cpp
 * @brief Planar reflection mathematics, the bounded screen-space reflection reference and its
 *        op-stream recorder.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LteDepthHierarchy.hpp>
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

TEST_CASE("The Hi-Z traversal skips empty tiles and keeps the bounded hit criterion",
	  "[reflection][ssr][hiz]")
{
	const glm::mat4 viewProjection = glm::orthoRH_ZO(-2.0f, 2.0f, -2.0f, 2.0f, 1.0f, 11.0f);
	const std::uint32_t width = 16;
	const std::uint32_t height = 16;
	std::vector<float> depth(width * height, 1.0f);
	std::vector<glm::fvec3> colour(width * height, glm::fvec3(0.0f, 0.0f, 1.0f));
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 11; x < 14; ++x) {
			depth[std::size_t(y) * width + x] = 0.4f;
			colour[std::size_t(y) * width + x] = glm::fvec3(1.0f, 0.0f, 0.0f);
		}
	}

	ReflectionFrame frame;
	frame.viewProjection = viewProjection;
	frame.width = width;
	frame.height = height;
	frame.depth = depth;
	frame.colour = colour;
	HierarchicalDepthBuffer hierarchy(width, height, DepthPolarity::ZeroIsNear);
	REQUIRE(hierarchy.build(depth));
	// The pyramid is built from the frame's depth: level 0 is the image, the top level its minimum.
	CHECK(hierarchy.nearestDepth(0u, 11u, 0u) == Catch::Approx(0.4f));
	CHECK(hierarchy.nearestDepth(4u, 0u, 0u) == Catch::Approx(0.4f));

	ReflectionSettings settings;
	settings.stepLength = 0.05f;
	settings.maxSteps = 8u;
	settings.maxDistance = 2.5f;
	settings.hitTolerance = 0.01f;
	settings.thickness = 0.05f;
	const glm::vec3 entry(0.0f, 0.0f, -5.0f);
	const glm::vec3 towardsWall(1.0f, 0.0f, 0.0f);

	// Eight bounded steps reach 0.4 world units; the wall starts at 0.75.
	const ReflectionResult bounded = marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f),
		entry, towardsWall, settings);
	CHECK_FALSE(bounded.hit);

	// The Hi-Z traversal skips the empty tiles and reaches the wall within the same budget.
	frame.hierarchy = &hierarchy;
	const ReflectionResult hiz = marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f), entry,
		towardsWall, settings);
	CHECK(hiz.hit);
	CHECK(hiz.colour.r == Catch::Approx(1.0f));
	CHECK(hiz.travelled == Catch::Approx(0.75f / 2.5f).margin(1e-4f));

	// A budget the bounded march can afford too: both find the same hit, uv and colour.
	ReflectionSettings reach = settings;
	reach.maxSteps = 40u;
	frame.hierarchy = nullptr;
	const ReflectionResult boundedReach = marchScreenSpaceReflection(frame,
		glm::fvec2(0.5f, 0.5f), entry, towardsWall, reach);
	frame.hierarchy = &hierarchy;
	const ReflectionResult hizReach = marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f),
		entry, towardsWall, reach);
	REQUIRE(boundedReach.hit);
	REQUIRE(hizReach.hit);
	CHECK(hizReach.uv.x == Catch::Approx(boundedReach.uv.x).margin(1e-4f));
	CHECK(hizReach.uv.y == Catch::Approx(boundedReach.uv.y).margin(1e-4f));
	CHECK(hizReach.colour == boundedReach.colour);

	// Away from the wall there is nothing to hit: the miss keeps the entry-colour fallback.
	const ReflectionResult miss = marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f), entry,
		glm::vec3(-1.0f, 0.0f, 0.0f), reach);
	CHECK_FALSE(miss.hit);
	CHECK(miss.colour.b == Catch::Approx(1.0f));
	CHECK(miss.uv == glm::fvec2(0.5f, 0.5f));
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
	}) == 6);
	// Without a surface pair the "no surface" fallbacks take slots 3 (normal) and 4 (depth);
	// without a Hi-Z chain slot 5 takes the depth-1 fallback.
	std::vector<Kld::GfxOp> textures;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindTexture) {
			textures.push_back(op);
		}
	}
	REQUIRE(textures.size() == 6u);
	CHECK(textures[3].opt.opBindTexture.slot == 3u);
	CHECK(textures[3].opt.opBindTexture.texture != 0u);
	CHECK(textures[4].opt.opBindTexture.slot == 4u);
	CHECK(textures[4].opt.opBindTexture.texture != 0u);
	CHECK(textures[5].opt.opBindTexture.slot == 5u);
	CHECK(textures[5].opt.opBindTexture.texture != 0u);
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
	REQUIRE(surfaceTextures.size() == 6u);
	CHECK(surfaceTextures[3].opt.opBindTexture.texture == 51u);
	CHECK(surfaceTextures[4].opt.opBindTexture.texture == 52u);
	// A Hi-Z chain (`DepthHierarchyPass`) binds at slot 5 and turns the traversal on: the uniform
	// block records the level count and the flag.
	const std::size_t hierarchyBefore = writeOps(commands).size();
	pass.record(1, 2, 3, glm::inverse(glm::mat4(1.0f)), glm::vec3(0.0f), ReflectionSettings {},
		32, 16, 4, 0, 0, 61, 5);
	const std::vector<Kld::GfxOp> hierarchyAll = writeOps(commands);
	const std::vector<Kld::GfxOp> hierarchyOps(
		hierarchyAll.begin() + static_cast<std::ptrdiff_t>(hierarchyBefore), hierarchyAll.end());
	std::vector<Kld::GfxOp> hierarchyTextures;
	for (const Kld::GfxOp& op : hierarchyOps) {
		if (op.opcode == Kld::Opcode::BindTexture) {
			hierarchyTextures.push_back(op);
		}
	}
	REQUIRE(hierarchyTextures.size() == 6u);
	CHECK(hierarchyTextures[5].opt.opBindTexture.texture == 61u);
	CHECK_THROWS(empty.record(1, 2, 3, glm::mat4(1.0f), glm::vec3(0.0f), ReflectionSettings {},
		32, 16, 4));
}

TEST_CASE("The depth hierarchy pass records one dispatch per level", "[reflection][ssr][hiz][lotte]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(DepthHierarchyPass::create(factory, 0, 16));
	CHECK_THROWS(DepthHierarchyPass::create(factory, 16, 0));
	DepthHierarchyPass pass = DepthHierarchyPass::create(factory, 32, 16);
	REQUIRE(pass.isValid());
	CHECK(pass.width() == 32u);
	CHECK(pass.height() == 16u);
	// 32x16 -> 16x8 -> 8x4 -> 4x2 -> 2x1 -> 1x1: the layout `HierarchicalDepthBuffer` allocates
	// for the same image, six levels.
	CHECK(pass.levelCount() == 6u);
	CHECK(pass.dispatchCount() == pass.levelCount());
	CHECK(pass.levelWidth(0u) == 32u);
	CHECK(pass.levelHeight(0u) == 16u);
	CHECK(pass.levelWidth(4u) == 2u);
	CHECK(pass.levelHeight(4u) == 1u);
	CHECK(pass.levelWidth(5u) == 1u);
	CHECK(pass.levelHeight(5u) == 1u);
	// Two channels: the nearest one the reflection pass skips with, the farthest one the
	// transmissive march skips with.
	CHECK(pass.nearestImageHandle() != 0u);
	CHECK(pass.farthestImageHandle() != 0u);
	CHECK(pass.farthestImageHandle() != pass.nearestImageHandle());

	const std::size_t before = writeOps(commands).size();
	pass.record(77);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(
		all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::DispatchCompute;
	}) == 6);
	// Each dispatch writes both channels: the nearest mip at storage slot 0 and the farthest mip
	// at slot 1, walking the levels in order.
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BindStorageImage;
	}) == 12);
	// One barrier per image per level: the last pair publishes the chain to the consuming passes.
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::ImageBarrier;
	}) == 12);
	// Level 0 reads the scene depth into both channels, the levels above read each channel's own
	// previous level (a maximum of per-cell minima is not a maximum).
	std::vector<std::uint8_t> nearestMips;
	std::vector<std::uint8_t> farthestMips;
	std::vector<Kld::HandleId> boundZero;
	std::vector<Kld::HandleId> boundOne;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindStorageImage) {
			if (op.opt.opBindStorageImage.slot == 0u) {
				nearestMips.push_back(op.opt.opBindStorageImage.mipLevel);
			} else {
				farthestMips.push_back(op.opt.opBindStorageImage.mipLevel);
			}
		}
		if (op.opcode == Kld::Opcode::BindTexture) {
			if (op.opt.opBindTexture.slot == 0u) {
				boundZero.push_back(op.opt.opBindTexture.texture);
			} else {
				boundOne.push_back(op.opt.opBindTexture.texture);
			}
		}
	}
	REQUIRE(nearestMips.size() == 6u);
	REQUIRE(farthestMips.size() == 6u);
	for (std::uint8_t index = 0u; index < 6u; ++index) {
		CHECK(nearestMips[index] == index);
		CHECK(farthestMips[index] == index);
	}
	REQUIRE(boundZero.size() == 6u);
	REQUIRE(boundOne.size() == 6u);
	CHECK(boundZero[0] == 77u);
	CHECK(boundOne[0] == 77u);
	for (std::size_t index = 1; index < boundZero.size(); ++index) {
		CHECK(boundZero[index] == pass.nearestImageHandle());
		CHECK(boundOne[index] == pass.farthestImageHandle());
	}
	DepthHierarchyPass empty;
	CHECK_FALSE(empty.isValid());
	CHECK_THROWS(empty.record(77));
}
