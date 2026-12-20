/**
 * @file ShellTests.cpp
 * @brief Shell texturing: the CPU model (`Material/LteShell.hpp`) and the recorded `ShellPass`.
 *
 * The suite has no device, so the layer height/offset, the strand coverage, the AO, the LOD rule
 * and the PBR split are asserted through the CPU references, and the GPU half through the recorded
 * `GfxOp` batch - the way `[grading]` and `[postchain]` do it.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShellPass.hpp>
#include <Lotte/Material/LteShell.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <spirv_cross/spirv_hlsl.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gfx;
using namespace Lotte::Material;
using Lotte::CommandBuffer;

std::vector<Kld::GfxOp> writeOps(CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

std::vector<Kld::GfxOp> opsSince(CommandBuffer& commands, std::size_t start)
{
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	return std::vector<Kld::GfxOp>(all.begin() + static_cast<std::ptrdiff_t>(start), all.end());
}

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

const Kld::GfxOp* findOp(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == opcode) {
			return &op;
		}
	}
	return nullptr;
}

/// @brief A one-submesh quad with the three channels the shell shader reads.
MeshData shellQuad()
{
	MeshData mesh { VertexLayoutBuilder {}
						.with(VertexChannel::Position)
						.with(VertexChannel::Normal)
						.with(VertexChannel::TexCoord0)
						.build() };
	const float positions[4][3] { { -1.0f, -1.0f, 0.0f },
								  { 1.0f, -1.0f, 0.0f },
								  { 1.0f, 1.0f, 0.0f },
								  { -1.0f, 1.0f, 0.0f } };
	const float normal[3] { 0.0f, 0.0f, 1.0f };
	const float uvs[4][2] { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
	for (int vertex = 0; vertex < 4; ++vertex) {
		const std::uint32_t index = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Position, positions[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Normal, normal));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::TexCoord0, uvs[vertex]));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[6] { 0, 1, 2, 0, 2, 3 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

} // namespace

TEST_CASE("Shell layers rise from zero with the attenuation exponent", "[shell][material]")
{
	ShellSettings settings;
	settings.layers = 8;
	CHECK(shellLayerHeight(0, settings.layers, settings) == 0.0f);
	CHECK(shellLayerHeight(settings.layers - 1, settings.layers, settings)
		== Catch::Approx(1.0f));
	CHECK(shellLayerHeight(4, settings.layers, settings) == Catch::Approx(4.0f / 7.0f));
	for (std::uint32_t layer = 1; layer < settings.layers; ++layer) {
		CHECK(shellLayerHeight(layer, settings.layers, settings)
			> shellLayerHeight(layer - 1, settings.layers, settings));
	}
	// A larger attenuation exponent squares the normalised height and keeps the tip at 1.
	settings.heightAttenuation = 2.0f;
	const float t4 = 4.0f / 7.0f;
	CHECK(shellLayerHeight(4, settings.layers, settings) == Catch::Approx(t4 * t4));
	CHECK(shellLayerHeight(settings.layers - 1, settings.layers, settings)
		== Catch::Approx(1.0f));
	CHECK(shellLayerHeight(3, 1, settings) == 0.0f);

	// Layer 0 is the base mesh; the default settings reduce to the legacy surface helper.
	const glm::vec3 normal(0.0f, 1.0f, 0.0f);
	const glm::vec3 bend(1.0f, 0.0f, 0.0f);
	const ShellSettings flat;
	CHECK(shellLayerOffset(normal, bend, 0, flat.layers, flat) == glm::vec3(0.0f));
	CHECK(shellLayerOffset(normal, bend, flat.layers - 1, flat.layers, flat)
		== glm::vec3(0.0f, flat.thickness, 0.0f));
	for (std::uint32_t layer = 1; layer < flat.layers; ++layer) {
		CHECK(shellLayerOffset(normal, bend, layer, flat.layers, flat)
			== shellOffset(normal, layer, flat.layers, flat.thickness));
	}

	// Curvature displacement: zero at the root, along the direction at the tip, tip-only in between.
	ShellSettings bent = flat;
	bent.displacementStrength = 0.5f;
	CHECK(shellLayerOffset(normal, bend, 0, bent.layers, bent) == glm::vec3(0.0f));
	CHECK(shellLayerOffset(normal, bend, bent.layers - 1, bent.layers, bent)
		== glm::vec3(0.5f, 0.05f, 0.0f));
	bent.curvature = 2.0f;
	const glm::vec3 mid = shellLayerOffset(normal, bend, 4, bent.layers, bent);
	CHECK(mid.x == Catch::Approx(0.5f * t4 * t4));
	CHECK(mid.y == Catch::Approx(0.05f * t4));
}

TEST_CASE("Shell bent normals tilt towards the strand tip with height", "[shell][material]")
{
	const glm::vec3 normal(0.0f, 1.0f, 0.0f);
	const glm::vec3 bend(1.0f, 0.0f, 0.0f);
	ShellSettings settings;
	settings.layers = 8;
	// Strength 0 is the geometric normal at every layer.
	CHECK(shellBentNormal(normal, bend, 4, settings.layers, settings) == normal);
	settings.bentNormalStrength = 0.5f;
	// The base layer (height 0) and the degenerate cases keep the normal.
	CHECK(shellBentNormal(normal, bend, 0, settings.layers, settings) == normal);
	CHECK(shellBentNormal(normal, bend, 4, 1, settings) == normal);
	CHECK(shellBentNormal(normal, normal, 4, settings.layers, settings) == normal);
	// The tip tilts towards the displacement direction and stays unit length; an outer layer
	// tilts more than a middle one, and the normal component shrinks.
	const glm::vec3 tip = shellBentNormal(normal, bend, settings.layers - 1, settings.layers,
		settings);
	const glm::vec3 middle = shellBentNormal(normal, bend, 4, settings.layers, settings);
	CHECK(glm::length(tip) == Catch::Approx(1.0f));
	CHECK(tip.x > middle.x);
	CHECK(middle.x > 0.0f);
	CHECK(tip.y < 1.0f);
	CHECK(tip.y > 0.0f);
	// Only the component of the direction perpendicular to the normal tilts it.
	const glm::vec3 mixed(1.0f, 1.0f, 0.0f);
	const glm::vec3 along = shellBentNormal(normal, mixed, settings.layers - 1, settings.layers,
		settings);
	CHECK(along.x == Catch::Approx(tip.x));
	CHECK(along.y == Catch::Approx(tip.y));
	CHECK(along.z == Catch::Approx(0.0f));
}

TEST_CASE("Shell strand coverage is deterministic and radial", "[shell][material]")
{
	ShellSettings settings;
	settings.layers = 8;
	settings.density = 4.0f;
	const std::uint32_t layers = settings.layers;

	// Layer 0 is the base mesh: the strand mask never pokes holes in it.
	CHECK(shellStrandCoverage(glm::fvec2(0.3f, 0.7f), 0, layers, settings) == 1.0f);

	// The seed is the Euphemy cell hash of floor(uv * density) with the fixed shell seed.
	const glm::fvec2 uv(0.31f, 0.62f);
	const std::int32_t cellX = static_cast<std::int32_t>(std::floor(uv.x * settings.density));
	const std::int32_t cellY = static_cast<std::int32_t>(std::floor(uv.y * settings.density));
	CHECK(shellStrandSeed(uv, settings)
		== Euph::Util::Noise::cellRandom2D(cellX, cellY, kShellStrandSeed));
	CHECK(shellStrandSeed(glm::fvec2(0.32f, 0.63f), settings) == shellStrandSeed(uv, settings));
	CHECK(shellStrandSeed(glm::fvec2(0.56f, 0.62f), settings) != shellStrandSeed(uv, settings));

	// Layer 1: pick a cell whose strand still has a radius at this height; its centre is covered
	// and its corner is not (distance sqrt(2) > radius).
	const std::uint32_t layer = 1;
	const float height = shellLayerHeight(layer, layers, settings);
	bool sawStrand = false;
	for (std::int32_t cy = 0; cy < 4 && !sawStrand; ++cy) {
		for (std::int32_t cx = 0; cx < 4 && !sawStrand; ++cx) {
			const float rand01 = Euph::Util::Noise::cellRandom2D(cx, cy, kShellStrandSeed);
			const float strand =
				settings.noiseMin + (settings.noiseMax - settings.noiseMin) * rand01;
			const float radius = settings.strandThickness * (strand - height);
			if (!(radius > 0.0f)) {
				continue;
			}
			sawStrand = true;
			const glm::fvec2 centre((float(cx) + 0.5f) / settings.density,
									(float(cy) + 0.5f) / settings.density);
			const glm::fvec2 corner((float(cx) + 1e-4f) / settings.density,
									(float(cy) + 1e-4f) / settings.density);
			CHECK(shellStrandCoverage(centre, layer, layers, settings)
				== Catch::Approx(1.0f));
			CHECK(shellStrandCoverage(corner, layer, layers, settings)
				== Catch::Approx(0.0f));
		}
	}
	REQUIRE(sawStrand);

	// At the last layer h = 1, and with noiseMax <= 1 the radius is never positive.
	ShellSettings shortStrand = settings;
	shortStrand.noiseMax = 0.5f;
	CHECK(shellStrandCoverage(glm::fvec2(0.375f, 0.625f), layers - 1, layers, shortStrand)
		== 0.0f);
	// Coverage stays in [0, 1] throughout a cell sweep.
	for (int sample = 0; sample < 64; ++sample) {
		const float u = 0.01f + 0.04f * float(sample % 8);
		const float v = 0.01f + 0.04f * float(sample / 8);
		const float coverage = shellStrandCoverage(glm::fvec2(u, v), layer, layers, settings);
		CHECK(coverage >= 0.0f);
		CHECK(coverage <= 1.0f);
	}
	// No density, no cells: only the base layer is covered.
	ShellSettings zeroDensity = settings;
	zeroDensity.density = 0.0f;
	CHECK(shellStrandCoverage(glm::fvec2(0.3f, 0.7f), 1, layers, zeroDensity) == 0.0f);
	CHECK(shellStrandCoverage(glm::fvec2(0.3f, 0.7f), 0, layers, zeroDensity) == 1.0f);
	// A single-layer stack is all base.
	CHECK(shellStrandCoverage(glm::fvec2(0.3f, 0.7f), 0, 1, settings) == 1.0f);
	CHECK(shellStrandCoverage(glm::fvec2(0.3f, 0.7f), 1, 0, settings) == 0.0f);
}

TEST_CASE("Shell AO, LOD and shading follow the layer height", "[shell][material]")
{
	ShellSettings settings;
	settings.layers = 8;
	CHECK(shellAmbientOcclusion(0, settings.layers, settings) == Catch::Approx(0.0f));
	CHECK(shellAmbientOcclusion(settings.layers - 1, settings.layers, settings)
		== Catch::Approx(1.0f));
	CHECK(shellAmbientOcclusion(4, settings.layers, settings)
		== Catch::Approx((4.0f / 7.0f) * (4.0f / 7.0f)));
	settings.aoBias = 0.3f;
	CHECK(shellAmbientOcclusion(0, settings.layers, settings) == Catch::Approx(0.3f));
	CHECK(shellAmbientOcclusion(settings.layers - 1, settings.layers, settings)
		== Catch::Approx(1.0f));
	settings.aoBias = 2.0f;
	CHECK(shellAmbientOcclusion(0, settings.layers, settings) == 1.0f);

	// LOD: full count up to the distance, half beyond it, never below minLayers.
	ShellSettings lod;
	lod.layers = 8;
	lod.lodDistance = 25.0f;
	lod.minLayers = 2;
	CHECK(shellLayerCountForDistance(0.0f, lod) == 8u);
	CHECK(shellLayerCountForDistance(25.0f, lod) == 8u);
	CHECK(shellLayerCountForDistance(25.1f, lod) == 4u);
	lod.minLayers = 6;
	CHECK(shellLayerCountForDistance(100.0f, lod) == 6u);
	lod.layers = 2;
	lod.minLayers = 8; // a floor above the count clamps to the count
	CHECK(shellLayerCountForDistance(100.0f, lod) == 2u);

	// Shading: the AO scales only the ambient half of `shadePbr`.
	SurfaceInputs surface;
	surface.albedo = glm::vec3(0.8f, 0.6f, 0.4f);
	surface.geometricNormal = glm::vec3(0.0f, 1.0f, 0.0f);
	surface.viewDirection = glm::vec3(0.0f, 1.0f, 0.0f);
	LightSet lights;
	lights.directional.direction = glm::vec3(0.0f, 1.0f, 0.0f);
	lights.directional.colour = glm::vec3(1.0f);
	lights.ambient = glm::vec3(0.2f);
	const MaterialSample material;
	ShellSettings ao;
	ao.layers = 8;
	LightSet directOnly = lights;
	directOnly.ambient = glm::vec3(0.0f);
	const glm::vec3 direct = shadePbr(surface, directOnly, material);
	const glm::vec3 ambientOnly = surface.albedo * (1.0f - material.metallic) * lights.ambient;
	const glm::vec3 layer0 = shellShade(surface, lights, material, 0, ao.layers, ao);
	const glm::vec3 layer4 = shellShade(surface, lights, material, 4, ao.layers, ao);
	const glm::vec3 layerTip =
		shellShade(surface, lights, material, ao.layers - 1, ao.layers, ao);
	for (int channel = 0; channel < 3; ++channel) {
		CHECK(layer0[channel] == Catch::Approx(direct[channel]));
		CHECK(layer4[channel]
			== Catch::Approx(direct[channel] + ambientOnly[channel] * (4.0f / 7.0f) * (4.0f / 7.0f)));
		CHECK(layerTip[channel] == Catch::Approx(direct[channel] + ambientOnly[channel]));
	}
}

TEST_CASE("ShellPass records one instanced draw with Cull Off", "[shell][pass]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	ShellPass pass = ShellPass::create(factory, 16);
	REQUIRE(pass.isValid());
	CHECK(pass.maxLayers() == 16u);
	CHECK(pass.instanceStream() != 0);
	CHECK_THROWS(ShellPass::create(factory, 0));

	const MeshData mesh = shellQuad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	REQUIRE(ranges.size() == 1);

	RenderTargetDescription targetDescription;
	targetDescription.width = 64;
	targetDescription.height = 32;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);

	const FrameUniforms frame;
	ShellSettings settings;
	settings.layers = 8;
	const ShellDrawOptions options;
	// Warm up: the first record creates the white fallback texture and uploads the blocks.
	pass.record(target, frame, SurfaceConstants {}, uploaded.view(mesh), ranges.front(),
		settings, options);
	const std::size_t before = writeOps(commands).size();
	pass.record(target, frame, SurfaceConstants {}, uploaded.view(mesh), ranges.front(),
		settings, options);
	const std::vector<Kld::GfxOp> ops = opsSince(commands, before);

	// One instanced indexed draw for the whole stack, with Cull Off in the rasterizer state.
	REQUIRE(countOps(ops, Kld::Opcode::DrawIndexedTrianglesInstanced) == 1u);
	const Kld::GfxOp* draw = findOp(ops, Kld::Opcode::DrawIndexedTrianglesInstanced);
	REQUIRE(draw != nullptr);
	CHECK(draw->opt.opDrawIndexedTrianglesInstanced.instanceCount == 8u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 0u);
	const Kld::GfxOp* raster = findOp(ops, Kld::Opcode::SetRasterizerState);
	REQUIRE(raster != nullptr);
	CHECK(raster->opt.opSetRasterizerState.cullMode == Kld::CullMode::NoCulling);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 1u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 1u);

	// The mesh is bound at binding 0, the shell-index stream at binding 1 with divisor 1.
	std::vector<const Kld::GfxOp*> vertexStreams;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindVertexBuffer) {
			vertexStreams.push_back(&op);
		}
	}
	REQUIRE(vertexStreams.size() == 2u);
	CHECK(vertexStreams[0]->opt.opBindVertexBuffer.binding == 0u);
	CHECK(vertexStreams[0]->opt.opBindVertexBuffer.instanceDivisor == 0u);
	CHECK(vertexStreams[1]->opt.opBindVertexBuffer.binding == 1u);
	CHECK(vertexStreams[1]->opt.opBindVertexBuffer.buffer == pass.instanceStream());
	CHECK(vertexStreams[1]->opt.opBindVertexBuffer.stride == 4u);
	CHECK(vertexStreams[1]->opt.opBindVertexBuffer.instanceDivisor == 1u);
	// The base colour map falls back to a 1x1 white texture when the caller passes 0.
	const Kld::GfxOp* texture = findOp(ops, Kld::Opcode::BindTexture);
	REQUIRE(texture != nullptr);
	CHECK(texture->opt.opBindTexture.texture != Kld::HandleId(0));
	CHECK(texture->opt.opBindTexture.type == Kld::TextureBindingType::Texture2D);
}

TEST_CASE("ShellPass halves the instance count with LOD and clamps to its stream", "[shell][pass]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	ShellPass pass = ShellPass::create(factory, 16);
	const MeshData mesh = shellQuad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	RenderTargetDescription targetDescription;
	targetDescription.width = 32;
	targetDescription.height = 16;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);
	const FrameUniforms frame;
	ShellSettings settings;
	settings.layers = 8;
	ShellDrawOptions far;
	far.viewDistance = settings.lodDistance + 1.0f;
	// Warm-up (creates the white fallback texture outside the pass).
	pass.record(target, frame, SurfaceConstants {}, uploaded.view(mesh), ranges.front(),
		settings, far);

	const auto instanceCount = [&](const ShellSettings& each, const ShellDrawOptions& drawOptions) {
		const std::size_t before = writeOps(commands).size();
		pass.record(target, frame, SurfaceConstants {}, uploaded.view(mesh),
			ranges.front(), each, drawOptions);
		const std::vector<Kld::GfxOp> ops = opsSince(commands, before);
		const Kld::GfxOp* draw = findOp(ops, Kld::Opcode::DrawIndexedTrianglesInstanced);
		return draw != nullptr ? draw->opt.opDrawIndexedTrianglesInstanced.instanceCount : 0u;
	};
	CHECK(instanceCount(settings, far) == 4u);
	CHECK(instanceCount(settings, ShellDrawOptions {}) == 8u);
	ShellSettings many;
	many.layers = 64;
	CHECK(instanceCount(many, ShellDrawOptions {}) == 16u); // capped by the stream capacity

	// An invalid pass or target throws; an empty range records nothing.
	ShellPass empty;
	CHECK_FALSE(empty.isValid());
	CHECK_THROWS(empty.record(target, frame, SurfaceConstants {}, uploaded.view(mesh),
		ranges.front(), settings, ShellDrawOptions {}));
	RenderTarget invalidTarget;
	CHECK_THROWS(pass.record(invalidTarget, frame, SurfaceConstants {},
		uploaded.view(mesh), ranges.front(), settings, ShellDrawOptions {}));
	const std::size_t emptyBefore = writeOps(commands).size();
	MeshDrawRange emptyRange = ranges.front();
	emptyRange.indexCount = 0;
	pass.record(target, frame, SurfaceConstants {}, uploaded.view(mesh), emptyRange,
		settings, ShellDrawOptions {});
	CHECK(opsSince(commands, emptyBefore).empty());
}

TEST_CASE("The shell vertex stage names its inputs for the layout's locations", "[shell][shader]")
{
	// The Direct3D input layout matches on semantic name/index, while GL and Vulkan use the
	// location; the layout's fourth attribute is `VertexChannel::TexCoord3` (location 3), so the
	// cross-compiled HLSL has to call it TEXCOORD3 for the two to line up.
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("shell.vert");
	REQUIRE(vertex.stage == Kld::ShaderStage::Vertex);
	const std::vector<std::uint32_t> words(vertex.words, vertex.words + vertex.wordCount);
	spirv_cross::CompilerHLSL compiler(words);
	spirv_cross::CompilerGLSL::Options glslOptions;
	glslOptions.vulkan_semantics = false;
	spirv_cross::CompilerHLSL::Options hlslOptions;
	hlslOptions.shader_model = 50;
	compiler.set_common_options(glslOptions);
	compiler.set_hlsl_options(hlslOptions);
	const std::string hlsl = compiler.compile();
	INFO(hlsl);
	CHECK(hlsl.find("TEXCOORD3") != std::string::npos);
	CHECK(hlsl.find("POSITION") != std::string::npos);
	CHECK(hlsl.find("viewProjection") != std::string::npos);
}

TEST_CASE("ShellPass records a depth-only shadow draw with the same layer count", "[shell][shadow]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	ShellPass pass = ShellPass::create(factory, 16);
	const MeshData mesh = shellQuad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	REQUIRE(ranges.size() == 1);
	RenderTargetDescription targetDescription;
	targetDescription.width = 64;
	targetDescription.height = 64;
	const RenderTarget shadowTarget = RenderTarget::create(factory, targetDescription);
	const FrameUniforms frame;
	ShellSettings settings;
	settings.layers = 8;

	ShellPass invalid;
	CHECK_THROWS(invalid.recordShadow(shadowTarget, glm::mat4(1.0f), frame, uploaded.view(mesh),
		ranges.front(), settings));
	RenderTarget invalidTarget;
	CHECK_THROWS(pass.recordShadow(invalidTarget, glm::mat4(1.0f), frame, uploaded.view(mesh),
		ranges.front(), settings));
	const std::size_t emptyBefore = writeOps(commands).size();
	pass.recordShadow(shadowTarget, glm::mat4(1.0f), frame, MeshView {}, MeshDrawRange {},
		settings);
	CHECK(writeOps(commands).size() == emptyBefore);

	const std::size_t before = writeOps(commands).size();
	pass.recordShadow(shadowTarget, glm::mat4(1.0f), frame, uploaded.view(mesh), ranges.front(),
		settings);
	const std::vector<Kld::GfxOp> ops = opsSince(commands, before);
	REQUIRE(countOps(ops, Kld::Opcode::DrawIndexedTrianglesInstanced) == 1u);
	const Kld::GfxOp* draw = findOp(ops, Kld::Opcode::DrawIndexedTrianglesInstanced);
	REQUIRE(draw != nullptr);
	CHECK(draw->opt.opDrawIndexedTrianglesInstanced.instanceCount == 8u);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 0u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 0u);
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 1u);
	const Kld::GfxOp* raster = findOp(ops, Kld::Opcode::SetRasterizerState);
	REQUIRE(raster != nullptr);
	CHECK(raster->opt.opSetRasterizerState.cullMode == Kld::CullMode::NoCulling);
	bool streamBound = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindVertexBuffer && op.opt.opBindVertexBuffer.binding == 1u) {
			streamBound = op.opt.opBindVertexBuffer.buffer == pass.instanceStream()
				&& op.opt.opBindVertexBuffer.instanceDivisor == 1u;
		}
	}
	CHECK(streamBound);
}
