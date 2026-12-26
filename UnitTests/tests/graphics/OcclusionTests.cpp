/**
 * @file OcclusionTests.cpp
 * @brief Checks the conservative depth pyramid and the occlusion-gate seam.
 *
 * The pyramid is a CPU data structure, so its whole contract is testable here: the mip
 * reduction takes the *farthest* depth (not the average), a candidate behind every covered
 * tile is occluded, a candidate that can poke through a hole is kept, and an empty or unwired
 * source answers `Unknown` - which means "draw", never "hide".
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LteHiZTrace.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <span>
#include <vector>

namespace {

using Lotte::Gfx::DepthPolarity;
using Lotte::Gfx::HierarchicalDepthBuffer;
using Lotte::Gfx::OcclusionVerdict;

/// @brief A camera at the origin looking down `-z`, orthographic and `[0, 1]`-depth.
glm::mat4 orthographicCamera()
{
	return glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
}

/// @brief World-space `z` that produces a given window depth under @ref orthographicCamera.
float worldZForDepth(float depth)
{
	return -(0.1f + depth * 9.9f);
}

/// @brief A box spanning the given world rectangle and depth slab.
Elv::Util::Aabb boxAt(float minimumX, float minimumY, float maximumX, float maximumY,
					  float nearDepth, float farDepth)
{
	Elv::Util::Aabb result;
	result.minimum = glm::vec3(minimumX, minimumY, worldZForDepth(farDepth));
	result.maximum = glm::vec3(maximumX, maximumY, worldZForDepth(nearDepth));
	return result;
}

/// @brief A 16x16 depth image: a wall at 0.9 with a 4x4 hole where nothing was drawn.
///
/// The hole holds the far plane (`1.0`), not a near depth: "no geometry" is what lets a
/// candidate behind the wall show through. A near value in the hole would occlude exactly as a
/// wall does, which is the opposite of a hole.
std::vector<float> wallWithHole()
{
	std::vector<float> depth(16 * 16, 0.9f);
	for (int y = 4; y < 8; ++y) {
		for (int x = 4; x < 8; ++x) {
			depth[std::size_t(y) * 16 + x] = 1.0f;
		}
	}
	return depth;
}

} // namespace

TEST_CASE("occlusion: the pyramid is empty until it is fed", "[lotte][occlusion]")
{
	HierarchicalDepthBuffer buffer;
	REQUIRE_FALSE(buffer.isValid());
	REQUIRE(buffer.levelCount() == 0u);
	REQUIRE(buffer.width() == 0u);
	const Elv::Util::Aabb anything = boxAt(-1.0f, -1.0f, 1.0f, 1.0f, 0.5f, 0.6f);
	REQUIRE(buffer.test(anything, orthographicCamera()) == OcclusionVerdict::Unknown);

	HierarchicalDepthBuffer sized(16, 16, DepthPolarity::ZeroIsNear);
	REQUIRE(sized.isValid());
	// Allocated but not built: the chain holds the reduction's neutral value and has no answer,
	// so it must not hide anything. `Unknown` is the honest verdict, not `Visible`.
	REQUIRE(sized.test(anything, orthographicCamera()) == OcclusionVerdict::Unknown);

	// A wrong-sized image is refused and leaves the previous chain alone.
	REQUIRE_FALSE(sized.build(std::vector<float>(4, 0.5f)));
	REQUIRE(sized.build(wallWithHole()));
}

TEST_CASE("occlusion: the mip chain keeps the farthest depth", "[lotte][occlusion]")
{
	HierarchicalDepthBuffer buffer(4, 4, DepthPolarity::ZeroIsNear);
	std::vector<float> depth(16, 0.0f);
	// Top-left 2x2 block holds the farthest texel of the image.
	depth[0] = 0.5f;
	depth[5] = 0.9f;
	REQUIRE(buffer.build(depth));
	REQUIRE(buffer.levelCount() == 3u); // 4x4 -> 2x2 -> 1x1
	REQUIRE(buffer.conservativeDepth(1, 0, 0) == Catch::Approx(0.9f));
	REQUIRE(buffer.conservativeDepth(1, 1, 1) == 0.0f);
	REQUIRE(buffer.conservativeDepth(2, 0, 0) == Catch::Approx(0.9f));

	// Reverse-Z keeps the nearest instead, because "larger" is nearer there.
	HierarchicalDepthBuffer reverse(4, 4, DepthPolarity::ZeroIsFar);
	std::vector<float> reverseDepth(16, 1.0f);
	reverseDepth[0] = 0.25f;
	REQUIRE(reverse.build(reverseDepth));
	REQUIRE(reverse.conservativeDepth(1, 0, 0) == Catch::Approx(0.25f));
	REQUIRE(reverse.conservativeDepth(2, 0, 0) == Catch::Approx(0.25f));
}

TEST_CASE("occlusion: the mip chain keeps the nearest depth too", "[lotte][occlusion]")
{
	// The same build fills both channels: the nearest is the min over the tile, the farthest the
	// max - the value a Hi-Z ray march reads against the one the occlusion test reads.
	HierarchicalDepthBuffer buffer(4, 4, DepthPolarity::ZeroIsNear);
	std::vector<float> depth(16, 0.9f);
	depth[5] = 0.5f;
	REQUIRE(buffer.build(depth));
	REQUIRE(buffer.nearestDepth(0, 1, 1) == Catch::Approx(0.5f));
	REQUIRE(buffer.nearestDepth(1, 0, 0) == Catch::Approx(0.5f));
	REQUIRE(buffer.conservativeDepth(1, 0, 0) == Catch::Approx(0.9f));
	REQUIRE(buffer.nearestDepth(2, 0, 0) == Catch::Approx(0.5f));
	// A tile the near texel does not touch keeps its own depth in both channels.
	REQUIRE(buffer.nearestDepth(1, 1, 1) == Catch::Approx(0.9f));

	// Reverse-Z mirrors the polarity: the nearest is the larger value.
	HierarchicalDepthBuffer reverse(4, 4, DepthPolarity::ZeroIsFar);
	std::vector<float> reverseDepth(16, 0.1f);
	reverseDepth[5] = 0.75f;
	REQUIRE(reverse.build(reverseDepth));
	REQUIRE(reverse.nearestDepth(1, 0, 0) == Catch::Approx(0.75f));
	REQUIRE(reverse.conservativeDepth(1, 0, 0) == Catch::Approx(0.1f));

	// Out-of-range reads answer zero, like `conservativeDepth`.
	CHECK(buffer.nearestDepth(9, 0, 0) == 0.0f);
	CHECK(buffer.nearestDepth(0, 9, 0) == 0.0f);
}

TEST_CASE("occlusion: a box behind the wall is hidden, and the hole keeps it visible",
		  "[lotte][occlusion]")
{
	HierarchicalDepthBuffer buffer(16, 16, DepthPolarity::ZeroIsNear);
	REQUIRE(buffer.build(wallWithHole()));
	const glm::mat4 camera = orthographicCamera();

	// Behind the wall, away from the hole: hidden.
	const Elv::Util::Aabb behindWall = boxAt(-0.9f, 0.7f, -0.7f, 0.9f, 0.92f, 0.93f);
	REQUIRE(buffer.test(behindWall, camera) == OcclusionVerdict::Occluded);

	// The same depth slab over the hole: the hole is nearer, so the box may show through it.
	const Elv::Util::Aabb overHole = boxAt(-0.2f, -0.2f, 0.2f, 0.2f, 0.92f, 0.93f);
	REQUIRE(buffer.test(overHole, camera) == OcclusionVerdict::Visible);

	// Covering the whole screen necessarily covers the hole.
	const Elv::Util::Aabb all = boxAt(-1.0f, -1.0f, 1.0f, 1.0f, 0.92f, 0.93f);
	REQUIRE(buffer.test(all, camera) == OcclusionVerdict::Visible);

	// In front of the wall: visible even though it covers no hole.
	const Elv::Util::Aabb inFront = boxAt(-0.9f, 0.7f, -0.7f, 0.9f, 0.2f, 0.25f);
	REQUIRE(buffer.test(inFront, camera) == OcclusionVerdict::Visible);

	// Off-screen: no tiles to compare against, so keep it.
	const Elv::Util::Aabb offScreen = boxAt(4.0f, 4.0f, 6.0f, 6.0f, 0.92f, 0.93f);
	REQUIRE(buffer.test(offScreen, camera) == OcclusionVerdict::Visible);
}

TEST_CASE("occlusion: reverse-Z inverts which depth counts as behind", "[lotte][occlusion]")
{
	HierarchicalDepthBuffer buffer(16, 16, DepthPolarity::ZeroIsFar);
	std::vector<float> depth(16 * 16, 0.9f); // a near wall: 0.9 is close in reverse-Z
	REQUIRE(buffer.build(depth));
	const glm::mat4 camera = orthographicCamera();

	// 0.5 is farther than 0.9 under reverse-Z, so it is behind the wall.
	const Elv::Util::Aabb behind = boxAt(-0.5f, -0.5f, 0.5f, 0.5f, 0.5f, 0.55f);
	REQUIRE(buffer.test(behind, camera) == OcclusionVerdict::Occluded);
	// 0.95 is nearer than the wall.
	const Elv::Util::Aabb inFront = boxAt(-0.5f, -0.5f, 0.5f, 0.5f, 0.95f, 0.96f);
	REQUIRE(buffer.test(inFront, camera) == OcclusionVerdict::Visible);
}

TEST_CASE("occlusion: an unbuilt or unwired gate answers unknown", "[lotte][occlusion]")
{
	const glm::mat4 camera = orthographicCamera();
	const Elv::Util::Aabb probe = boxAt(-0.9f, 0.7f, -0.7f, 0.9f, 0.92f, 0.93f);

	Lotte::Gfx::HierarchicalOcclusionGate unbound(nullptr, nullptr);
	REQUIRE_FALSE(unbound.isReady());
	REQUIRE(unbound.test(probe) == OcclusionVerdict::Unknown);

	HierarchicalDepthBuffer buffer(16, 16, DepthPolarity::ZeroIsNear);
	Lotte::Gfx::HierarchicalOcclusionGate unbuilt(&buffer, &camera);
	REQUIRE_FALSE(unbuilt.isReady());
	REQUIRE(unbuilt.test(probe) == OcclusionVerdict::Unknown);

	REQUIRE(buffer.build(wallWithHole()));
	REQUIRE(unbuilt.isReady());
	REQUIRE(unbuilt.test(probe) == OcclusionVerdict::Occluded);

	// The query path is a documented stub until a renderer records and resolves queries.
	const Lotte::Gfx::QueryOcclusionGate queries;
	REQUIRE_FALSE(queries.isReady());
	REQUIRE(queries.test(probe) == OcclusionVerdict::Unknown);
}

TEST_CASE("occlusion: software rasteriser fills the depth image and feeds the pyramid",
		  "[lotte][occlusion]")
{
	const glm::mat4 camera = orthographicCamera();
	const float wallZ = worldZForDepth(0.5f);
	// Two triangles covering the whole viewport at depth 0.5.
	const std::vector<Lotte::Gfx::OccluderTriangle> wall {
		{ glm::vec3(-1.0f, -1.0f, wallZ), glm::vec3(1.0f, -1.0f, wallZ),
		  glm::vec3(1.0f, 1.0f, wallZ) },
		{ glm::vec3(-1.0f, -1.0f, wallZ), glm::vec3(1.0f, 1.0f, wallZ),
		  glm::vec3(-1.0f, 1.0f, wallZ) },
	};
	const std::vector<float> depth =
		Lotte::Gfx::rasterizeOccluderDepth(wall, 16, 16, camera, DepthPolarity::ZeroIsNear);
	REQUIRE(depth.size() == 16u * 16u);
	for (const float value : depth)
		CHECK(value == Catch::Approx(0.5f).margin(1e-3f));

	HierarchicalDepthBuffer buffer(16, 16, DepthPolarity::ZeroIsNear);
	REQUIRE(buffer.build(depth));
	// Like the hand-built wall image: a box behind it is hidden, one in front is kept.
	const Elv::Util::Aabb behind = boxAt(-0.5f, -0.5f, 0.5f, 0.5f, 0.7f, 0.75f);
	const Elv::Util::Aabb inFront = boxAt(-0.5f, -0.5f, 0.5f, 0.5f, 0.2f, 0.25f);
	REQUIRE(buffer.test(behind, camera) == OcclusionVerdict::Occluded);
	REQUIRE(buffer.test(inFront, camera) == OcclusionVerdict::Visible);

	// A triangle entirely in front of the near plane is clipped, leaving the far-plane image.
	const std::vector<Lotte::Gfx::OccluderTriangle> clipped {
		{ glm::vec3(-1.0f, -1.0f, 5.0f), glm::vec3(1.0f, -1.0f, 5.0f),
		  glm::vec3(0.0f, 1.0f, 5.0f) },
	};
	const std::vector<float> empty =
		Lotte::Gfx::rasterizeOccluderDepth(clipped, 4, 4, camera, DepthPolarity::ZeroIsNear);
	for (const float value : empty)
		CHECK(value == Catch::Approx(1.0f));
	// Reverse-Z starts at the far plane (0) and writes the nearest depth.
	const std::vector<float> reverse =
		Lotte::Gfx::rasterizeOccluderDepth(wall, 4, 4, camera, DepthPolarity::ZeroIsFar);
	CHECK(reverse[0] == Catch::Approx(0.5f).margin(1e-3f));
	CHECK(Lotte::Gfx::rasterizeOccluderDepth(wall, 0, 4, camera).empty());
}

TEST_CASE("occlusion: cullBoxes runs the frustum test before the gate", "[lotte][occlusion]")
{
	const glm::mat4 camera = orthographicCamera();
	const Elv::Util::Frustum frustum =
		Elv::Util::Frustum::fromViewProjection(camera, Elv::Util::ClipDepthRange::ZeroToOne);
	HierarchicalDepthBuffer buffer(16, 16, DepthPolarity::ZeroIsNear);
	REQUIRE(buffer.build(wallWithHole()));
	Lotte::Gfx::HierarchicalOcclusionGate gate(&buffer, &camera);

	const std::vector<Elv::Util::Aabb> boxes {
		boxAt(-0.8f, -0.8f, -0.6f, -0.6f, 0.92f, 0.93f), // 0 behind the wall: hidden
		boxAt(0.2f, 0.2f, 0.4f, 0.4f, 0.20f, 0.25f),     // 1 in front: visible
		boxAt(-0.5f, -0.5f, 0.5f, 0.5f, 1.5f, 1.6f),     // 2 beyond the far plane
	};
	std::vector<std::uint32_t> visible(boxes.size(), 99u);
	const std::size_t count = Lotte::Gfx::cullBoxes(
frustum, &gate, std::span<const Elv::Util::Aabb>(boxes), std::span<std::uint32_t>(visible));
	REQUIRE(count == 1u);
	REQUIRE(visible[0] == 1u);

	// Without a gate the occlusion test disappears and only the frustum rejects.
	std::vector<std::uint32_t> frustumOnly(boxes.size(), 99u);
	const std::size_t plain = Lotte::Gfx::cullBoxes(
frustum, nullptr, std::span<const Elv::Util::Aabb>(boxes),
		std::span<std::uint32_t>(frustumOnly));
	REQUIRE(plain == 2u);
	REQUIRE(frustumOnly[0] == 0u);
	REQUIRE(frustumOnly[1] == 1u);
}

TEST_CASE("occlusion: cullBoxes accepts a per-candidate verdict list", "[lotte][occlusion]")
{
	const glm::mat4 camera = orthographicCamera();
	const Elv::Util::Frustum frustum =
		Elv::Util::Frustum::fromViewProjection(camera, Elv::Util::ClipDepthRange::ZeroToOne);
	const std::vector<Elv::Util::Aabb> boxes {
		boxAt(-0.5f, -0.5f, 0.5f, 0.5f, 0.2f, 0.25f), // 0: in the frustum, no verdict
		boxAt(-0.5f, -0.5f, 0.5f, 0.5f, 0.8f, 0.85f), // 1: in the frustum, occluded
		boxAt(2.0f, 2.0f, 2.5f, 2.5f, 0.2f, 0.25f),   // 2: outside the frustum
		boxAt(-0.5f, -0.5f, 0.5f, 0.5f, 0.2f, 0.25f), // 3: in the frustum, no verdict entry
	};
	const std::vector<std::uint8_t> verdicts { 0u, 1u, 0u };
	std::vector<std::uint32_t> visible(boxes.size(), 99u);
	const std::size_t count = Lotte::Gfx::cullBoxes(frustum,
		std::span<const std::uint8_t>(verdicts), std::span<const Elv::Util::Aabb>(boxes),
		std::span<std::uint32_t>(visible));
	REQUIRE(count == 2u);
	CHECK(visible[0] == 0u);
	CHECK(visible[1] == 3u);
}

TEST_CASE("QueryOcclusionGate records the Kaldi query sequence and resolves its callback",
	  "[occlusion][query][gate]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::QueryOcclusionGate gate;
	CHECK_FALSE(gate.createPool(commands, 0u));
	REQUIRE(gate.createPool(commands, 4u));
	CHECK(gate.queryPool() != 0);
	gate.resetRange(commands);
	gate.begin(commands, 1u);
	gate.end(commands, 1u);
	gate.readResults(commands);
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	std::size_t createPools = 0;
	std::size_t resets = 0;
	std::size_t begins = 0;
	std::size_t ends = 0;
	const Kld::GfxOp* read = nullptr;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::CreateQueryPool) ++createPools;
		if (op.opcode == Kld::Opcode::ResetQueryPool) ++resets;
		if (op.opcode == Kld::Opcode::BeginQuery) ++begins;
		if (op.opcode == Kld::Opcode::EndQuery) ++ends;
		if (op.opcode == Kld::Opcode::ReadQueryResults) read = &op;
	}
	CHECK(createPools == 1u);
	CHECK(resets == 1u);
	CHECK(begins == 1u);
	CHECK(ends == 1u);
	REQUIRE(read != nullptr);
	CHECK(read->opt.opReadQueryResults.firstQuery == 0u);
	CHECK(read->opt.opReadQueryResults.queryCount == 4u);
	REQUIRE(read->opt.opReadQueryResults.callback != nullptr);
	const std::uint64_t values[4] { 0u, 1u, 0u, 1u };
	read->opt.opReadQueryResults.callback(values, 4u, read->opt.opReadQueryResults.userData);
	CHECK(gate.testQuery(0u) == OcclusionVerdict::Occluded);
	CHECK(gate.testQuery(1u) == OcclusionVerdict::Visible);
	CHECK(gate.testQuery(2u) == OcclusionVerdict::Occluded);
	CHECK(gate.testQuery(3u) == OcclusionVerdict::Visible);
	CHECK(gate.resolvedCount() == 4u);
	gate.clearResults();
	CHECK(gate.testQuery(1u) == OcclusionVerdict::Unknown);
}

TEST_CASE("CompositeOcclusionGate combines ready child gates conservatively",
	  "[lotte][occlusion][composite]")
{
	const glm::mat4 camera = glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
	Elv::Util::Aabb box;
	box.minimum = glm::vec3(-0.2f, -0.2f, -9.0f);
	box.maximum = glm::vec3(0.2f, 0.2f, -8.0f);

	Lotte::Gfx::CompositeOcclusionGate composite;
	composite.addGate(nullptr);
	CHECK(composite.gateCount() == 0u);
	CHECK_FALSE(composite.isReady());
	CHECK(composite.test(box) == OcclusionVerdict::Unknown);

	Lotte::Gfx::HierarchicalDepthBuffer unbuilt(4, 4, DepthPolarity::ZeroIsNear);
	Lotte::Gfx::HierarchicalOcclusionGate unbuiltGate(&unbuilt, &camera);
	composite.addGate(&unbuiltGate);
	CHECK_FALSE(composite.isReady());
	CHECK(composite.test(box) == OcclusionVerdict::Unknown);

	Lotte::Gfx::HierarchicalDepthBuffer farWall(4, 4, DepthPolarity::ZeroIsNear);
	REQUIRE(farWall.build(std::vector<float>(16, 1.0f)));
	Lotte::Gfx::HierarchicalOcclusionGate visibleGate(&farWall, &camera);
	composite.addGate(&visibleGate);
	CHECK(composite.isReady());
	CHECK(composite.test(box) == OcclusionVerdict::Visible);

	Lotte::Gfx::HierarchicalDepthBuffer nearWall(4, 4, DepthPolarity::ZeroIsNear);
	REQUIRE(nearWall.build(std::vector<float>(16, 0.2f)));
	Lotte::Gfx::HierarchicalOcclusionGate occludedGate(&nearWall, &camera);
	composite.addGate(&occludedGate);
	CHECK(composite.test(box) == OcclusionVerdict::Occluded);
	composite.clear();
	CHECK(composite.gateCount() == 0u);
	CHECK_FALSE(composite.isReady());
}

TEST_CASE("QueryOcclusionGate multi-frame ring rotates slots and resolves oldest frame",
	  "[occlusion][query][ring]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::QueryOcclusionGate gate;
	REQUIRE(gate.createPool(commands, 4u, 3u));
	CHECK(gate.frameRingSize() == 3u);
	CHECK(gate.slotsPerFrame() == 4u);
	CHECK(gate.frameQueryOffset(0u) == 0u);
	CHECK(gate.frameQueryOffset(1u) == 4u);
	CHECK(gate.frameQueryOffset(2u) == 8u);
	CHECK(gate.frameQueryOffset(3u) == 0u);

	for (std::uint32_t frame = 0u; frame < 4u; ++frame) {
		gate.beginFrame(commands);
		gate.beginForFrame(commands, 1u);
		gate.endForFrame(commands, 1u);
		gate.endFrame(commands);
	}
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	std::vector<std::uint32_t> resetOffsets;
	std::vector<std::uint32_t> beginIndices;
	const Kld::GfxOp* read = nullptr;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::ResetQueryPool)
			resetOffsets.push_back(op.opt.opResetQueryPool.firstQuery);
		if (op.opcode == Kld::Opcode::BeginQuery)
			beginIndices.push_back(op.opt.opBeginQuery.query);
		if (op.opcode == Kld::Opcode::ReadQueryResults)
			read = &op;
	}
	REQUIRE(resetOffsets.size() == 4u);
	CHECK(resetOffsets[0] == 0u);
	CHECK(resetOffsets[1] == 4u);
	CHECK(resetOffsets[2] == 8u);
	CHECK(resetOffsets[3] == 0u);
	REQUIRE(beginIndices.size() == 4u);
	CHECK(beginIndices[0] == 1u);
	CHECK(beginIndices[1] == 5u);
	CHECK(beginIndices[2] == 9u);
	CHECK(beginIndices[3] == 1u);
	REQUIRE(read != nullptr);
	CHECK(read->opt.opReadQueryResults.firstQuery == 0u);
	CHECK(read->opt.opReadQueryResults.queryCount == 4u);
	const std::uint64_t values[4] { 1u, 0u, 1u, 0u };
	read->opt.opReadQueryResults.callback(values, 4u, read->opt.opReadQueryResults.userData);
	CHECK(gate.testQuery(0u) == OcclusionVerdict::Visible);
	CHECK(gate.testQuery(1u) == OcclusionVerdict::Occluded);
	CHECK(gate.testQuery(2u) == OcclusionVerdict::Visible);
	CHECK(gate.testQuery(3u) == OcclusionVerdict::Occluded);
}

TEST_CASE("traceHiZ agrees with HierarchicalDepthBuffer::test across mip levels",
	  "[lotte][occlusion][hiz]")
{
	using namespace Lotte::Gfx;
	const glm::mat4 camera = glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
	const auto boxAt = [](float x0, float y0, float x1, float y1, float z0, float z1) {
		Elv::Util::Aabb box;
		box.minimum = glm::vec3(x0, y0, z0);
		box.maximum = glm::vec3(x1, y1, z1);
		return box;
	};
	std::vector<float> depths(16u * 16u, 0.4f);
	depths[3u * 16u + 3u] = 0.9f; // hole in one corner
	HierarchicalDepthBuffer nearPyr(16u, 16u, DepthPolarity::ZeroIsNear);
	REQUIRE(nearPyr.build(depths));
	const std::array<Elv::Util::Aabb, 3> boxes {
		boxAt(0.0f, 0.0f, 0.8f, 0.8f, -9.0f, -8.5f),   // behind solid quadrant
		boxAt(-0.9f, 0.2f, -0.2f, 0.9f, -9.0f, -8.5f), // covers the hole
		boxAt(0.0f, 0.0f, 0.8f, 0.8f, -2.5f, -2.0f),   // in front
	};
	const std::vector<std::uint8_t> verdicts = traceHiZ(nearPyr, camera, boxes);
	REQUIRE(verdicts.size() == boxes.size());
	for (std::size_t i = 0u; i < boxes.size(); ++i) {
		const bool refOccluded = nearPyr.test(boxes[i], camera) == OcclusionVerdict::Occluded;
		CHECK((verdicts[i] != 0u) == refOccluded);
	}

	std::vector<float> revDepths(16u * 16u, 0.6f);
	revDepths[3u * 16u + 3u] = 0.1f;
	HierarchicalDepthBuffer revPyr(16u, 16u, DepthPolarity::ZeroIsFar);
	REQUIRE(revPyr.build(revDepths));
	const std::vector<std::uint8_t> revVerdicts = traceHiZ(revPyr, camera, boxes);
	REQUIRE(revVerdicts.size() == boxes.size());
	for (std::size_t i = 0u; i < boxes.size(); ++i) {
		const bool refOccluded = revPyr.test(boxes[i], camera) == OcclusionVerdict::Occluded;
		CHECK((revVerdicts[i] != 0u) == refOccluded);
	}
}
