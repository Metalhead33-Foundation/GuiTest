/**
 * @file MorphTargetTests.cpp
 * @brief Checks the morph-target seam: validation, weights, CPU sums and GPU upload packing.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteMorphTarget.hpp>
#include <Lotte/GFX/LteMorphUpload.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/LteKld.hpp>
#include <vector>

using Lotte::Gfx::MorphTarget;
using Lotte::Gfx::MorphTargetSet;

namespace {

std::vector<Kld::GfxOp> morphWriteOps(Lotte::CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

} // namespace

TEST_CASE("Morph target deltas are validated against the base vertex count", "[morph][mesh]")
{
	MorphTargetSet set;
	set.setVertexCount(2);
	MorphTarget target;
	target.positions = { glm::fvec3(1.0f, 0.0f, 0.0f), glm::fvec3(0.0f, 1.0f, 0.0f) };
	CHECK(set.addTarget(target));
	CHECK(set.targetCount() == 1u);

	MorphTarget wrong;
	wrong.positions = { glm::fvec3(1.0f) };
	CHECK_FALSE(set.addTarget(wrong));
	CHECK(set.targetCount() == 1u);
	CHECK(set.weight(0) == Catch::Approx(0.0f));
}

TEST_CASE("Morph weights blend the target deltas", "[morph][mesh]")
{
	MorphTargetSet set;
	set.setVertexCount(1);
	MorphTarget target;
	target.positions = { glm::fvec3(2.0f, 0.0f, 0.0f) };
	target.normals = { glm::fvec3(0.0f, 1.0f, 0.0f) };
	REQUIRE(set.addTarget(target));
	set.setWeight(0, 0.25f);
	CHECK(set.weight(0) == Catch::Approx(0.25f));
	CHECK(set.displacement(0).x == Catch::Approx(0.5f));
	CHECK(set.normalDelta(0).y == Catch::Approx(0.25f));
	set.setWeight(0, 4.0f); // clamped
	CHECK(set.weight(0) == Catch::Approx(1.0f));
	CHECK(set.displacement(9) == glm::fvec3(0.0f));
}

TEST_CASE("Morph target upload packs weights before deltas and updates weights only",
	"[morph][upload]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	MorphTargetSet set;
	set.setVertexCount(2);
	MorphTarget target;
	target.positions = { glm::fvec3(1.0f, 0.0f, 0.0f), glm::fvec3(0.0f, 2.0f, 0.0f) };
	target.normals = { glm::fvec3(0.0f, 1.0f, 0.0f), glm::fvec3(0.0f, 0.0f, 1.0f) };
	target.tangents = { glm::fvec3(0.0f, 0.0f, 1.0f), glm::fvec3(1.0f, 0.0f, 0.0f) };
	REQUIRE(set.addTarget(target));
	set.setWeight(0, 0.5f);

	Lotte::Gfx::UploadedMorphTargets upload =
		Lotte::Gfx::UploadedMorphTargets::create(factory, set);
	REQUIRE(upload.isValid());
	CHECK(upload.targetCount() == 1u);
	CHECK(upload.vertexCount() == 2u);
	CHECK(upload.weightTexelCount() == 1u);
	CHECK(upload.deltaTexelOffset() == 1u);
	// 1 weight texel + 1 target * 2 vertices * 3 delta texels = 7 float4s.
	CHECK(upload.byteSize() == 7u * sizeof(glm::fvec4));
	CHECK(upload.uniforms().info == glm::uvec4(1u, 2u, 1u, 1u));

	const std::vector<Kld::GfxOp> before = morphWriteOps(commands);
	set.setWeight(0, 0.25f);
	upload.recordUpdateWeights(commands, set);
	const std::vector<Kld::GfxOp> after = morphWriteOps(commands);
	CHECK(after.size() > before.size());
	CHECK(after.back().opcode == Kld::Opcode::UpdateBufferObject);
	const Kld::OpUpdateBufferObject& update = after.back().opt.opUpdateBufferObject;
	CHECK(update.offset == 0u);
	CHECK(update.size == static_cast<std::uint32_t>(sizeof(glm::fvec4)));

	const std::size_t afterFirst = after.size();
	upload.recordUpdateWeights(commands, set);
	CHECK(morphWriteOps(commands).size() == afterFirst);
}
