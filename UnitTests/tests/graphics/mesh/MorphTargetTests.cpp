/**
 * @file MorphTargetTests.cpp
 * @brief Checks the morph-target seam: validation, weights, CPU sums and GPU upload packing.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Asset/LteGltfIO.hpp>
#include <Lotte/Asset/LteGltfMesh.hpp>
#include <Lotte/GFX/LteMorphTarget.hpp>
#include <Lotte/GFX/LteMorphUpload.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/Scene/LteSceneAnimation.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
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

TEST_CASE("glTF morph target accessors become a morph target set", "[morph][gltf]")
{
	using namespace Lotte;
	Asset::GltfAsset asset;
	asset.buffers.emplace_back();
	std::vector<std::byte>& bytes = asset.buffers.front();
	const auto appendVec3 = [&bytes](float x, float y, float z) {
		const float values[3] { x, y, z };
		const auto* begin = reinterpret_cast<const std::byte*>(values);
		bytes.insert(bytes.end(), begin, begin + sizeof(values));
	};
	// Base POSITION, then one target's POSITION and NORMAL deltas (two vertices each).
	appendVec3(0.0f, 0.0f, 0.0f);
	appendVec3(1.0f, 0.0f, 0.0f);
	appendVec3(0.0f, 1.0f, 0.0f);
	appendVec3(0.0f, 0.0f, 1.0f);
	appendVec3(0.0f, 0.0f, 1.0f);
	appendVec3(0.0f, 1.0f, 0.0f);
	const auto addView = [&asset](std::uint64_t offset, std::uint64_t length) {
		Asset::GltfBufferView view;
		view.buffer = 0;
		view.byteOffset = offset;
		view.byteLength = length;
		view.hasByteStride = false;
		asset.bufferViews.push_back(view);
	};
	addView(0, 24);
	addView(24, 24);
	addView(48, 24);
	const auto addAccessor = [&asset](std::uint32_t view) {
		Asset::GltfAccessor accessor;
		accessor.shape = Asset::AccessorShape::Vec3;
		accessor.component = Asset::AccessorComponent::Float;
		accessor.count = 2;
		accessor.bufferView = view;
		asset.accessors.push_back(accessor);
	};
	addAccessor(0);
	addAccessor(1);
	addAccessor(2);

	Asset::GltfPrimitive primitive;
	Asset::VertexStream base;
	base.semantic = Asset::VertexSemantic::Position;
	base.accessor = 0;
	primitive.attributes.push_back(base);
	Asset::GltfMorphTarget sourceTarget;
	Asset::VertexStream targetPosition;
	targetPosition.semantic = Asset::VertexSemantic::Position;
	targetPosition.accessor = 1;
	sourceTarget.attributes.push_back(targetPosition);
	Asset::VertexStream targetNormal;
	targetNormal.semantic = Asset::VertexSemantic::Normal;
	targetNormal.accessor = 2;
	sourceTarget.attributes.push_back(targetNormal);
	primitive.targets.push_back(sourceTarget);
	Asset::GltfMesh mesh;
	mesh.primitives.push_back(primitive);
	mesh.weights.push_back(0.25f);
	asset.meshes.push_back(mesh);

	MorphTargetSet set;
	std::string error;
	REQUIRE(Asset::buildMorphTargetSet(asset, 0, 0, set, &error));
	CHECK(error.empty());
	CHECK(set.vertexCount() == 2u);
	REQUIRE(set.targetCount() == 1u);
	CHECK(set.weight(0) == Catch::Approx(0.25f));
	const Gfx::MorphTarget& built = set.targets().front();
	REQUIRE(built.positions.size() == 2u);
	REQUIRE(built.normals.size() == 2u);
	CHECK(built.positions[1].z == Catch::Approx(1.0f));
	CHECK(built.normals[0].z == Catch::Approx(1.0f));
	CHECK(built.normals[1].y == Catch::Approx(1.0f));

	asset.accessors[1].count = 1;
	error.clear();
	CHECK_FALSE(Asset::buildMorphTargetSet(asset, 0, 0, set, &error));
	CHECK_FALSE(error.empty());
	CHECK(set.targetCount() == 0u);
}

TEST_CASE("Scene animation drives more than four morph weights", "[morph][scene][animation]")
{
	using namespace Lotte;
	auto targets = std::make_shared<Gfx::MorphTargetSet>();
	targets->setVertexCount(1);
	for (std::uint32_t target = 0; target < 8u; ++target)
		REQUIRE(targets->addTarget(Gfx::MorphTarget {}));
	auto node = std::make_shared<Scene::SceneMorphNode>();
	node->setMorphTargets(targets);
	Scene::SceneGraph graph;
	REQUIRE(graph.addChild(node));

	Scene::SceneAnimation animation;
	animation.duration = 2.0;
	animation.loop = false;
	Scene::SceneAnimationTrack track;
	track.target = node->id();
	track.path = Scene::SceneAnimationPath::MorphWeights;
	Scene::SceneAnimationKey start;
	start.time = 0.0;
	start.weights.assign(8u, 0.0f);
	Scene::SceneAnimationKey end;
	end.time = 2.0;
	end.weights = { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 0.2f, 0.4f, 0.8f };
	track.keys = { start, end };
	animation.tracks.push_back(track);
	animation.update(graph, 1.0);
	CHECK(targets->weight(0) == Catch::Approx(0.0f));
	CHECK(targets->weight(1) == Catch::Approx(0.125f));
	CHECK(targets->weight(4) == Catch::Approx(0.5f));
	CHECK(targets->weight(7) == Catch::Approx(0.4f));
}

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
	CHECK(upload.uniforms().info == glm::uvec4(1u, 2u, 0u, 1u));
	CHECK(upload.uniforms(5u).info == glm::uvec4(1u, 2u, 5u, 1u));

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

TEST_CASE("Morph weights remember the previous frame and expose the motion delta",
"[morph][mesh][motion]")
{
	MorphTargetSet set;
	set.setVertexCount(2);
	MorphTarget target;
	target.positions = { glm::fvec3(1.0f, 0.0f, 0.0f), glm::fvec3(0.0f, 2.0f, 0.0f) };
	REQUIRE(set.addTarget(target));
	REQUIRE(set.previousWeights().size() == 1u);
	CHECK(set.previousWeights()[0] == Catch::Approx(0.0f));
	set.setWeight(0, 0.5f);
	set.rememberWeights();
	CHECK(set.previousWeights()[0] == Catch::Approx(0.5f));
	// The weights did not move yet: the motion delta is zero.
	CHECK(set.motionDelta(0).x == Catch::Approx(0.0f));
	set.setWeight(0, 1.0f);
	CHECK(set.previousDisplacement(0).x == Catch::Approx(0.5f));
	CHECK(set.displacement(0).x == Catch::Approx(1.0f));
	CHECK(set.motionDelta(0).x == Catch::Approx(0.5f));
	CHECK(set.motionDelta(1).y == Catch::Approx(1.0f));
}

TEST_CASE("MorphPreviousWeights packs the previous weights and updates only on change",
"[morph][mesh][motion]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	MorphTargetSet set;
	set.setVertexCount(2);
	MorphTarget target;
	target.positions = { glm::fvec3(1.0f, 0.0f, 0.0f), glm::fvec3(0.0f, 1.0f, 0.0f) };
	REQUIRE(set.addTarget(target));
	set.setWeight(0, 0.25f);
	set.rememberWeights();
	Lotte::Gfx::MorphPreviousWeights previous =
		Lotte::Gfx::MorphPreviousWeights::create(factory, set);
	REQUIRE(previous.isValid());
	CHECK(previous.targetCount() == 1u);
	CHECK(previous.texelCount() == 1u);
	CHECK(previous.byteSize() == static_cast<std::uint32_t>(sizeof(glm::fvec4)));

	// No change: no update op.
	const std::size_t before = morphWriteOps(commands).size();
	previous.recordUpdate(commands, set);
	CHECK(morphWriteOps(commands).size() == before);

	set.setWeight(0, 0.75f);
	set.rememberWeights();
	previous.recordUpdate(commands, set);
	const std::vector<Kld::GfxOp> after = morphWriteOps(commands);
	CHECK(after.size() > before);
	CHECK(after.back().opcode == Kld::Opcode::UpdateBufferObject);
	CHECK(after.back().opt.opUpdateBufferObject.size
		== static_cast<std::uint32_t>(sizeof(glm::fvec4)));

	// The binding is a read-only storage buffer at the caller's slot.
previous.recordBind(commands, 7u);
const std::vector<Kld::GfxOp> bound = morphWriteOps(commands);
REQUIRE(bound.back().opcode == Kld::Opcode::BindStorageBuffer);
CHECK(bound.back().opt.opBindStorageBuffer.slot == 7u);
CHECK(bound.back().opt.opBindStorageBuffer.buffer == previous.handle());
}
