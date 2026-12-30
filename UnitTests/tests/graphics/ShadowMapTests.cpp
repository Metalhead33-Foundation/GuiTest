/**
 * @file ShadowMapTests.cpp
 * @brief The directional shadow map's CPU projection/PCF and its depth-only command stream.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteShadowCascades.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteShadowStability.hpp>
#include <algorithm>
#include <array>
#include <vector>

namespace {

using namespace Lotte::Gfx;
using Lotte::CommandBuffer;

std::vector<Kld::GfxOp> writeOps(CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

std::size_t findOp(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	const auto found = std::find_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; });
	return static_cast<std::size_t>(std::distance(ops.begin(), found));
}

MeshData triangle()
{
	MeshData mesh { VertexLayoutBuilder {}.with(VertexChannel::Position).build() };
	const float points[3][3] { { -1.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, -1.0f },
							   { 0.0f, 0.0f, 1.0f } };
	for (const auto& point : points) {
		const std::uint32_t vertex = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::Position, point));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[3] { 0, 1, 2 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

Pipeline shadowPipeline(const VertexLayout& layout)
{
	const auto& vertex = Lotte::Gfx::embeddedShader("shadow.vert");
	const auto& fragment = Lotte::Gfx::embeddedShader("shadow.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
					  ShaderBinary(fragment.stage, fragment.wordSpan()) },
					layout.attributes(), layout.stride());
}

Pipeline instancedShadowPipeline(const VertexLayout& layout)
{
	const auto& vertex = Lotte::Gfx::embeddedShader("shadow_instanced.vert");
	const auto& fragment = Lotte::Gfx::embeddedShader("shadow.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
					  ShaderBinary(fragment.stage, fragment.wordSpan()) },
					layout.attributes(), layout.stride());
}

/// @brief A shadow caster vertex module by name over `shadow.frag`.
Pipeline shadowPipeline(const VertexLayout& layout, const char* vertexModule)
{
	const auto& vertex = Lotte::Gfx::embeddedShader(vertexModule);
	const auto& fragment = Lotte::Gfx::embeddedShader("shadow.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
					  ShaderBinary(fragment.stage, fragment.wordSpan()) },
					layout.attributes(), layout.stride());
}

/// @brief The triangle with the two skinning channels a skinned caster declares.
MeshData skinnedTriangle()
{
	MeshData mesh { VertexLayoutBuilder {}.with(VertexChannel::Position)
						.with(VertexChannel::Joints0)
						.with(VertexChannel::Weights0)
						.build() };
	const float points[3][3] { { -1.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, -1.0f },
							   { 0.0f, 0.0f, 1.0f } };
	const float joints[4] { 0.0f, 0.0f, 0.0f, 0.0f };
	const float weights[4] { 1.0f, 0.0f, 0.0f, 0.0f };
	for (const auto& point : points) {
		const std::uint32_t vertex = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::Position, point));
		REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::Joints0, joints));
		REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::Weights0, weights));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[3] { 0, 1, 2 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

} // namespace

TEST_CASE("A directional shadow map projects and filters a depth image", "[shadow][lotte]")
{
	DirectionalShadowMapDescription description;
	description.resolution = 4;
	description.centre = glm::fvec3(0.0f);
	description.radius = 10.0f;
	description.distance = 20.0f;
	description.nearPlane = 0.1f;
	description.farPlane = 40.0f;
	description.normalBias = 0.0f;
	description.slopeBias = 0.0f;
	DirectionalShadowMap map(description);
	REQUIRE(map.resolution() == 4u);
	CHECK(map.depths().size() == 16u);

	const glm::fvec4 centre = map.shadowCoordinate(glm::fvec3(0.0f));
	CHECK(centre.x == Catch::Approx(0.5f));
	CHECK(centre.y == Catch::Approx(0.5f));
	CHECK(centre.z == Catch::Approx(0.5f).margin(0.01f));
	CHECK(map.visibility(glm::fvec3(0.0f), 1.0f) == Catch::Approx(1.0f));

	for (std::uint32_t y = 0; y < 4; ++y) {
		for (std::uint32_t x = 0; x < 4; ++x) {
			map.setDepth(x, y, 0.2f);
		}
	}
	CHECK(map.visibility(glm::fvec3(0.0f), 1.0f) == Catch::Approx(0.0f));
	CHECK(map.visibility(glm::fvec3(1000.0f), 1.0f) == Catch::Approx(1.0f));
}

TEST_CASE("A directional shadow camera sits on the light side of its centre", "[shadow][direction]")
{
	DirectionalShadowMapDescription description;
	description.resolution = 4;
	description.lightDirection = glm::fvec3(0.0f, 1.0f, 0.0f);
	description.centre = glm::fvec3(0.0f);
	description.radius = 10.0f;
	description.distance = 20.0f;
	description.nearPlane = 0.1f;
	description.farPlane = 40.0f;
	description.normalBias = 0.0f;
	description.slopeBias = 0.0f;
	DirectionalShadowMap map(description);

	const glm::fvec4 centre = map.shadowCoordinate(glm::fvec3(0.0f));
	const glm::fvec4 towardsLight = map.shadowCoordinate(glm::fvec3(0.0f, 5.0f, 0.0f));
	const glm::fvec4 awayFromLight = map.shadowCoordinate(glm::fvec3(0.0f, -5.0f, 0.0f));
	// A caster towards the light is nearer the light camera, so its normalized depth is smaller.
	CHECK(towardsLight.z < centre.z);
	CHECK(awayFromLight.z > centre.z);
	// The map's depth is the canonical Lotte `[0, 1]` (`RH_ZO`) form, not OpenGL's `[-1, 1]`:
	// the GL backend rewrites clip Z in the vertex stage, so a `glm::ortho` matrix would be
	// double-rewritten and make the interior read as shadowed.
	const glm::fvec4 nearPlane = map.shadowCoordinate(glm::fvec3(0.0f, 19.9f, 0.0f));
	const glm::fvec4 farPlane = map.shadowCoordinate(glm::fvec3(0.0f, -20.0f, 0.0f));
	CHECK(centre.z >= 0.0f);
	CHECK(centre.z <= 1.0f);
	CHECK(nearPlane.z >= 0.0f);
	CHECK(nearPlane.z < 0.01f);
	CHECK(farPlane.z > 0.99f);
	CHECK(farPlane.z <= 1.0f);

	// Fill the map with that caster depth: the centre receiver must be shadowed.
	for (std::uint32_t y = 0; y < description.resolution; ++y) {
		for (std::uint32_t x = 0; x < description.resolution; ++x) {
			map.setDepth(x, y, towardsLight.z);
		}
	}
	CHECK(map.visibility(glm::fvec3(0.0f), 1.0f) == Catch::Approx(0.0f));
}

TEST_CASE("A point shadow map writes six face cameras into the frame block",
		"[shadow][point]")
{
	PointShadowMap map;
	CHECK_FALSE(map.isValid());
	PointShadowMapDescription description;
	description.resolution = 512;
	description.position = glm::vec3(1.0f, 2.0f, 3.0f);
	description.range = 10.0f;
	map.configure(description);
	REQUIRE(map.isValid());

	FrameUniforms frame;
	map.applyTo(frame, 4u);
	CHECK(frame.pointShadowParameters.x == Catch::Approx(1.0f));
	CHECK(frame.pointShadowParameters.y == Catch::Approx(1.0f / 512.0f));
	CHECK(frame.pointShadowParameters.w == Catch::Approx(4.0f));
	for (std::size_t face = 0; face < 6; ++face) {
		CHECK(frame.pointViewProjection[face] == map.viewProjection(face));
		CHECK(frame.pointViewProjection[face] != glm::mat4(1.0f));
	}
	// Opposite faces look in opposite directions: a point in front of +X must project in front of
	// the +X camera and behind the -X camera.
	const glm::vec4 world(description.position.x + 4.0f, description.position.y,
		description.position.z, 1.0f);
	const glm::vec4 positive = frame.pointViewProjection[0] * world;
	const glm::vec4 negative = frame.pointViewProjection[1] * world;
	CHECK(positive.w > 0.0f);
	CHECK(negative.w < 0.0f);
}

TEST_CASE("The point shadow face atlas tiles the six faces row-major", "[shadow][point][atlas]")
{
	// The forward shader samples all six faces through one binding, inside the 32-sampler ceiling
	// of a GL fragment stage, and indexes the tiles as `(face % Columns, face / Columns)`. The
	// tile table the depth pass renders into must agree with that formula.
	REQUIRE(PointShadowAtlasColumns * PointShadowAtlasRows == PointShadowFaceCount);
	const std::uint16_t tileSize = 512;
	for (std::size_t face = 0; face < PointShadowFaceCount; ++face) {
		const PixelRect tile = pointShadowAtlasTile(face, tileSize);
		CHECK(tile.width == Catch::Approx(float(tileSize)));
		CHECK(tile.height == Catch::Approx(float(tileSize)));
		CHECK(tile.x == Catch::Approx(float(face % PointShadowAtlasColumns) * tileSize));
		CHECK(tile.y == Catch::Approx(float(face / PointShadowAtlasColumns) * tileSize));
		CHECK(tile.right() <= float(tileSize * PointShadowAtlasColumns));
		CHECK(tile.bottom() <= float(tileSize * PointShadowAtlasRows));
	}
	// An out-of-range face or a zero tile has no rectangle.
	CHECK(pointShadowAtlasTile(PointShadowFaceCount, tileSize).width == Catch::Approx(0.0f));
	CHECK(pointShadowAtlasTile(0, 0).height == Catch::Approx(0.0f));
}

TEST_CASE("A tile record restricts the viewport and the scissor to the tile", "[shadow][point][atlas]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const MeshData mesh = triangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();

	ShadowPass pass = ShadowPass::create(factory, shadowPipeline(mesh.vertexLayout()));
	RenderTargetDescription targetDescription;
	targetDescription.width = 96;
	targetDescription.height = 64;
	targetDescription.depth = true;
	const RenderTarget atlas = RenderTarget::create(factory, targetDescription);
	REQUIRE(atlas.isValid());

	const PixelRect tile { 32.0f, 0.0f, 32.0f, 32.0f };
	pass.record(atlas, tile, glm::mat4(1.0f), view, range);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const std::size_t begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTriangles);
	REQUIRE(begin < ops.size());
	REQUIRE(draw < ops.size());
	// The scissor recorded *before* `BeginRenderPass` is `RenderTarget::beginPass`'s whole-target
	// reset; the tile scope lives inside the pass, so scan forward from there.
	std::size_t viewport = ops.size();
	std::size_t scissor = ops.size();
	for (std::size_t index = begin; index < draw; ++index) {
		if (viewport == ops.size() && ops[index].opcode == Kld::Opcode::SetViewport)
			viewport = index;
		if (scissor == ops.size() && ops[index].opcode == Kld::Opcode::SetScissor)
			scissor = index;
	}
	REQUIRE(viewport < ops.size());
	REQUIRE(scissor < ops.size());
	// The target is 64 rows tall and the HAL's rectangle origin is bottom-left, so the top row of
	// tiles sits at y = 32. Viewport and scissor agree: a caster must not spill into the
	// neighbouring faces.
	CHECK(ops[viewport].opt.opSetViewport.x == Catch::Approx(32.0f));
	CHECK(ops[viewport].opt.opSetViewport.y == Catch::Approx(32.0f));
	CHECK(ops[viewport].opt.opSetViewport.width == Catch::Approx(32.0f));
	CHECK(ops[viewport].opt.opSetViewport.height == Catch::Approx(32.0f));
	CHECK(ops[scissor].opt.opSetScissor.x == 32);
	CHECK(ops[scissor].opt.opSetScissor.y == 32);
	CHECK(ops[scissor].opt.opSetScissor.width == 32u);
	CHECK(ops[scissor].opt.opSetScissor.height == 32u);
}

TEST_CASE("A spot shadow map writes its perspective camera into the frame block", "[shadow][lotte]")
{
	SpotShadowMapDescription description;
	description.resolution = 8;
	description.position = glm::fvec3(0.0f, 2.0f, 0.0f);
	description.direction = glm::fvec3(0.0f, -1.0f, 0.0f);
	description.outerConeCosine = 0.5f;
	description.nearPlane = 0.1f;
	description.farPlane = 20.0f;
	description.normalBias = 0.002f;
	SpotShadowMap map;
	map.configure(description);
	REQUIRE(map.isValid());
	FrameUniforms frame;
	map.applyTo(frame, 4u);
	CHECK(frame.spotViewProjection == map.lightViewProjection());
	CHECK(frame.spotShadowParameters.x == Catch::Approx(1.0f));
	CHECK(frame.spotShadowParameters.y == Catch::Approx(0.125f));
	CHECK(frame.spotShadowParameters.z == Catch::Approx(0.002f));
	CHECK(frame.spotShadowParameters.w == Catch::Approx(4.0f));
}

TEST_CASE("The shadow pass records a depth-only draw", "[shadow][lotte]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const MeshData mesh = triangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();

	ShadowPass pass = ShadowPass::create(factory, shadowPipeline(mesh.vertexLayout()));
	RenderTargetDescription targetDescription;
	targetDescription.width = 32;
	targetDescription.height = 32;
	targetDescription.depth = true;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);
	REQUIRE(target.isValid());

	pass.record(target, glm::mat4(1.0f), view, range);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const std::size_t begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	const std::size_t pipeline = findOp(ops, Kld::Opcode::BindPipeline);
	const std::size_t uniform = findOp(ops, Kld::Opcode::BindUniformBuffer);
	const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTriangles);
	REQUIRE(begin < ops.size());
	REQUIRE(pipeline < ops.size());
	REQUIRE(uniform < ops.size());
	REQUIRE(draw < ops.size());
	CHECK(begin < pipeline);
	CHECK(pipeline < uniform);
	CHECK(uniform < draw);
}

TEST_CASE("An instanced shadow pass binds the instance buffer and draws every instance",
	  "[shadow][instanced]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const MeshData mesh = triangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	MeshDrawRange range = drawRangesOf(mesh).front();
	range.instanceCount = 3;

	std::array<InstanceRecord, 3> records {};
	for (std::size_t index = 0; index < records.size(); ++index) {
		records[index].model = glm::mat4(1.0f);
		records[index].model[3] = glm::fvec4(float(index) * 2.0f, 0.0f, 0.0f, 1.0f);
		records[index].tint = glm::fvec4(1.0f, 1.0f, 1.0f, float(index + 1));
	}
	InstanceBuffer instances = InstanceBuffer::create(factory, records);
	REQUIRE(instances.isValid());

	CHECK_THROWS(ShadowPass::createInstanced(factory, Pipeline()));
	ShadowPass pass = ShadowPass::createInstanced(factory,
		instancedShadowPipeline(mesh.vertexLayout()));
	REQUIRE(pass.isValid());
	CHECK(pass.instanced());

	RenderTargetDescription targetDescription;
	targetDescription.width = 32;
	targetDescription.height = 32;
	targetDescription.depth = true;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);
	REQUIRE(target.isValid());

	pass.record(target, glm::mat4(1.0f), view, range, instances);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const std::size_t begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	const std::size_t pipeline = findOp(ops, Kld::Opcode::BindPipeline);
	const std::size_t uniform = findOp(ops, Kld::Opcode::BindUniformBuffer);
	const std::size_t storage = findOp(ops, Kld::Opcode::BindStorageBuffer);
	const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTrianglesInstanced);
	REQUIRE(begin < ops.size());
	REQUIRE(pipeline < ops.size());
	REQUIRE(uniform < ops.size());
	REQUIRE(storage < ops.size());
	REQUIRE(draw < ops.size());
	CHECK(begin < pipeline);
	CHECK(pipeline < uniform);
	CHECK(uniform < storage);
	CHECK(storage < draw);
	const Kld::OpBindStorageBuffer& binding = ops[storage].opt.opBindStorageBuffer;
	CHECK(binding.slot == 1u);
	CHECK(binding.buffer == instances.handle());
	CHECK(binding.size == instances.byteSize());
	CHECK(binding.access == Kld::StorageAccess::ReadOnly);
	const Kld::OpDrawIndexedTrianglesInstanced& instancedDraw =
		ops[draw].opt.opDrawIndexedTrianglesInstanced;
	CHECK(instancedDraw.instanceCount == 3u);
	CHECK(instancedDraw.indexCount == range.indexCount);
	CHECK(instancedDraw.firstInstance == 0u);
	CHECK(findOp(ops, Kld::Opcode::DrawIndexedTriangles) == ops.size());

	// The static record overload is refused on the instanced pass and the instanced overload on
	// a static pass; asking for more instances than were uploaded is refused too.
	CHECK_THROWS(pass.record(target, glm::mat4(1.0f), view, range));
	ShadowPass staticPass = ShadowPass::create(factory, shadowPipeline(mesh.vertexLayout()));
	CHECK_THROWS(staticPass.record(target, glm::mat4(1.0f), view, range, instances));
	MeshDrawRange tooMany = range;
	tooMany.instanceCount = 4;
	CHECK_THROWS(pass.record(target, glm::mat4(1.0f), view, tooMany, instances));

	// Zero instances records no pass at all.
	MeshDrawRange none = range;
	none.instanceCount = 0;
	const std::size_t beforeNone = writeOps(commands).size();
	pass.record(target, glm::mat4(1.0f), view, none, instances);
	CHECK(writeOps(commands).size() == beforeNone);

	// The tile overload carries the same instanced binding and draw into a face tile.
	const std::size_t beforeTile = writeOps(commands).size();
	pass.record(target, PixelRect { 8.0f, 4.0f, 16.0f, 12.0f }, glm::mat4(1.0f), view, range,
		instances);
	const std::vector<Kld::GfxOp> tileOps = writeOps(commands);
	CHECK(count_if(tileOps.begin() + static_cast<std::ptrdiff_t>(beforeTile), tileOps.end(),
			  [](const Kld::GfxOp& op) {
				  return op.opcode == Kld::Opcode::DrawIndexedTrianglesInstanced;
			  }) == 1);
	CHECK(count_if(tileOps.begin() + static_cast<std::ptrdiff_t>(beforeTile), tileOps.end(),
			  [&instances](const Kld::GfxOp& op) {
				  return op.opcode == Kld::Opcode::BindStorageBuffer &&
					  op.opt.opBindStorageBuffer.slot == 1u &&
					  op.opt.opBindStorageBuffer.buffer == instances.handle();
			  }) == 1);
}

TEST_CASE("A skinned caster reads a texture palette when the pass declares one",
		"[shadow][skin]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const MeshData mesh = skinnedTriangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();
	RenderTargetDescription targetDescription;
	targetDescription.width = 32;
	targetDescription.height = 32;
	targetDescription.depth = true;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);
	REQUIRE(target.isValid());

	ShadowPass pass = ShadowPass::createSkinned(factory,
			shadowPipeline(mesh.vertexLayout(), "shadow_skinned_tex.vert"),
			SkinPaletteForm::Matrix, SkinPaletteBinding::Texture);
	REQUIRE(pass.isValid());
	CHECK(pass.skinning());
	CHECK(pass.paletteForm() == SkinPaletteForm::Matrix);
	CHECK(pass.paletteBinding() == SkinPaletteBinding::Texture);

	UploadedSkinPaletteTexture palette(1);
	palette.recordCreate(commands);
	REQUIRE(palette.isValid());
	palette.palette().setJoint(0, glm::mat4(1.0f));
	pass.record(target, glm::mat4(1.0f), view, range, palette);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const std::size_t update = findOp(ops, Kld::Opcode::UpdateTexture2D);
	const std::size_t begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	std::size_t binding = ops.size();
	for (std::size_t index = 0; index < ops.size(); ++index) {
		if (ops[index].opcode == Kld::Opcode::BindTexture
			&& ops[index].opt.opBindTexture.slot == SkinPaletteTextureSlot)
			binding = index;
	}
	const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTriangles);
	REQUIRE(update < ops.size());
	REQUIRE(begin < ops.size());
	REQUIRE(binding < ops.size());
	REQUIRE(draw < ops.size());
	CHECK(update < begin); // the image update happens outside the pass
	CHECK(begin < binding);
	CHECK(binding < draw);
	CHECK(ops[binding].opt.opBindTexture.texture == palette.textureHandle());
	// A texture-binding pass declares no palette storage buffer, so it binds none.
	for (const Kld::GfxOp& op : ops)
		CHECK_FALSE(op.opcode == Kld::Opcode::BindStorageBuffer);

	// The dual-quaternion texture pass is a different pipeline: it takes the DQ palette and
	// refuses the matrix one, as the storage-buffer pair refuses its mirror.
	ShadowPass dualPass = ShadowPass::createSkinned(factory,
			shadowPipeline(mesh.vertexLayout(), "shadow_skinned_dq_tex.vert"),
			SkinPaletteForm::DualQuaternion, SkinPaletteBinding::Texture);
	REQUIRE(dualPass.isValid());
	UploadedSkinPaletteTexture dualTexture(1, SkinPaletteForm::DualQuaternion);
	dualTexture.recordCreate(commands);
	REQUIRE(dualTexture.isValid());
	CHECK_THROWS(dualPass.record(target, glm::mat4(1.0f), view, range, palette));
	dualPass.record(target, glm::mat4(1.0f), view, range, dualTexture);

	ShadowPass bufferPass = ShadowPass::createSkinned(factory,
			shadowPipeline(mesh.vertexLayout(), "shadow_skinned_dq.vert"),
			SkinPaletteForm::DualQuaternion, SkinPaletteBinding::StorageBuffer);
	REQUIRE(bufferPass.isValid());
	CHECK_THROWS(bufferPass.record(target, glm::mat4(1.0f), view, range, palette));
	UploadedSkinPalette dualBuffer(1, SkinPaletteForm::DualQuaternion);
	dualBuffer.recordCreate(commands);
	bufferPass.record(target, glm::mat4(1.0f), view, range, dualBuffer);
}

TEST_CASE("The frame block carries the map's camera, texel size and biases", "[shadow][lotte]")
{
	DirectionalShadowMapDescription description;
	description.resolution = 4;
	description.radius = 10.0f;
	description.distance = 20.0f;
	description.nearPlane = 0.1f;
	description.farPlane = 40.0f;
	description.normalBias = 0.0025f;
	description.slopeBias = 0.01f;
	DirectionalShadowMap map(description);

	FrameUniforms frame;
	map.applyTo(frame);
	CHECK(frame.lightViewProjection == map.lightViewProjection());
	CHECK(frame.shadowParameters.x == Catch::Approx(1.0f));
	CHECK(frame.shadowParameters.y == Catch::Approx(0.25f));
	CHECK(frame.shadowParameters.z == Catch::Approx(0.0025f));
	CHECK(frame.shadowParameters.w == Catch::Approx(0.01f));
	// A cascade index writes the corresponding matrix field, leaving the others alone.
	const glm::mat4 first = frame.lightViewProjection;
	map.applyTo(frame, 2u);
	CHECK(frame.lightViewProjection == first);
	CHECK(frame.lightViewProjection2 == map.lightViewProjection());
	// Nothing else in the block moved: the map fills the shadow half of the frame, not the frame.
	CHECK(frame.lightColour == glm::fvec4(1.0f, 1.0f, 1.0f, 0.0f));
	CHECK(frame.viewProjection == glm::mat4(1.0f));

	// A map that was never configured is not a lookup, and the shader's enable flag says so.
	FrameUniforms blank;
	DirectionalShadowMap empty;
	empty.applyTo(blank);
	CHECK(blank.shadowParameters.x == Catch::Approx(0.0f));

	// GPU-only callers use `configureCamera()` without allocating the CPU depth buffer; `applyTo`
	// must still mark the shadow lookup enabled.
	DirectionalShadowMap cameraOnly;
	cameraOnly.configureCamera(description);
	CHECK(cameraOnly.depths().empty());
	FrameUniforms cameraFrame;
	cameraOnly.applyTo(cameraFrame);
	CHECK(cameraFrame.shadowParameters.x == Catch::Approx(1.0f));
	CHECK(cameraFrame.shadowParameters.y == Catch::Approx(0.25f));
	CHECK(cameraFrame.lightViewProjection == cameraOnly.lightViewProjection());
}

TEST_CASE("The reference visibility is what the shader transcribes", "[shadow][lotte]")
{
	DirectionalShadowMapDescription description;
	description.resolution = 4;
	description.radius = 10.0f;
	description.distance = 20.0f;
	description.nearPlane = 0.1f;
	description.farPlane = 40.0f;
	description.normalBias = 0.0f;
	description.slopeBias = 0.0f;

	// A caster in front of the receiver: every texel at 0.2 is nearer the light than the centre's
	// depth, so the whole bilinear tap is occluded and the answer is exactly zero.
	DirectionalShadowMap occluded(description);
	for (std::uint32_t y = 0; y < description.resolution; ++y) {
		for (std::uint32_t x = 0; x < description.resolution; ++x) {
			occluded.setDepth(x, y, 0.2f);
		}
	}
	CHECK(occluded.visibility(glm::fvec3(0.0f), 1.0f) == Catch::Approx(0.0f));
	// The same map with the receiver in front of the caster is fully lit.
	DirectionalShadowMap clear(description);
	for (std::uint32_t y = 0; y < description.resolution; ++y) {
		for (std::uint32_t x = 0; x < description.resolution; ++x) {
			clear.setDepth(x, y, 0.9f);
		}
	}
	CHECK(clear.visibility(glm::fvec3(0.0f), 1.0f) == Catch::Approx(1.0f));

	// A single occluded texel takes only its bilinear weight, which is what makes the filter a
	// fraction rather than a switch - the property the shader's bilinear 2x2 loop reproduces.
	// Texel (1, 1) is one of the four texels around the origin receiver's half-texel position
	// (weight 1/4), so it is the one to occlude.
	DirectionalShadowMap single(description);
	single.setDepth(1, 1, 0.1f);
	const float coverage = single.visibility(glm::fvec3(0.0f), 1.0f);
	CHECK(coverage < 1.0f);
	CHECK(coverage == Catch::Approx(0.75f));
}

TEST_CASE("PCSS and VSM shadow quality tiers filter a depth map", "[shadow][pcss][vsm]")
{
	DirectionalShadowMapDescription description;
	description.resolution = 16;
	description.radius = 10.0f;
	description.distance = 20.0f;
	description.nearPlane = 0.1f;
	description.farPlane = 40.0f;
	description.normalBias = 0.0f;
	description.slopeBias = 0.0f;
	DirectionalShadowMap map(description);
	const glm::vec3 receiver(0.0f);
	const float receiverDepth = map.shadowCoordinate(receiver).z;
	for (std::uint32_t y = 0; y < description.resolution; ++y)
		for (std::uint32_t x = 0; x < description.resolution; ++x)
			map.setDepth(x, y, receiverDepth - 0.1f);
	CHECK(map.visibility(receiver, 1.0f) < 1.0f);
	PcssSettings pcss;
	pcss.blockerSearchRadius = 0.08f;
	pcss.samples = 16u;
	CHECK(map.visibilityPcss(receiver, 1.0f, pcss) == Catch::Approx(0.0f).margin(1e-3f));
	VsmSettings vsm;
	CHECK(map.visibilityVsm(receiver, 1.0f, vsm) < 0.1f);
	map.clear();
	CHECK(map.visibilityPcss(receiver, 1.0f, pcss) == Catch::Approx(1.0f));
	CHECK(map.visibilityVsm(receiver, 1.0f, vsm) == Catch::Approx(1.0f));
}

TEST_CASE("Spot and point shadow arrays fill per-slot frame entries", "[shadow][arrays]")
{
	FrameUniforms frame;
	SpotShadowArray spots;
	CHECK_FALSE(spots.isValid());
	CHECK(spots.count() == 0u);
	SpotShadowMapDescription spot;
	spot.resolution = 64;
	spot.position = glm::vec3(2.0f, 5.0f, 0.0f);
	spot.direction = glm::vec3(0.0f, -1.0f, 0.0f);
	CHECK(spots.configure(0u, 3u, spot));
	spot.position = glm::vec3(-4.0f, 5.0f, 1.0f);
	CHECK(spots.configure(1u, 7u, spot));
	CHECK_FALSE(spots.configure(Lotte::Gfx::MaxSpotShadowLights, 0u, spot));
	CHECK(spots.isValid());
	CHECK(spots.count() == 2u);
	spots.applyTo(frame);
	CHECK(frame.spotShadowArrayParameters[0].x == Catch::Approx(1.0f));
	CHECK(frame.spotShadowArrayParameters[0].y == Catch::Approx(1.0f / 64.0f));
	CHECK(frame.spotShadowArrayParameters[0].w == Catch::Approx(3.0f));
	CHECK(frame.spotShadowArrayParameters[1].w == Catch::Approx(7.0f));
	CHECK(frame.spotShadowViewProjections[0] == spots.map(0u)->lightViewProjection());
	CHECK(frame.spotShadowViewProjections[1] == spots.map(1u)->lightViewProjection());
	// Slot 0 mirrors the legacy single-spot fields, and the spot atlas is 2x2.
	CHECK(frame.spotShadowParameters.w == Catch::Approx(3.0f));
	CHECK(frame.spotViewProjection == frame.spotShadowViewProjections[0]);
	CHECK(frame.shadowAtlas.z == Catch::Approx(float(SpotShadowAtlasColumns)));
	CHECK(frame.shadowQuality.y == Catch::Approx(float(SpotShadowAtlasRows)));
	CHECK(spotShadowAtlasTile(0u, 64).x == Catch::Approx(0.0f));
	CHECK(spotShadowAtlasTile(1u, 64).x == Catch::Approx(64.0f));
	CHECK(spotShadowAtlasTile(2u, 64).y == Catch::Approx(64.0f));
	CHECK(spotShadowAtlasTile(Lotte::Gfx::MaxSpotShadowLights, 64).width == Catch::Approx(0.0f));

	PointShadowArray points;
	CHECK_FALSE(points.isValid());
	PointShadowMapDescription point;
	point.resolution = 128;
	point.position = glm::vec3(1.0f, 2.0f, 3.0f);
	CHECK(points.configure(1u, 9u, point));
	CHECK(points.isValid());
	CHECK(points.count() == 1u);
	points.applyTo(frame);
	CHECK(frame.pointShadowArrayParameters[1].x == Catch::Approx(1.0f));
	CHECK(frame.pointShadowArrayParameters[1].y == Catch::Approx(1.0f / 128.0f));
	CHECK(frame.pointShadowArrayParameters[1].w == Catch::Approx(9.0f));
	CHECK(frame.pointShadowViewProjections[1][0] == points.map(1u)->viewProjection(0u));
	CHECK(frame.shadowAtlas.w == Catch::Approx(float(PointShadowArrayColumns)));
	CHECK(frame.shadowQuality.z == Catch::Approx(float(PointShadowArrayRows)));
	CHECK(PointShadowArrayColumns == 6u);
	CHECK(PointShadowArrayRows == 4u);
	// Slot 0 is the top-left 3x2 block; slot 1 is the block to its right; slot 2 is below it.
	CHECK(pointShadowArrayAtlasTile(0u, 0u, 64).x == Catch::Approx(0.0f));
	CHECK(pointShadowArrayAtlasTile(0u, 0u, 64).y == Catch::Approx(0.0f));
	CHECK(pointShadowArrayAtlasTile(1u, 0u, 64).x == Catch::Approx(3.0f * 64.0f));
	CHECK(pointShadowArrayAtlasTile(2u, 0u, 64).y == Catch::Approx(2.0f * 64.0f));
	CHECK(pointShadowArrayAtlasTile(2u, 5u, 64).right() <= Catch::Approx(6.0f * 64.0f));
	CHECK(pointShadowArrayAtlasTile(2u, 5u, 64).bottom() <= Catch::Approx(4.0f * 64.0f));
	CHECK(pointShadowArrayAtlasTile(Lotte::Gfx::MaxPointShadowLights, 0u, 64).width
		== Catch::Approx(0.0f));
}

TEST_CASE("A cascade depth atlas packs the three cascades into tiles",
	"[shadow][atlas][cascades]")
{
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	CascadeShadowAtlas atlas = CascadeShadowAtlas::create(factory, 64, 3);
	REQUIRE(atlas.isValid());
	REQUIRE(atlas.target() != nullptr);
	CHECK(atlas.target()->width() == 192u);
	CHECK(atlas.target()->height() == 64u);
	CHECK(atlas.cascadeCount() == 3u);
	CHECK(atlas.columns() == 3u);
	CHECK(atlas.rows() == 1u);
	CHECK(atlas.depthImage() != 0u);
	CHECK(atlas.tile(0u).x == Catch::Approx(0.0f));
	CHECK(atlas.tile(1u).x == Catch::Approx(64.0f));
	CHECK(atlas.tile(2u).x == Catch::Approx(128.0f));
	CHECK(atlas.tile(3u).width == Catch::Approx(0.0f));
	CHECK(cascadeShadowAtlasTile(2u, 64).x == Catch::Approx(128.0f));
	CHECK(cascadeShadowAtlasTile(3u, 64).width == Catch::Approx(0.0f));
	CHECK_THROWS(CascadeShadowAtlas::create(factory, 0, 3));
	CHECK_THROWS(CascadeShadowAtlas::create(factory, 64, 0));
	CHECK_THROWS(CascadeShadowAtlas::create(factory, 64, 4));

	FrameUniforms frame;
	atlas.applyTo(frame);
	CHECK(frame.shadowAtlas.x == Catch::Approx(3.0f));
	CHECK(frame.shadowAtlas.y == Catch::Approx(1.0f));
	CHECK(frame.shadowAtlas.z == Catch::Approx(float(SpotShadowAtlasColumns)));
	CHECK(frame.shadowAtlas.w == Catch::Approx(float(PointShadowArrayColumns)));
}

TEST_CASE("Shadow quality tiers select resolution, bias and PCF grid",
	"[shadow][tiers][stability]")
{
	const ShadowTierSettings low = shadowTierSettings(ShadowQualityTier::Low);
	const ShadowTierSettings medium = shadowTierSettings(ShadowQualityTier::Medium);
	const ShadowTierSettings high = shadowTierSettings(ShadowQualityTier::High);
	CHECK(low.resolution < medium.resolution);
	CHECK(medium.resolution < high.resolution);
	CHECK(low.pcfGridSize == 2u);
	CHECK(medium.pcfGridSize == 3u);
	CHECK(high.pcfGridSize == 5u);
	CHECK(high.normalBias <= low.normalBias);
	CHECK(high.slopeBias <= low.slopeBias);

	DirectionalShadowMapDescription description;
	description.resolution = 4;
	description.radius = 10.0f;
	description.distance = 20.0f;
	description.nearPlane = 0.1f;
	description.farPlane = 40.0f;
	description.normalBias = 0.0f;
	description.slopeBias = 0.0f;
	DirectionalShadowMap map(description);
	// One occluded texel in a 4x4 map: the weighted 2x2 tier sees 3/4 lit, the 3x3 tier 8/9.
	map.setDepth(1u, 1u, 0.1f);
	const float bilinear = map.visibility(glm::fvec3(0.0f), 1.0f, ShadowQualityTier::Low);
	const float wide = map.visibility(glm::fvec3(0.0f), 1.0f, ShadowQualityTier::Medium);
	CHECK(bilinear == Catch::Approx(0.75f));
	CHECK(wide > bilinear);
	CHECK(wide == Catch::Approx(8.0f / 9.0f));
	map.setQualityTier(ShadowQualityTier::High);
	FrameUniforms frame;
	map.applyTo(frame);
	CHECK(frame.shadowQuality.x == Catch::Approx(5.0f));
	DirectionalShadowMapDescription tuned;
	applyShadowTier(tuned, ShadowQualityTier::Medium);
	CHECK(tuned.resolution == medium.resolution);
	CHECK(tuned.normalBias == Catch::Approx(medium.normalBias));
	CHECK(tuned.qualityTier == ShadowQualityTier::Medium);
}

TEST_CASE("Shadow frustum culling skips light volumes with no casters", "[shadow][culling]")
{
	Elv::Util::Aabb nearBox;
	nearBox.minimum = glm::vec3(-1.0f, -1.0f, -1.0f);
	nearBox.maximum = glm::vec3(1.0f, 1.0f, 1.0f);
	Elv::Util::Aabb farBox;
	farBox.minimum = glm::vec3(900.0f, 900.0f, 900.0f);
	farBox.maximum = glm::vec3(901.0f, 901.0f, 901.0f);
	const std::array<Elv::Util::Aabb, 2> bounds { nearBox, farBox };
	const std::array<Elv::Util::Aabb, 1> farOnly { farBox };

	DirectionalShadowMapDescription directional;
	directional.resolution = 8;
	directional.radius = 10.0f;
	directional.distance = 20.0f;
	directional.nearPlane = 0.1f;
	directional.farPlane = 40.0f;
	DirectionalShadowMap map(directional);
	CHECK(shadowFrustumIntersectsBounds(map.lightViewProjection(), bounds));
	CHECK_FALSE(shadowFrustumIntersectsBounds(map.lightViewProjection(), farOnly));
	CHECK_FALSE(shadowFrustumIntersectsBounds(map.lightViewProjection(), {}));

	SpotShadowMapDescription spotDescription;
	spotDescription.position = glm::vec3(0.0f, 5.0f, 0.0f);
	spotDescription.direction = glm::vec3(0.0f, -1.0f, 0.0f);
	spotDescription.outerConeCosine = 0.8f;
	spotDescription.farPlane = 20.0f;
	SpotShadowMap spot;
	CHECK_FALSE(spotShadowIntersectsBounds(spot, bounds));
	spot.configure(spotDescription);
	CHECK(spotShadowIntersectsBounds(spot, bounds));
	CHECK_FALSE(spotShadowIntersectsBounds(spot, farOnly));

	PointShadowMapDescription pointDescription;
	pointDescription.position = glm::vec3(0.0f);
	pointDescription.range = 20.0f;
	PointShadowMap point;
	CHECK(cullPointShadowFaces(point, bounds) == 0u);
	point.configure(pointDescription);
	Elv::Util::Aabb plusX;
	plusX.minimum = glm::vec3(5.0f, -0.1f, -0.1f);
	plusX.maximum = glm::vec3(5.2f, 0.1f, 0.1f);
	const std::array<Elv::Util::Aabb, 1> one { plusX };
	CHECK(cullPointShadowFaces(point, one) == 1u);
	Elv::Util::Aabb plusY = plusX;
	plusY.minimum = glm::vec3(-0.1f, 5.0f, -0.1f);
	plusY.maximum = glm::vec3(0.1f, 5.2f, 0.1f);
	const std::array<Elv::Util::Aabb, 1> up { plusY };
	CHECK(cullPointShadowFaces(point, up) == (1u << 2u));
	CHECK(cullPointShadowFaces(point, farOnly) == 0u);
}

TEST_CASE("Shadow filter modes write their shader parameters", "[shadow][filters]")
{
	DirectionalShadowMapDescription description;
	description.resolution = 8;
	description.radius = 10.0f;
	description.distance = 20.0f;
	description.filterMode = ShadowFilterMode::Pcss;
	DirectionalShadowMap map(description);
	CHECK(map.filterMode() == ShadowFilterMode::Pcss);
	PcssSettings pcss;
	pcss.lightSize = 0.03f;
	pcss.blockerSearchRadius = 0.04f;
	pcss.samples = 20u;
	pcss.maxPenumbra = 0.2f;
	map.setPcssSettings(pcss);
	FrameUniforms frame;
	map.applyTo(frame);
	CHECK(frame.shadowQuality.w == Catch::Approx(1.0f));
	CHECK(frame.shadowFilterParameters.x == Catch::Approx(pcss.lightSize));
	CHECK(frame.shadowFilterParameters.y == Catch::Approx(pcss.blockerSearchRadius));
	CHECK(frame.shadowFilterParameters.z == Catch::Approx(float(pcss.samples)));
	CHECK(frame.shadowFilterParameters.w == Catch::Approx(pcss.maxPenumbra));

	map.setFilterMode(ShadowFilterMode::Vsm);
	VsmSettings vsm;
	vsm.minVariance = 0.002f;
	vsm.lightBleedReduction = 0.4f;
	map.setVsmSettings(vsm);
	map.applyTo(frame);
	CHECK(frame.shadowQuality.w == Catch::Approx(2.0f));
	CHECK(frame.shadowFilterParameters.x == Catch::Approx(vsm.minVariance));
	CHECK(frame.shadowFilterParameters.y == Catch::Approx(vsm.lightBleedReduction));
	CHECK(frame.shadowFilterParameters.z == Catch::Approx(0.0f));
	map.setFilterMode(ShadowFilterMode::Pcf);
	map.applyTo(frame);
	CHECK(frame.shadowQuality.w == Catch::Approx(0.0f));
	CHECK(frame.shadowFilterParameters == glm::fvec4(0.0f));
}

TEST_CASE("Shadow stability measures coverage and edge flicker over time", "[shadow][stability]")
{
	constexpr std::uint32_t width = 8;
	constexpr std::uint32_t height = 4;
	const std::size_t pixelCount = width * height;
	std::vector<float> staticFrame(pixelCount, 0.8f);
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width / 2; ++x)
			staticFrame[std::size_t(y) * width + x] = 0.1f;
	}
	const std::vector<float> staticFrames[] { staticFrame, staticFrame, staticFrame };
	const std::vector<std::span<const float>> staticSpans {
		staticFrames[0], staticFrames[1], staticFrames[2]
	};
	const ShadowStabilityMetrics still =
		measureShadowStability(staticSpans, width, height);
	CHECK(still.frameCount == 3);
	CHECK(still.minCoverage == Catch::Approx(0.5));
	CHECK(still.maxCoverage == Catch::Approx(0.5));
	CHECK(still.meanCoverage == Catch::Approx(0.5));
	CHECK(still.edgeFlickerPixels == 0);
	CHECK(still.meanTemporalRange == Catch::Approx(0.0));

	// A boundary pixel that toggles between lit and shadowed while its neighbour is lit is a
	// flickering edge pixel; the total coverage changes with it.
	std::vector<float> frameA = staticFrame;
	std::vector<float> frameB = staticFrame;
	const std::size_t boundary = std::size_t(1) * width + (width / 2 - 1);
	frameA[boundary] = 0.1f;
	frameB[boundary] = 0.8f;
	const std::vector<float> flickerFrames[] { frameA, frameB, frameA, frameB };
	const std::vector<std::span<const float>> flickerSpans {
		flickerFrames[0], flickerFrames[1], flickerFrames[2], flickerFrames[3]
	};
	const ShadowStabilityMetrics flickering =
		measureShadowStability(flickerSpans, width, height);
	CHECK(flickering.edgeFlickerPixels >= 1);
	CHECK(flickering.edgeFlickerArea > 0.0);
	CHECK(flickering.maxCoverage > flickering.minCoverage);
	CHECK(flickering.meanTemporalRange > 0.0);

	// Unusable input is reported as zero rather than read past the frame.
	const std::vector<std::span<const float>> truncated { std::span<const float>(frameA.data(), 4) };
	CHECK(measureShadowStability(truncated, width, height).frameCount == 0);
}

TEST_CASE("ShadowPass::recordBatch packs multiple tiles into one render pass",
	"[shadow][batch]")
{
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = Lotte::Gfx::VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.build();
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("shadow.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("shadow.frag");
	const Pipeline pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
		ShaderBinary(fragment.stage, fragment.wordSpan()) },
		layout.attributes(), layout.stride());
	ShadowPass pass = ShadowPass::create(factory, pipeline);
	REQUIRE(pass.isValid());

	MeshData mesh(layout);
	mesh.openSubmesh();
	const float verts[3][3] { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
	const float nrm[3] { 0.0f, 0.0f, 1.0f };
	const float tan[4] { 1.0f, 0.0f, 0.0f, 1.0f };
	const float col[4] { 1.0f, 1.0f, 1.0f, 1.0f };
	const float uv[2] { 0.0f, 0.0f };
	for (int i = 0; i < 3; ++i) {
		const std::uint32_t v = mesh.pushVertex();
		mesh.setVertexChannel(v, VertexChannel::Position, verts[i]);
		mesh.setVertexChannel(v, VertexChannel::Normal, nrm);
		mesh.setVertexChannel(v, VertexChannel::Tangent, tan);
		mesh.setVertexChannel(v, VertexChannel::Colour0, col);
		mesh.setVertexChannel(v, VertexChannel::TexCoord0, uv);
		mesh.pushIndex(v);
	}
	mesh.closeSubmesh();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	REQUIRE_FALSE(ranges.empty());

	RenderTargetDescription desc;
	desc.width = 128;
	desc.height = 64;
	desc.colorFormat = Kld::TextureFormat::RGBA8U;
	desc.depth = true;
	desc.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	const RenderTarget target = RenderTarget::create(factory, desc);
	REQUIRE(target.isValid());

	ShadowPass::BatchDraw d0 {};
	d0.mesh = uploaded.view(mesh);
	d0.range = ranges.front();
	d0.cullMode = Kld::CullMode::Back;
	ShadowPass::BatchDraw d1 = d0;
	d1.cullMode = Kld::CullMode::NoCulling;
	const std::array<ShadowPass::BatchDraw, 2> draws { d0, d1 };
	const std::array<ShadowPass::BatchTile, 2> tiles { {
		{ PixelRect { 0.0f, 0.0f, 64.0f, 64.0f }, glm::mat4(1.0f), draws },
		{ PixelRect { 64.0f, 0.0f, 64.0f, 64.0f }, glm::mat4(2.0f), draws },
	} };

	const std::size_t before = writeOps(commands).size();
	RenderPassOptions opts;
	opts.clearColor = true;
	opts.clearDepth = true;
	pass.recordBatch(target, tiles, opts);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	std::size_t begins = 0, ends = 0, viewports = 0, scissors = 0, drawCalls = 0, rasters = 0;
	for (std::size_t i = before; i < ops.size(); ++i) {
		const Kld::GfxOp& op = ops[i];
		if (op.opcode == Kld::Opcode::BeginRenderPass) ++begins;
		if (op.opcode == Kld::Opcode::EndRenderPass) ++ends;
		if (op.opcode == Kld::Opcode::SetViewport) ++viewports;
		if (op.opcode == Kld::Opcode::SetScissor) ++scissors;
		if (op.opcode == Kld::Opcode::DrawIndexedTriangles) ++drawCalls;
		if (op.opcode == Kld::Opcode::SetRasterizerState) ++rasters;
	}
	CHECK(begins == 1u);
	CHECK(ends == 1u);
	// RenderTarget::beginPass emits one default viewport/scissor before the tile loops set theirs.
	CHECK(viewports >= 2u);
	CHECK(scissors >= 2u);
	CHECK(drawCalls == 4u);
	CHECK(rasters == 4u);
}

