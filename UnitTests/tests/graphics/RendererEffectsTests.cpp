/**
 * @file RendererEffectsTests.cpp
 * @brief Renderer effect-pass tests: WBOIT, DOF, motion blur, GPU particles, skinned shadows and
 *        LOD selection.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteBokehDof.hpp>
#include <Lotte/GFX/LteDofPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteLod.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteMotionBlurPass.hpp>
#include <Lotte/GFX/LteOutlinePass.hpp>
#include <Lotte/GFX/LteParticles.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <Lotte/GFX/LteWboitPass.hpp>
#include <Lotte/Material/LteTransparency.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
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

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

VertexLayout skinnedShadowLayout()
{
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Joints0)
		.with(VertexChannel::Weights0)
		.build();
}

MeshData skinnedShadowTriangle()
{
	MeshData mesh { skinnedShadowLayout() };
	const float positions[3][3] { { -1.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, -1.0f },
		{ 0.0f, 0.0f, 1.0f } };
	const float joints[4] { 0.0f, 0.0f, 0.0f, 0.0f };
	const float weights[4] { 1.0f, 0.0f, 0.0f, 0.0f };
	for (const auto& point : positions) {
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

Pipeline skinnedShadowPipeline(const VertexLayout& layout)
{
	const auto& vertex = Lotte::Gfx::embeddedShader("shadow_skinned.vert");
	const auto& fragment = Lotte::Gfx::embeddedShader("shadow.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
		ShaderBinary(fragment.stage, fragment.wordSpan()) },
		layout.attributes(), layout.stride());
}

/// @brief One outline mask pipeline: a scene vertex stage plus the constant `outline.frag`.
Pipeline outlineMaskPipeline(const char* vertexName, const VertexLayout& layout)
{
	const auto& vertex = Lotte::Gfx::embeddedShader(vertexName);
	const auto& fragment = Lotte::Gfx::embeddedShader("outline.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
		ShaderBinary(fragment.stage, fragment.wordSpan()) },
		layout.attributes(), layout.stride());
}

/// @brief One WBOIT emit pipeline: `lambert.vert` plus one of the two emit fragment variants.
Pipeline wboitEmitPipeline(const char* fragmentName, const VertexLayout& layout)
{
	const auto& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
	const auto& fragment = Lotte::Gfx::embeddedShader(fragmentName);
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
		ShaderBinary(fragment.stage, fragment.wordSpan()) },
		layout.attributes(), layout.stride());
}

} // namespace

TEST_CASE("WBOIT accumulation is order independent and composites over the scene",
		  "[transparency][wboit]")
{
	Lotte::Material::WeightedBlendedBuffer first;
	Lotte::Material::WeightedBlendedBuffer second;
	Lotte::Material::accumulateWeightedBlended(first, glm::fvec3(1.0f, 0.0f, 0.0f), 0.5f, 2.0f);
	Lotte::Material::accumulateWeightedBlended(first, glm::fvec3(0.0f, 0.0f, 1.0f), 0.25f, 6.0f);
	Lotte::Material::accumulateWeightedBlended(second, glm::fvec3(0.0f, 0.0f, 1.0f), 0.25f, 6.0f);
	Lotte::Material::accumulateWeightedBlended(second, glm::fvec3(1.0f, 0.0f, 0.0f), 0.5f, 2.0f);
	const glm::fvec4 resolvedFirst = Lotte::Material::resolveWeightedBlended(first);
	const glm::fvec4 resolvedSecond = Lotte::Material::resolveWeightedBlended(second);
	CHECK(resolvedFirst.r == Catch::Approx(resolvedSecond.r));
	CHECK(resolvedFirst.g == Catch::Approx(resolvedSecond.g));
	CHECK(resolvedFirst.b == Catch::Approx(resolvedSecond.b));
	CHECK(resolvedFirst.a == Catch::Approx(resolvedSecond.a));
	const Lotte::Material::WeightedBlendedBuffer empty;
	const glm::vec3 background(0.2f, 0.3f, 0.4f);
	CHECK(Lotte::Material::compositeWeightedBlended(background, empty) == background);
	CHECK(Lotte::Material::resolveWeightedBlended(empty).w == Catch::Approx(0.0f));
	const glm::vec3 composited = Lotte::Material::compositeWeightedBlended(background, first);
	CHECK(composited.r > composited.b);
}

TEST_CASE("The WBOIT pass records three texture bindings and a resolve draw",
  "[transparency][wboit]")
{
	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::WboitPass::create(factory, 0, 16));
	Lotte::Gfx::WboitPass pass = Lotte::Gfx::WboitPass::create(factory, 16, 16);
	REQUIRE(pass.isValid());
	// One layer owns one target: RGBA16F (weighted colour, revealage in `a`) plus the R16F weight
	// sum - ten bytes per pixel, with no depth-moment attachment and no separate revealage target.
	const RenderTarget& layer = pass.accumulationTarget();
	CHECK(layer.isValid());
	CHECK(layer.colorAttachmentCount() == 2);
	CHECK(layer.description().colorFormat == Kld::TextureFormat::RGBA16F);
	REQUIRE(layer.description().extraColorFormats.size() == 1u);
	CHECK(layer.description().extraColorFormats[0] == Kld::TextureFormat::R16F);
	CHECK(layer.description().clearColor == glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f));
	CHECK(layer.description().extraClearColors[0] == glm::fvec4(0.0f));
	pass.record(1234);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 1u);
	Lotte::Gfx::WboitPass empty;
	CHECK_THROWS(empty.record(1));
}

TEST_CASE("The WBOIT emit stage writes both halves in one pass",
  "[transparency][wboit]")
{
	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::WboitPass pass = Lotte::Gfx::WboitPass::create(factory, 16, 16);
	REQUIRE(pass.isValid());
	// The layer target clears to "nothing accumulated" and "nothing in front".
	CHECK(pass.accumulationTarget().description().clearColor == glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f));

	const VertexLayout layout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
	// The emit stage refuses to record before its pipeline exists.
	CHECK_FALSE(pass.hasEmit());
	CHECK_THROWS(pass.recordEmit(Lotte::Gfx::FrameUniforms {}, {}));
	CHECK_THROWS(pass.setEmitPipeline(Pipeline()));
	pass.setEmitPipeline(wboitEmitPipeline("wboit_accumulate.frag", layout));
	CHECK(pass.hasEmit());

	// A clear alone opens and closes one pass.
	pass.recordClear();
	const std::vector<Kld::GfxOp> cleared = writeOps(commands);
	CHECK(countOps(cleared, Kld::Opcode::BeginRenderPass) == 1u);
	CHECK(countOps(cleared, Kld::Opcode::EndRenderPass) == 1u);
	CHECK(countOps(cleared, Kld::Opcode::DrawIndexedTriangles) == 0u);

	// One transparent triangle: one pass, one draw, one blend state for both halves.
	MeshView mesh;
	mesh.vertexBuffer = 1001;
	mesh.indexBuffer = 1002;
	mesh.layout = &layout.descriptor();
	mesh.vertexCount = 3;
	mesh.indexCount = 3;
	Lotte::Gfx::WboitEmitDraw draw;
	draw.mesh = mesh;
	draw.range = MeshDrawRange { 0, 3, 0, 1 };
	draw.surface.baseColour = glm::fvec4(1.0f, 0.0f, 0.0f, 0.5f);
	draw.cull = Kld::CullMode::Back;
	pass.setWeightRange(Lotte::Material::WboitWeightRange { 1.0f, 50.0f },
glm::fvec3(0.0f, 0.0f, -1.0f));
	pass.recordEmit(Lotte::Gfx::FrameUniforms {}, std::span<const Lotte::Gfx::WboitEmitDraw>(
		&draw, 1));
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 2u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::SetBlendState) == 1u);
	CHECK(countOps(ops, Kld::Opcode::SetDepthStencilState) == 1u);
	CHECK(countOps(ops, Kld::Opcode::SetRasterizerState) == 1u);
	CHECK(countOps(ops, Kld::Opcode::SetViewport) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 2u);
	// Four uniform buffers: frame (b0), surface (b1), emit info (b2), and object transform (b4).
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 4u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 1u);
	std::vector<Kld::OpSetBlendState> blends;
	std::vector<Kld::OpSetDepthStencilState> depths;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::SetBlendState) {
			blends.push_back(op.opt.opSetBlendState);
		}
		if (op.opcode == Kld::Opcode::SetDepthStencilState) {
			depths.push_back(op.opt.opSetDepthStencilState);
		}
	}
	REQUIRE(blends.size() == 1u);
	// Without a shared depth image the emit pass keeps depth testing off.
	REQUIRE(depths.size() == 1u);
	CHECK_FALSE(depths[0].depthTestEnabled);
	CHECK_FALSE(depths[0].depthWriteEnabled);
	// One state for both halves: the colour channels add (the weighted colour and the weight sum),
	// the alpha channel multiplies the fragment's coverage into the revealage product.
CHECK(blends[0].enabled);
CHECK(blends[0].srcColor == Kld::BlendFactor::One);
CHECK(blends[0].dstColor == Kld::BlendFactor::One);
CHECK(blends[0].srcAlpha == Kld::BlendFactor::Zero);
CHECK(blends[0].dstAlpha == Kld::BlendFactor::OneMinusSrcAlpha);

// The emit info block (48 bytes, slot 2) carries the layer info, the weight range and the view
// direction the weight is normalised over.
glm::fvec4 info[3] {};
bool foundInfo = false;
for (const Kld::GfxOp& op : ops) {
if (op.opcode == Kld::Opcode::CreateBufferObject
&& op.opt.opCreateBufferObject.size == 48u
&& op.opt.opCreateBufferObject.data != nullptr) {
const glm::fvec4* payload =
static_cast<const glm::fvec4*>(op.opt.opCreateBufferObject.data);
info[0] = payload[0];
info[1] = payload[1];
info[2] = payload[2];
foundInfo = true;
}
}
REQUIRE(foundInfo);
CHECK(info[0].x == Catch::Approx(1.0f));
CHECK(info[1].x == Catch::Approx(1.0f));
CHECK(info[1].y == Catch::Approx(50.0f));
CHECK(info[2].z == Catch::Approx(-1.0f));

// An empty frame still clears the layer target and records no draw.
pass.recordEmit(Lotte::Gfx::FrameUniforms {}, {});
const std::vector<Kld::GfxOp> emptyOps = writeOps(commands);
CHECK(countOps(emptyOps, Kld::Opcode::BeginRenderPass) == 3u);
CHECK(countOps(emptyOps, Kld::Opcode::DrawIndexedTriangles) == 1u);
}

TEST_CASE("The WBOIT emit stage tests against a shared scene depth", "[transparency][wboit]")
{
CommandBuffer commands;
Lotte::Gfx::ResourceFactory factory(commands);
const Kld::HandleId sharedDepth = 7777;
Lotte::Gfx::WboitPass pass =
Lotte::Gfx::WboitPass::create(factory, 16, 16, {}, 1, sharedDepth);
REQUIRE(pass.isValid());
// The depth is attached, not owned: the target enables it and keeps no image of its own.
CHECK(pass.accumulationTarget().description().depth);
CHECK(pass.accumulationTarget().description().externalDepth == sharedDepth);
CHECK(pass.accumulationTarget().depthImage().id() == 0);

const VertexLayout layout = VertexLayoutBuilder {}
.with(VertexChannel::Position)
.with(VertexChannel::Normal)
.with(VertexChannel::Tangent)
.with(VertexChannel::Colour0)
.with(VertexChannel::TexCoord0)
.with(VertexChannel::TexCoord1)
.build();
pass.setEmitPipeline(wboitEmitPipeline("wboit_accumulate.frag", layout));
pass.recordClear();
MeshView mesh;
mesh.vertexBuffer = 1001;
mesh.indexBuffer = 1002;
mesh.layout = &layout.descriptor();
mesh.vertexCount = 3;
mesh.indexCount = 3;
Lotte::Gfx::WboitEmitDraw draw;
draw.mesh = mesh;
draw.range = MeshDrawRange { 0, 3, 0, 1 };
draw.surface.baseColour = glm::fvec4(1.0f, 0.0f, 0.0f, 0.5f);
pass.recordEmit(Lotte::Gfx::FrameUniforms {},
std::span<const Lotte::Gfx::WboitEmitDraw>(&draw, 1));

const std::vector<Kld::GfxOp> ops = writeOps(commands);
std::vector<Kld::OpSetDepthStencilState> depths;
std::vector<const Kld::RenderPassDescriptor*> passes;
for (const Kld::GfxOp& op : ops) {
if (op.opcode == Kld::Opcode::SetDepthStencilState) {
depths.push_back(op.opt.opSetDepthStencilState);
}
if (op.opcode == Kld::Opcode::BeginRenderPass) {
passes.push_back(op.opt.opBeginRenderPass.descriptor);
}
}
REQUIRE(depths.size() == 1u);
CHECK(depths[0].depthTestEnabled);
CHECK_FALSE(depths[0].depthWriteEnabled);
CHECK(depths[0].depthCompare == Kld::CompareOp::LessOrEqual);
// The clear and the emit pass both load the shared depth - neither clears it.
REQUIRE(passes.size() == 2u);
for (const Kld::RenderPassDescriptor* descriptor : passes) {
REQUIRE(descriptor != nullptr);
CHECK(descriptor->depthStencilAttachment.enabled);
CHECK(descriptor->depthStencilAttachment.depthLoadOp == Kld::AttachmentLoadOp::Load);
}
}

TEST_CASE("Layered WBOIT records one pass per layer and a layered resolve",
  "[transparency][wboit]")
{
CommandBuffer commands;
Lotte::Gfx::ResourceFactory factory(commands);
CHECK_THROWS(Lotte::Gfx::WboitPass::create(factory, 16, 16, {}, 0));
CHECK_THROWS(Lotte::Gfx::WboitPass::create(factory, 16, 16, {},
Lotte::Material::kWboitMaxLayers + 1));
Lotte::Gfx::WboitPass pass = Lotte::Gfx::WboitPass::create(factory, 16, 16, {}, 2);
REQUIRE(pass.isValid());
CHECK(pass.layerCount() == 2u);
pass.setLayerSeed(7);
CHECK(pass.layerSeed() == 7u);
// A layered pass allocates the depth moment too: three attachments per layer (RGBA16F plus two
// R16F), and the layers are distinct targets.
CHECK(pass.accumulationTarget(0).colorAttachmentCount() == 3);
CHECK(pass.accumulationTarget(1).colorAttachmentCount() == 3);
CHECK(pass.accumulationTarget(0).description().extraColorFormats.size() == 2u);
CHECK(pass.accumulationTarget(0).description().extraColorFormats[1] == Kld::TextureFormat::R16F);
CHECK(pass.accumulationTarget(0).colorImage(0).id()
!= pass.accumulationTarget(1).colorImage(0).id());
CHECK(pass.accumulationTarget(0).colorImage(1).id()
!= pass.accumulationTarget(1).colorImage(1).id());
CHECK(pass.accumulationTarget(0).colorImage(2).id()
!= pass.accumulationTarget(1).colorImage(2).id());

const VertexLayout layout = VertexLayoutBuilder {}
.with(VertexChannel::Position)
.with(VertexChannel::Normal)
.with(VertexChannel::Tangent)
.with(VertexChannel::Colour0)
.with(VertexChannel::TexCoord0)
.with(VertexChannel::TexCoord1)
.build();
pass.setEmitPipeline(wboitEmitPipeline("wboit_accumulate_layered.frag", layout));

// A clear opens one pass per layer.
pass.recordClear();
const std::vector<Kld::GfxOp> cleared = writeOps(commands);
CHECK(countOps(cleared, Kld::Opcode::BeginRenderPass) == 2u);

MeshView mesh;
mesh.vertexBuffer = 1001;
mesh.indexBuffer = 1002;
mesh.layout = &layout.descriptor();
mesh.vertexCount = 3;
mesh.indexCount = 3;
Lotte::Gfx::WboitEmitDraw draw;
draw.mesh = mesh;
draw.range = MeshDrawRange { 0, 3, 0, 1 };
draw.surface.baseColour = glm::fvec4(1.0f, 0.0f, 0.0f, 0.5f);
pass.recordEmit(Lotte::Gfx::FrameUniforms {},
std::span<const Lotte::Gfx::WboitEmitDraw>(&draw, 1));
const std::vector<Kld::GfxOp> ops = writeOps(commands);
// Two more passes: one emit pass per layer.
CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 4u);
CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 4u);
CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 2u);
CHECK(countOps(ops, Kld::Opcode::SetBlendState) == 2u);
CHECK(countOps(ops, Kld::Opcode::SetDepthStencilState) == 2u);
CHECK(countOps(ops, Kld::Opcode::BindSampler) == 2u);
CHECK(countOps(ops, Kld::Opcode::BindTexture) == 4u);
CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 8u);
CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 2u);

// One emit info block per layer carries (layerCount, currentLayer, seed) on slot 2.
std::vector<glm::fvec4> infos;
for (const Kld::GfxOp& op : ops) {
if (op.opcode != Kld::Opcode::BindUniformBuffer || op.opt.opBindUniformBuffer.slot != 2)
continue;
const Kld::HandleId buffer = op.opt.opBindUniformBuffer.buffer;
for (const Kld::GfxOp& create : ops) {
if (create.opcode == Kld::Opcode::CreateBufferObject
&& create.opt.opCreateBufferObject.id == buffer
&& create.opt.opCreateBufferObject.size == 48u
&& create.opt.opCreateBufferObject.data != nullptr) {
infos.push_back(*static_cast<const glm::fvec4*>(
create.opt.opCreateBufferObject.data));
}
}
}
REQUIRE(infos.size() == 2u);
// One pass per layer; the first is layer 0 and the second layer 1.
for (std::size_t index = 0; index < infos.size(); ++index) {
CHECK(infos[index].x == Catch::Approx(2.0f));
CHECK(infos[index].y == Catch::Approx(float(index)));
CHECK(infos[index].z == Catch::Approx(7.0f));
}

// The layered resolve binds the background plus three textures per layer.
const std::size_t beforeTextures = countOps(ops, Kld::Opcode::BindTexture);
const std::size_t beforeSamplers = countOps(ops, Kld::Opcode::BindSampler);
const std::size_t beforeUniforms = countOps(ops, Kld::Opcode::BindUniformBuffer);
const std::size_t beforeDispatch = countOps(ops, Kld::Opcode::DispatchCompute);
const std::size_t beforeBarrier = countOps(ops, Kld::Opcode::ImageBarrier);
pass.record(4321);
const std::vector<Kld::GfxOp> resolved = writeOps(commands);
CHECK(countOps(resolved, Kld::Opcode::BindTexture) - beforeTextures
== 1u + 3u * Lotte::Material::kWboitMaxLayers);
CHECK(countOps(resolved, Kld::Opcode::BindSampler) == beforeSamplers + 1u);
CHECK(countOps(resolved, Kld::Opcode::BindUniformBuffer) == beforeUniforms + 1u);
CHECK(countOps(resolved, Kld::Opcode::DispatchCompute) - beforeDispatch == 1u);
CHECK(countOps(resolved, Kld::Opcode::ImageBarrier) - beforeBarrier == 1u);
CHECK(countOps(resolved, Kld::Opcode::BindStorageImage) == 1u);
}

TEST_CASE("The moment tier records two additive passes and a moment resolve",
  "[transparency][moment]")
{
	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	// The moment tier has no layers: asking for them is refused.
	CHECK_THROWS(Lotte::Gfx::WboitPass::create(factory, 16, 16, {}, 2, 0,
Lotte::Gfx::WboitTier::Moment));
	Lotte::Gfx::WboitPass pass = Lotte::Gfx::WboitPass::create(factory, 16, 16, {}, 1, 0,
Lotte::Gfx::WboitTier::Moment);
	REQUIRE(pass.isValid());
	CHECK(pass.tier() == Lotte::Gfx::WboitTier::Moment);
	// Two targets, 128 bits per pixel: the moments (RGBA16F) and the colour accumulation
	// (RGBA16F: rgb plus the weight sum) - no layer attachments and no revealage target.
	CHECK(pass.layerCount() == 1u);
	CHECK(pass.momentTarget().isValid());
	CHECK(pass.momentTarget().description().colorFormat == Kld::TextureFormat::RGBA16F);
	CHECK(pass.momentTarget().colorAttachmentCount() == 1);
	CHECK(pass.accumulationTarget().isValid());
	CHECK(pass.accumulationTarget().colorAttachmentCount() == 1);
	CHECK(pass.accumulationTarget().description().clearColor == glm::fvec4(0.0f));

	const VertexLayout layout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
	// The weighted emit entry point does not belong to this tier, and nothing records before the
	// two moment pipelines exist.
	CHECK_FALSE(pass.hasEmit());
	CHECK_THROWS(pass.recordEmit(Lotte::Gfx::FrameUniforms {}, {}));
	CHECK_THROWS(pass.setEmitPipeline(wboitEmitPipeline("wboit_accumulate.frag", layout)));
	CHECK_THROWS(pass.setMomentPipelines(Pipeline(),
		wboitEmitPipeline("moment_composite.frag", layout)));
	pass.setMomentPipelines(wboitEmitPipeline("moment_emit.frag", layout),
wboitEmitPipeline("moment_composite.frag", layout));
	CHECK(pass.hasEmit());

	// A clear opens one pass per target.
	pass.recordClear();
	const std::vector<Kld::GfxOp> cleared = writeOps(commands);
	CHECK(countOps(cleared, Kld::Opcode::BeginRenderPass) == 2u);
	CHECK(countOps(cleared, Kld::Opcode::DrawIndexedTriangles) == 0u);

	MeshView mesh;
	mesh.vertexBuffer = 1001;
	mesh.indexBuffer = 1002;
	mesh.layout = &layout.descriptor();
	mesh.vertexCount = 3;
	mesh.indexCount = 3;
	Lotte::Gfx::WboitEmitDraw draw;
	draw.mesh = mesh;
	draw.range = MeshDrawRange { 0, 3, 0, 1 };
	draw.surface.baseColour = glm::fvec4(1.0f, 0.0f, 0.0f, 0.5f);
	pass.setWeightRange(Lotte::Material::WboitWeightRange { 0.5f, 50.0f },
glm::fvec3(0.0f, 0.0f, -1.0f));
	pass.recordEmit(Lotte::Gfx::FrameUniforms {}, std::span<const Lotte::Gfx::WboitEmitDraw>(
		&draw, 1));
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	// Two more passes - the moments, then the composite - each one draw, all channels additive.
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 4u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 4u);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 2u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 2u);
	std::vector<Kld::OpSetBlendState> blends;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::SetBlendState) {
			blends.push_back(op.opt.opSetBlendState);
		}
	}
	REQUIRE(blends.size() == 2u);
	for (const Kld::OpSetBlendState& blend : blends) {
		CHECK(blend.srcColor == Kld::BlendFactor::One);
		CHECK(blend.dstColor == Kld::BlendFactor::One);
		CHECK(blend.srcAlpha == Kld::BlendFactor::One);
		CHECK(blend.dstAlpha == Kld::BlendFactor::One);
	}
	// The composite pass samples the moment target the first pass wrote, at texture slot 2.
	bool compositeSamplesMoments = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindTexture && op.opt.opBindTexture.slot == 2
			&& op.opt.opBindTexture.texture == pass.momentTarget().colorImage().id()) {
			compositeSamplesMoments = true;
		}
	}
	CHECK(compositeSamplesMoments);

	// The resolve binds the background, the accumulation and the moments, and dispatches once.
	const std::size_t beforeTextures = countOps(ops, Kld::Opcode::BindTexture);
	const std::size_t beforeDispatch = countOps(ops, Kld::Opcode::DispatchCompute);
	pass.record(4321);
	const std::vector<Kld::GfxOp> resolved = writeOps(commands);
	CHECK(countOps(resolved, Kld::Opcode::BindTexture) - beforeTextures == 3u);
	CHECK(countOps(resolved, Kld::Opcode::DispatchCompute) - beforeDispatch == 1u);
	CHECK(countOps(resolved, Kld::Opcode::BindStorageImage) == 1u);
}

TEST_CASE("The outline pass records the mask and composites over the scene", "[outline][pass]")
{
	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::OutlinePass::create(factory, 0, 16));
	const Kld::HandleId sharedDepth = 8888;
	Lotte::Gfx::OutlinePass pass =
		Lotte::Gfx::OutlinePass::create(factory, 16, 16, {}, sharedDepth);
	REQUIRE(pass.isValid());
	CHECK(pass.maskTarget().description().colorFormat == Kld::TextureFormat::RGBA8U);
	CHECK(pass.maskTarget().description().depth);
	CHECK(pass.maskTarget().description().externalDepth == sharedDepth);
	CHECK(pass.maskTarget().depthImage().id() == 0);
	CHECK(pass.resultTarget().description().colorFormat == Kld::TextureFormat::RGBA16F);
	CHECK_FALSE(pass.hasMaskPipelines());
	CHECK_THROWS(pass.recordMask(Lotte::Gfx::FrameUniforms {}, {}));

	const VertexLayout layout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
	CHECK_THROWS(pass.setMaskPipelines(Pipeline(),
		outlineMaskPipeline("lambert_instanced.vert", layout)));
	pass.setMaskPipelines(outlineMaskPipeline("lambert.vert", layout),
		outlineMaskPipeline("lambert_instanced.vert", layout));
	CHECK(pass.hasMaskPipelines());

	MeshView mesh;
	mesh.vertexBuffer = 1001;
	mesh.indexBuffer = 1002;
	mesh.layout = &layout.descriptor();
	mesh.vertexCount = 3;
	mesh.indexCount = 3;
	Lotte::Gfx::OutlineDraw draw;
	draw.mesh = mesh;
	draw.range = MeshDrawRange { 0, 3, 0, 1 };

	// An empty selection still clears the mask without a draw.
	pass.recordMask(Lotte::Gfx::FrameUniforms {}, {});
	const std::vector<Kld::GfxOp> cleared = writeOps(commands);
	CHECK(countOps(cleared, Kld::Opcode::BeginRenderPass) == 1u);
	CHECK(countOps(cleared, Kld::Opcode::DrawIndexedTriangles) == 0u);
	CHECK(countOps(cleared, Kld::Opcode::DrawIndexedTrianglesInstanced) == 0u);

	// One world-space selection: depth test against the shared depth, no depth write, one draw.
	pass.recordMask(Lotte::Gfx::FrameUniforms {},
		std::span<const Lotte::Gfx::OutlineDraw>(&draw, 1));
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	std::vector<Kld::OpSetDepthStencilState> depths;
	std::vector<Kld::OpSetBlendState> blends;
	const Kld::GfxOp* begin = nullptr;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::SetDepthStencilState) {
			depths.push_back(op.opt.opSetDepthStencilState);
		}
		if (op.opcode == Kld::Opcode::SetBlendState) {
			blends.push_back(op.opt.opSetBlendState);
		}
		if (op.opcode == Kld::Opcode::BeginRenderPass) {
			begin = &op;
		}
	}
	// Two calls so far: the empty clear and the world-space selection record one state each.
	REQUIRE(depths.size() == 2u);
	for (const Kld::OpSetDepthStencilState& depth : depths) {
		CHECK(depth.depthTestEnabled);
		CHECK_FALSE(depth.depthWriteEnabled);
		CHECK(depth.depthCompare == Kld::CompareOp::LessOrEqual);
	}
	REQUIRE(blends.size() == 2u);
	for (const Kld::OpSetBlendState& blend : blends) {
		CHECK_FALSE(blend.enabled);
	}
	REQUIRE(begin != nullptr);
	REQUIRE(begin->opt.opBeginRenderPass.descriptor != nullptr);
	const Kld::RenderPassDescriptor* maskPass = begin->opt.opBeginRenderPass.descriptor;
	CHECK(maskPass->depthStencilAttachment.enabled);
	CHECK(maskPass->depthStencilAttachment.depthLoadOp == Kld::AttachmentLoadOp::Load);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTrianglesInstanced) == 0u);

	// Instanced selection: slot 1 storage binding and one instanced draw.
	std::array<Lotte::Gfx::InstanceRecord, 2> records {};
	records[0].model = glm::mat4(1.0f);
	records[1].model = glm::mat4(1.0f);
	Lotte::Gfx::InstanceBuffer instances = Lotte::Gfx::InstanceBuffer::create(factory, records);
	REQUIRE(instances.isValid());
	Lotte::Gfx::OutlineDraw instanced = draw;
	instanced.range.instanceCount = 2;
	instanced.instances = &instances;
	const std::size_t beforeInstanced = writeOps(commands).size();
	pass.recordMask(Lotte::Gfx::FrameUniforms {},
		std::span<const Lotte::Gfx::OutlineDraw>(&instanced, 1));
	const std::vector<Kld::GfxOp> instancedOps = writeOps(commands);
	std::size_t storage = instancedOps.size();
	std::size_t instancedDraw = instancedOps.size();
	for (std::size_t index = beforeInstanced; index < instancedOps.size(); ++index) {
		if (instancedOps[index].opcode == Kld::Opcode::BindStorageBuffer) {
			storage = index;
		}
		if (instancedOps[index].opcode == Kld::Opcode::DrawIndexedTrianglesInstanced) {
			instancedDraw = index;
		}
	}
	REQUIRE(storage < instancedOps.size());
	REQUIRE(instancedDraw < instancedOps.size());
	const Kld::OpBindStorageBuffer& binding = instancedOps[storage].opt.opBindStorageBuffer;
	CHECK(binding.slot == 1u);
	CHECK(binding.buffer == instances.handle());
	CHECK(binding.size == instances.byteSize());
	CHECK(binding.access == Kld::StorageAccess::ReadOnly);
	CHECK(instancedOps[instancedDraw].opt.opDrawIndexedTrianglesInstanced.instanceCount == 2u);

	// Range validation: too many instances and a multi-instance world draw are refused.
	Lotte::Gfx::OutlineDraw tooMany = instanced;
	tooMany.range.instanceCount = 3;
	CHECK_THROWS(pass.recordMask(Lotte::Gfx::FrameUniforms {},
		std::span<const Lotte::Gfx::OutlineDraw>(&tooMany, 1)));
	Lotte::Gfx::OutlineDraw multiWorld = draw;
	multiWorld.range.instanceCount = 2;
	CHECK_THROWS(pass.recordMask(Lotte::Gfx::FrameUniforms {},
		std::span<const Lotte::Gfx::OutlineDraw>(&multiWorld, 1)));

	// Composite: two textures, one sampler, one 32-byte uniform block and one storage image.
	const std::size_t beforeComposite = writeOps(commands).size();
	Lotte::Gfx::OutlineSettings settings;
	settings.colour = glm::vec3(0.25f, 0.5f, 0.75f);
	settings.opacity = 0.5f;
	settings.thickness = 0u; // clamped to 1
	pass.record(4321, settings);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> composite(
		all.begin() + static_cast<std::ptrdiff_t>(beforeComposite), all.end());
	CHECK(countOps(composite, Kld::Opcode::BindComputePipeline) == 1u);
	CHECK(countOps(composite, Kld::Opcode::BindTexture) == 2u);
	CHECK(countOps(composite, Kld::Opcode::BindSampler) == 1u);
	CHECK(countOps(composite, Kld::Opcode::BindUniformBuffer) == 1u);
	CHECK(countOps(composite, Kld::Opcode::BindStorageImage) == 1u);
	CHECK(countOps(composite, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(composite, Kld::Opcode::ImageBarrier) == 1u);
	bool sawUniform = false;
	for (const Kld::GfxOp& op : composite) {
		if (op.opcode != Kld::Opcode::BindUniformBuffer
			|| op.opt.opBindUniformBuffer.size != 32u) {
			continue;
		}
		const Kld::HandleId bufferId = op.opt.opBindUniformBuffer.buffer;
		for (const Kld::GfxOp& create : all) {
			if (create.opcode != Kld::Opcode::CreateBufferObject
				|| create.opt.opCreateBufferObject.id != bufferId
				|| create.opt.opCreateBufferObject.size != 32u
				|| create.opt.opCreateBufferObject.data == nullptr) {
				continue;
			}
			const float* data = static_cast<const float*>(create.opt.opCreateBufferObject.data);
			CHECK(data[3] == Catch::Approx(1.0f));
			CHECK(data[4] == Catch::Approx(0.25f));
			CHECK(data[5] == Catch::Approx(0.5f));
			CHECK(data[6] == Catch::Approx(0.75f));
			CHECK(data[7] == Catch::Approx(0.5f));
			sawUniform = true;
		}
	}
	CHECK(sawUniform);

	Lotte::Gfx::OutlinePass empty;
	CHECK_THROWS(empty.record(1));
	CHECK_THROWS(empty.recordMask(Lotte::Gfx::FrameUniforms {}, {}));
	CHECK_THROWS(empty.setMaskPipelines(outlineMaskPipeline("lambert.vert", layout)));
}

TEST_CASE("DOF is an identity at focus and blurs outside it", "[postchain][dof]")
{
	const std::uint32_t width = 9;
	const std::uint32_t height = 9;
	std::vector<glm::fvec3> colour(width * height, glm::fvec3(0.0f));
	std::vector<float> depth(width * height, 10.0f);
	colour[std::size_t(4) * width + 4] = glm::fvec3(1.0f);
	DofSettings focus;
	focus.focusDistance = 10.0f;
	focus.maxSamples = 16;
	const glm::fvec3 sharp = dofPixel(colour, depth, width, height, 4, 4, focus);
	CHECK(sharp.x == Catch::Approx(1.0f));
	DofSettings defocused = focus;
	defocused.focusDistance = 0.1f;
	defocused.aperture = 0.05f;
	defocused.focalLength = 0.05f;
	defocused.maxCircleOfConfusion = 8.0f;
	const glm::fvec3 blurred = dofPixel(colour, depth, width, height, 4, 4, defocused);
	CHECK(blurred.x < sharp.x);
	CHECK(blurred.x > 0.0f);
	CHECK(dofPixel({}, {}, width, height, 4, 4, focus) == glm::fvec3(0.0f));

	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(DofPass::create(factory, 0, 16));
	DofPass pass = DofPass::create(factory, 16, 16, defocused);
	REQUIRE(pass.isValid());
	pass.record(10, 11);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 2u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 1u);
	CHECK_THROWS(DofPass().record(1, 2));
}

TEST_CASE("Motion blur is an identity for zero velocity and blurs along a vector",
		  "[postchain][motionblur]")
{
	const std::uint32_t width = 9;
	const std::uint32_t height = 9;
	std::vector<glm::fvec3> colour(width * height, glm::fvec3(0.25f));
	std::vector<glm::fvec2> velocity(width * height, glm::fvec2(0.0f));
	MotionBlurSettings settings;
	settings.samples = 5;
	settings.scale = 1.0f;
	CHECK(motionBlurPixel(colour, velocity, width, height, 4, 4, settings).x
		== Catch::Approx(0.25f));
	colour[std::size_t(4) * width + 4] = glm::fvec3(1.0f);
	CHECK(motionBlurPixel(colour, velocity, width, height, 4, 4, settings).x
		== Catch::Approx(1.0f));
	velocity[std::size_t(4) * width + 4] = glm::fvec2(0.2f, 0.0f);
	const glm::fvec3 blurred = motionBlurPixel(colour, velocity, width, height, 4, 4, settings);
	CHECK(blurred.x < 1.0f);
	CHECK(blurred.x > 0.25f);
	CHECK(motionBlurPixel({}, {}, width, height, 4, 4, settings) == glm::fvec3(0.0f));

	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(MotionBlurPass::create(factory, 16, 0));
	MotionBlurPass pass = MotionBlurPass::create(factory, 16, 16, settings);
	REQUIRE(pass.isValid());
	pass.record(20, 21);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 2u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 1u);
	CHECK_THROWS(MotionBlurPass().record(1, 2));

	// The internal velocity producer: a static camera reprojects to zero, a far-plane depth to
	// zero, and a previous camera to the right leaves the point moved right in screen space.
	const glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const glm::mat4 current = projection * glm::lookAt(glm::vec3(0.0f, 0.0f, 3.0f),
		glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 inverse = glm::inverse(current);
	const glm::vec4 clip = current * glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f);
	const glm::fvec2 uv = glm::fvec2(clip.x, clip.y) / clip.w * 0.5f + 0.5f;
	const float depth = clip.z / clip.w;
	CHECK(depth > 0.0f);
	CHECK(depth < 1.0f);
	CHECK(glm::length(screenVelocity(depth, inverse, current, uv)) < 1e-4f);
	CHECK(glm::length(screenVelocity(1.0f, inverse, current, uv)) < 1e-6f);
	// The previous camera sits half a unit to the right and still looks along -z, so the same
	// world point projects left of centre in the previous frame and the velocity points right.
	const glm::mat4 moved = projection * glm::lookAt(glm::vec3(0.5f, 0.0f, 3.0f),
		glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::fvec2 shifted = screenVelocity(depth, inverse, moved, uv);
	CHECK(shifted.x > 1e-4f);
	CHECK(std::abs(shifted.y) < 1e-4f);

	CommandBuffer velocityCommands;
	Lotte::Gfx::ResourceFactory velocityFactory(velocityCommands);
	CHECK_THROWS(VelocityPass::create(velocityFactory, 0, 16));
	VelocityPass velocityPass = VelocityPass::create(velocityFactory, 16, 16);
	REQUIRE(velocityPass.isValid());
	velocityPass.record(30, current, moved);
	const std::vector<Kld::GfxOp> velocityOps = writeOps(velocityCommands);
	CHECK(countOps(velocityOps, Kld::Opcode::BindTexture) == 1u);
	CHECK(countOps(velocityOps, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(velocityOps, Kld::Opcode::BindStorageImage) == 1u);
	CHECK_THROWS(VelocityPass().record(1, current, moved));
}

TEST_CASE("Particles integrate, expire, recycle and record a compute plus indirect draw",
		  "[particles]")
{
	ParticlePool pool = makeParticlePool(2);
	Particle first;
	first.position = glm::vec3(0.0f, 2.0f, 0.0f);
	first.velocity = glm::vec3(1.0f, 0.0f, 0.0f);
	first.lifetime = 1.0f;
	REQUIRE(spawnParticle(pool, first));
	Particle second = first;
	second.position.x = 10.0f;
	REQUIRE(spawnParticle(pool, second));
	Particle third = first;
	third.position.x = 20.0f;
	REQUIRE(spawnParticle(pool, third));
	REQUIRE(pool.particles.size() == 2u);
	CHECK(pool.particles[0].position.x == Catch::Approx(20.0f));

	ParticleSettings settings;
	settings.gravity = glm::vec3(0.0f, -10.0f, 0.0f);
	settings.drag = 0.0f;
	CHECK(updateParticles(pool, 0.1f, settings) == 2u);
	CHECK(pool.particles[0].age == Catch::Approx(0.1f));
	CHECK(pool.particles[0].position.y < 2.0f);
	CHECK(updateParticles(pool, 1.5f, settings) == 0u);
	CHECK_FALSE(pool.particles[0].alive);

	const std::array<glm::fvec4, 4> packed = packParticle(first);
	CHECK(glm::vec3(packed[0]) == first.position);
	CHECK(packed[2].w == Catch::Approx(first.size));
	CHECK(softParticleFade(1.0f, 0.5f, 1.0f) == Catch::Approx(0.5f));
	CHECK(softParticleFade(0.5f, 1.0f, 1.0f) == Catch::Approx(0.0f));
	CHECK(softParticleFade(1.0f, 0.5f, 0.0f) == Catch::Approx(1.0f));

	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(ParticlesPass::create(factory, 0));
	ParticlesPass pass = ParticlesPass::create(factory, 128);
	REQUIRE(pass.isValid());
	pass.recordCompute(commands, 1.0f / 60.0f, settings);
	const std::vector<Kld::GfxOp> computeOps = writeOps(commands);
	CHECK(countOps(computeOps, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(computeOps, Kld::Opcode::BindComputePipeline) == 1u);
	pass.recordDraw(commands, 42, glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f), 1.0f);
	const std::vector<Kld::GfxOp> drawOps = writeOps(commands);
	CHECK(countOps(drawOps, Kld::Opcode::DrawIndexedIndirect) == 1u);
	CHECK(countOps(drawOps, Kld::Opcode::BindPipeline) == 1u);
}

TEST_CASE("A skinned shadow pass updates and binds the joint palette", "[shadow][skinned]")
{
	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	const VertexLayout layout = skinnedShadowLayout();
	const MeshData mesh = skinnedShadowTriangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	RenderTargetDescription targetDescription;
	targetDescription.width = 16;
	targetDescription.height = 16;
	targetDescription.depth = true;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);
	REQUIRE(target.isValid());

	ShadowPass pass = ShadowPass::create(factory, skinnedShadowPipeline(layout), true);
	UploadedSkinPalette palette(1);
	palette.recordCreate(commands);
	REQUIRE(palette.isValid());
	palette.palette().setJoint(0, glm::mat4(1.0f));
	pass.record(target, glm::mat4(1.0f), uploaded.view(mesh), drawRangesOf(mesh).front(),
		palette);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const std::size_t update = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::UpdateBufferObject;
	}) - ops.begin();
	const std::size_t begin = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BeginRenderPass;
	}) - ops.begin();
	const std::size_t binding = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BindStorageBuffer;
	}) - ops.begin();
	const std::size_t draw = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::DrawIndexedTriangles;
	}) - ops.begin();
	REQUIRE(update < ops.size());
	REQUIRE(begin < ops.size());
	REQUIRE(binding < ops.size());
	REQUIRE(draw < ops.size());
	CHECK(update < begin);
	CHECK(begin < binding);
	CHECK(binding < draw);
	const Kld::OpBindStorageBuffer& storage = ops[binding].opt.opBindStorageBuffer;
	CHECK(storage.slot == 0u);
	CHECK(storage.buffer == palette.bufferHandle());
	CHECK(storage.size == palette.sizeBytes());
	CHECK(storage.access == Kld::StorageAccess::ReadOnly);

	ShadowPass staticPass = ShadowPass::create(factory, skinnedShadowPipeline(layout));
	CHECK_THROWS(staticPass.record(target, glm::mat4(1.0f), uploaded.view(mesh),
		drawRangesOf(mesh).front(), palette));
}

TEST_CASE("The LOD selector delegates thresholds and applies hysteresis/debounce",
		  "[instancing][lod]")
{
	LodChain chain;
	chain.thresholds = { 50.0f, 20.0f };
	chain.shadowBias = 1.5f;
	CHECK(chain.levelCount() == 3u);
	CHECK(chain.select(60.0f) == 0u);
	CHECK(chain.select(50.0f) == 0u);
	CHECK(chain.select(49.0f) == 1u);
	CHECK(chain.select(20.0f) == 1u);
	CHECK(chain.select(19.0f) == 2u);
	CHECK(chain.shadowBiasFor(2) > chain.shadowBiasFor(0));

	LodSelector selector(0.1f);
	CHECK(selector.current() == 0u);
	// Crossing 50 needs to clear 45; 49 stays at level 0.
	CHECK(selector.select(chain, 49.0f) == 0u);
	CHECK(selector.select(chain, 44.0f) == 1u);
	// Returning finer needs to clear 50 * 1.1 = 55.
	CHECK(selector.select(chain, 52.0f) == 1u);
	CHECK(selector.select(chain, 60.0f) == 0u);

	LodSelector debounced(0.0f, 2u);
	CHECK(debounced.select(chain, 10.0f) == 0u);
	CHECK(debounced.select(chain, 10.0f) == 2u);
	CHECK(debounced.select(chain, 10.0f) == 2u);
	debounced.reset();
	CHECK(debounced.current() == 0u);
}

TEST_CASE("Bokeh DOF splits the circle of confusion and dilates it", "[postchain][dof][bokeh]")
{
	BokehSettings settings;
	settings.focusDistance = 10.0f;
	settings.focusRange = 4.0f;
	const BokehCoc atFocus = bokehCocSplit(10.0f, settings);
	CHECK(atFocus.near == 0.0f);
	CHECK(atFocus.far == 0.0f);
	const BokehCoc nearSide = bokehCocSplit(8.0f, settings);
	CHECK(nearSide.near == Catch::Approx(0.5f));
	CHECK(nearSide.far == 0.0f);
	const BokehCoc farSide = bokehCocSplit(12.0f, settings);
	CHECK(farSide.near == 0.0f);
	CHECK(farSide.far == Catch::Approx(0.5f));
	CHECK(bokehCocSplit(-1.0f, settings, true).far == 1.0f);
	settings.focusRange = 0.0f;
	CHECK(bokehCocSplit(9.0f, settings).near == 1.0f);
	CHECK(bokehCocSplit(11.0f, settings).far == 1.0f);

	BokehSettings circle;
	circle.maxSamples = 16;
	const std::vector<glm::fvec2> disc = bokehKernelOffsets(circle);
	REQUIRE(disc.size() == 16u);
	for (std::size_t i = 0; i < disc.size(); i += 2) {
		CHECK(disc[i].x == Catch::Approx(-disc[i + 1].x));
		CHECK(disc[i].y == Catch::Approx(-disc[i + 1].y));
		CHECK(glm::length(disc[i]) <= 1.0f + 1e-4f);
	}
	CHECK(bokehKernelOffsets(circle) == disc);
	circle.maxSamples = 0;
	CHECK(bokehKernelOffsets(circle).empty());
	circle.maxSamples = 100;
	CHECK(bokehKernelOffsets(circle).size() <= 64u);

	for (const BokehShape shape : { BokehShape::Square, BokehShape::Diamond,
			BokehShape::Hexagon, BokehShape::Octagon, BokehShape::Star }) {
		BokehSettings shaped;
		shaped.shape = shape;
		shaped.maxSamples = 24;
		shaped.rotationDegrees = 15.0f;
		const std::vector<glm::fvec2> offsets = bokehKernelOffsets(shaped);
		REQUIRE(offsets.size() == 24u);
		for (std::size_t i = 0; i < offsets.size(); i += 2) {
			CHECK(offsets[i].x == Catch::Approx(-offsets[i + 1].x));
			CHECK(offsets[i].y == Catch::Approx(-offsets[i + 1].y));
			CHECK(glm::length(offsets[i]) <= 1.0f + 1e-4f);
		}
	}

	// The separable max runs the same arithmetic as a brute-force window max.
	const std::uint32_t width = 7;
	const std::uint32_t height = 5;
	std::vector<float> values(std::size_t(width) * height, 0.0f);
	values[std::size_t(2) * width + 3] = 1.0f;
	values[std::size_t(4) * width + 1] = 0.75f;
	const std::uint32_t radius = 2;
	const std::vector<float> filled = bokehFill(values, width, height, radius);
	REQUIRE(filled.size() == values.size());
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			float expected = 0.0f;
			for (int dy = -int(radius); dy <= int(radius); ++dy) {
				for (int dx = -int(radius); dx <= int(radius); ++dx) {
					const int sx = std::clamp(int(x) + dx, 0, int(width) - 1);
					const int sy = std::clamp(int(y) + dy, 0, int(height) - 1);
					expected = std::max(expected, values[std::size_t(sy) * width + sx]);
				}
			}
			CHECK(filled[std::size_t(y) * width + x] == Catch::Approx(expected));
		}
	}
	CHECK(bokehFill(values, width, height, 0) == values);
	CHECK(bokehFill({}, width, height, 1).empty());
}

TEST_CASE("Bokeh DOF gathers near and far fields and composites them", "[postchain][dof][bokeh]")
{
	const std::uint32_t width = 9;
	const std::uint32_t height = 9;
	std::vector<glm::fvec3> colour(std::size_t(width) * height, glm::fvec3(0.0f));
	std::vector<float> depth(std::size_t(width) * height, 50.0f);
	colour[std::size_t(4) * width + 4] = glm::fvec3(1.0f);
	BokehSettings settings;
	settings.focusDistance = 10.0f;
	settings.focusRange = 5.0f;
	settings.maxCircleOfConfusion = 4.0f;
	settings.maxSamples = 16;

	// A sharp foreground texel is blurred into its far neighbours and reduced at the centre.
	const glm::fvec3 farCentre = bokehGatherPixel(colour, depth, width, height, 4, 4, settings);
	CHECK(farCentre.x < 1.0f);
	CHECK(farCentre.x > 0.9f);
	const glm::fvec3 farNeighbour =
		bokehGatherPixel(colour, depth, width, height, 5, 4, settings);
	CHECK(farNeighbour.x > 0.5f);
	// The spillage rule keeps a sharp near texel from leaking into the far background corner.
	std::vector<glm::fvec3> twoPlane(std::size_t(width) * height, glm::fvec3(0.0f));
	std::vector<float> twoPlaneDepth(std::size_t(width) * height, 50.0f);
	twoPlane[std::size_t(4) * width + 4] = glm::fvec3(1.0f);
	twoPlaneDepth[std::size_t(4) * width + 4] = 7.0f;
	const glm::fvec3 nearPixel =
		bokehGatherPixel(twoPlane, twoPlaneDepth, width, height, 4, 4, settings);
	CHECK(nearPixel.x > 0.5f);
	const glm::fvec3 corner =
		bokehGatherPixel(twoPlane, twoPlaneDepth, width, height, 0, 0, settings);
	CHECK(corner.x == Catch::Approx(0.0f));

	// At the focus plane both ramps are zero, so the gather is the identity.
	std::vector<float> focused(std::size_t(width) * height, 10.0f);
	focused[std::size_t(4) * width + 4] = 10.0f;
	const glm::fvec3 identity =
		bokehGatherPixel(colour, focused, width, height, 4, 4, settings);
	CHECK(identity.x == Catch::Approx(1.0f));
	// Each field can be switched off independently.
	BokehSettings farOnly = settings;
	farOnly.nearField = false;
	CHECK(bokehGatherPixel(twoPlane, twoPlaneDepth, width, height, 4, 4, farOnly).x
		== Catch::Approx(1.0f));
	BokehSettings nearOnly = settings;
	nearOnly.farField = false;
	CHECK(bokehGatherPixel(colour, depth, width, height, 4, 4, nearOnly).x
		== Catch::Approx(1.0f));
	CHECK(bokehGatherPixel(colour, depth, width, height, 0, 0, nearOnly).x
		== Catch::Approx(0.0f));

	const std::vector<glm::fvec3> image = bokehDofImage(twoPlane, twoPlaneDepth, width, height,
		settings);
	REQUIRE(image.size() == twoPlane.size());
	CHECK(image[std::size_t(4) * width + 4] == nearPixel);
	CHECK(bokehDofImage({}, {}, width, height, settings).empty());
}

TEST_CASE("Bokeh DOF pass records eight compute dispatches", "[postchain][dof][bokeh]")
{
	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	BokehSettings settings;
	CHECK_THROWS(BokehDofPass::create(factory, 0, 16));
	CHECK_THROWS(BokehDofPass::create(factory, 16, 0));
	BokehDofPass pass = BokehDofPass::create(factory, 16, 16, settings);
	REQUIRE(pass.isValid());
	CHECK(pass.resultImage() != 0);
	CHECK(pass.resultTarget().width() == 16);
	CHECK(BokehDofPass::dispatchCount() == 8u);
	CHECK(pass.settings().maxSamples == settings.maxSamples);
	pass.record(10, 11, glm::fvec2(0.1f, 1000.0f));
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 8u);
	CHECK(countOps(ops, Kld::Opcode::ImageBarrier) == 8u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 8u);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 15u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 8u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 8u);
	CHECK(countOps(ops, Kld::Opcode::UpdateBufferObject) == 3u);
	CHECK_THROWS(BokehDofPass().record(1, 2));
	for (const char* name : { "bokeh_coc.comp", "bokeh_fill.comp", "bokeh_gather.comp",
			"bokeh_composite.comp" }) {
		CHECK(findEmbeddedShader(name) != nullptr);
	}
}

TEST_CASE("Automatic LOD clustering collapses close vertices", "[lod][mesh][simplify]")
{
	MeshData mesh { VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::TexCoord0)
		.build() };
	for (const glm::fvec3& position : { glm::fvec3(0.0f, 0.0f, 0.0f),
			glm::fvec3(0.05f, 0.0f, 0.0f), glm::fvec3(1.0f, 0.0f, 0.0f),
			glm::fvec3(0.0f, 1.0f, 0.0f) }) {
		const std::uint32_t index = mesh.pushVertex();
		mesh.setVertexChannel(index, VertexChannel::Position,
			std::array<float, 3> { position.x, position.y, position.z });
		mesh.setVertexChannel(index, VertexChannel::TexCoord0,
			std::array<float, 2> { position.x, position.y });
	}
	mesh.openSubmesh();
	mesh.appendIndices(std::array<std::uint32_t, 6> { 0, 2, 3, 1, 2, 3 });
	mesh.closeSubmesh();
	const MeshData simplified = simplifyMeshByClustering(mesh, 0.5f);
	CHECK(simplified.vertexCount() < mesh.vertexCount());
	CHECK(simplified.vertexCount() == 3u);
	CHECK(simplified.indexCount() == 6u);
	CHECK(simplified.submeshes().size() == 1u);
	CHECK(simplifyMeshByClustering(mesh, 0.0f).vertexCount() == mesh.vertexCount());
}

TEST_CASE("Intermediate HDR passes keep native row order on y-down backends", "[postchain]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	const Lotte::Gfx::ClipSpaceConventions yDown =
		Lotte::Gfx::ClipSpaceConventions::fromYAxis(Kld::ClipSpaceYAxis::Down);

	const auto readFlipV = [](const std::vector<Kld::GfxOp>& ops, std::uint32_t expectedBytes) {
		for (auto it = ops.rbegin(); it != ops.rend(); ++it) {
			if (it->opcode == Kld::Opcode::CreateBufferObject
				&& it->opt.opCreateBufferObject.size == expectedBytes
				&& it->opt.opCreateBufferObject.data != nullptr) {
				return *static_cast<const float*>(it->opt.opCreateBufferObject.data);
			}
		}
		return -1.0f;
	};

	Lotte::Gfx::OutlinePass outline = Lotte::Gfx::OutlinePass::create(factory, 16, 16, yDown);
	CHECK(readFlipV(writeOps(commands), 32u) == Catch::Approx(1.0f));
	outline.record(4321u, Lotte::Gfx::OutlineSettings {});
	CHECK(readFlipV(writeOps(commands), 32u) == Catch::Approx(1.0f));

	Lotte::Gfx::WboitPass wboit = Lotte::Gfx::WboitPass::create(factory, 16, 16, yDown);
	CHECK(readFlipV(writeOps(commands), 16u) == Catch::Approx(1.0f));
	(void)wboit;
}


