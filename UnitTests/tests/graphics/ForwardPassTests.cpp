/**
 * @file ForwardPassTests.cpp
 * @brief The forward pass' command stream, asserted without a device.
 *
 * This is §9's proof 2 of `docs/graphics/RENDERING_ROADMAP.md`: record the pass into a `GfxOp`
 * batch and check the sequence. What a GPU cannot tell us is the *ordering* - a pass opened after
 * its pipeline is bound, a uniform buffer bound after the draw - and that is exactly what these
 * tests read, the same way `[rendertarget]` and `[mesh][upload]` do.
 *
 * The pipeline is the real one: the `lambert.vert`/`lambert.frag` modules the library embeds, over
 * the vertex layout the debug quad uses. So a shader that stops binding its blocks fails here as
 * well as in `[shader][embedded]`.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/Material/LteLtc.hpp>
#include <Lotte/Material/LteSphericalHarmonics.hpp>
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <vector>

namespace {

using namespace Lotte::Gfx;
using Lotte::CommandBuffer;

/// @brief Copies the dispatcher's write buffer (what the next submit would see).
std::vector<Kld::GfxOp> writeOps(CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

/// @brief The opcodes of @p ops from @p begin up to and including the first @p stop.
std::vector<Kld::Opcode> opcodesUntil(const std::vector<Kld::GfxOp>& ops, std::size_t begin,
									  Kld::Opcode stop)
{
	std::vector<Kld::Opcode> opcodes;
	for (std::size_t at = begin; at < ops.size(); ++at) {
		opcodes.push_back(ops[at].opcode);
		if (ops[at].opcode == stop)
			break;
	}
	return opcodes;
}

/// @brief Index of the first op with @p opcode, or `ops.size()`.
std::size_t findOp(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	const auto found = std::find_if(ops.begin(), ops.end(),
									[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; });
	return static_cast<std::size_t>(std::distance(ops.begin(), found));
}

/// @brief The channels the surface pass draws: position, normal and vertex colour.
VertexLayout quadLayout()
{
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Colour0)
		.build();
}

/// @brief A unit quad facing `+z`, one submesh, world-space.
MeshData quad()
{
	MeshData mesh { quadLayout() };
	const float positions[4][3] { { -1.0f, -1.0f, 0.0f },
								  { 1.0f, -1.0f, 0.0f },
								  { 1.0f, 1.0f, 0.0f },
								  { -1.0f, 1.0f, 0.0f } };
	const float normal[3] { 0.0f, 0.0f, 1.0f };
	const float colour[4] { 1.0f, 0.5f, 0.25f, 1.0f };
	for (int vertex = 0; vertex < 4; ++vertex) {
		const std::uint32_t index = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Position, positions[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Normal, normal));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Colour0, colour));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[6] { 0, 1, 2, 0, 2, 3 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

/// @brief A pipeline over the embedded Lambert modules and @p layout.
Pipeline surfacePipeline(const VertexLayout& layout)
{
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
					  ShaderBinary(fragment.stage, fragment.wordSpan()) },
					layout.attributes(), layout.stride());
}

/// @brief A 64x32 colour+depth target, the smallest useful picture.
RenderTarget smallTarget(ResourceFactory& factory)
{
	RenderTargetDescription description;
	description.width = 64;
	description.height = 32;
	return RenderTarget::create(factory, description);
}

/// @brief A frame block whose light comes from `+z`.
FrameUniforms frameFromPlusZ()
{
	FrameUniforms frame;
	frame.lightDirection = glm::fvec4(0.0f, 0.0f, 1.0f, 0.0f);
	return frame;
}

/// @brief The canonical 8-channel PBR skinned surface layout.
VertexLayout skinnedLayout()
{
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.with(VertexChannel::Joints0)
		.with(VertexChannel::Weights0)
		.build();
}

/// @brief The same unit quad, with every vertex fully weighted to joint 0.
MeshData skinnedQuad()
{
	MeshData mesh { skinnedLayout() };
	const float positions[4][3] { { -1.0f, -1.0f, 0.0f },
								  { 1.0f, -1.0f, 0.0f },
								  { 1.0f, 1.0f, 0.0f },
								  { -1.0f, 1.0f, 0.0f } };
	const float normal[3] { 0.0f, 0.0f, 1.0f };
	const float tangent[4] { 1.0f, 0.0f, 0.0f, 1.0f };
	const float colour[4] { 1.0f, 0.5f, 0.25f, 1.0f };
	const float uvs[4][2] { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
	const float joints[4] { 0.0f, 0.0f, 0.0f, 0.0f };
	const float weights[4] { 1.0f, 0.0f, 0.0f, 0.0f };
	for (int vertex = 0; vertex < 4; ++vertex) {
		const std::uint32_t index = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Position, positions[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Normal, normal));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Tangent, tangent));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Colour0, colour));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::TexCoord0, uvs[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::TexCoord1, uvs[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Joints0, joints));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Weights0, weights));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[6] { 0, 1, 2, 0, 2, 3 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

/// @brief The hard-skinned vertex module over the standard GGX fragment module.
Pipeline skinnedPipeline(const VertexLayout& layout)
{
	const Lotte::Gfx::EmbeddedShader& vertex =
		Lotte::Gfx::embeddedShader("lambert_skinned.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
					  ShaderBinary(fragment.stage, fragment.wordSpan()) },
					layout.attributes(), layout.stride());
}

/// @brief A hard-skinned vertex module by name over the standard GGX fragment module.
Pipeline skinnedPipeline(const VertexLayout& layout, const char* vertexModule)
{
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader(vertexModule);
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
					  ShaderBinary(fragment.stage, fragment.wordSpan()) },
					layout.attributes(), layout.stride());
}

/// @brief The instanced vertex module over the standard GGX fragment module.
Pipeline instancedPipeline(const VertexLayout& layout)
{
	const Lotte::Gfx::EmbeddedShader& vertex =
		Lotte::Gfx::embeddedShader("lambert_instanced.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
					  ShaderBinary(fragment.stage, fragment.wordSpan()) },
					layout.attributes(), layout.stride());
}


} // namespace

TEST_CASE("A forward pass records its pipeline and its two uniform blocks", "[forwardpass][lotte]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	REQUIRE(pass.isValid());

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const std::size_t create = findOp(ops, Kld::Opcode::CreatePipeline);
	REQUIRE(create < ops.size());
	const Kld::OpCreatePipeline& op = ops[create].opt.opCreatePipeline;
	CHECK(op.shaderBinaryCount == 2);
	REQUIRE(op.vertexInput != nullptr);
	CHECK(op.vertexInput->stride == layout.stride());
	CHECK(op.vertexInput->descriptors.size() == layout.attributes().size());

	// The frame block is declared for both stages (two rows, one slot), the surface block only for
	// the fragment stage - which is what the shaders read.
	REQUIRE(op.bindingLayout != nullptr);
	REQUIRE(op.bindingLayout->uniformBufferCount == 6);
	CHECK(op.bindingLayout->uniformBuffers[0].slot == 0);
	CHECK(op.bindingLayout->uniformBuffers[0].size == sizeof(FrameUniforms));
	CHECK(op.bindingLayout->uniformBuffers[0].stages == Kld::ShaderStage::Vertex);
	CHECK(op.bindingLayout->uniformBuffers[1].slot == 0);
	CHECK(op.bindingLayout->uniformBuffers[1].stages == Kld::ShaderStage::Fragment);
	CHECK(op.bindingLayout->uniformBuffers[2].slot == 1);
	CHECK(op.bindingLayout->uniformBuffers[2].size == sizeof(Lotte::Material::SurfaceConstants));
	CHECK(op.bindingLayout->uniformBuffers[2].stages == Kld::ShaderStage::Fragment);
	CHECK(op.bindingLayout->uniformBuffers[3].slot == 2);
	CHECK(op.bindingLayout->uniformBuffers[3].size == sizeof(Lotte::Gfx::PunctualLightBlock));
	CHECK(op.bindingLayout->uniformBuffers[3].stages == Kld::ShaderStage::Fragment);
	CHECK(op.bindingLayout->uniformBuffers[4].slot == 3);
	CHECK(op.bindingLayout->uniformBuffers[4].size
		  == sizeof(Lotte::Gfx::MaterialSurfaceUniforms));
	CHECK(sizeof(Lotte::Gfx::MaterialSurfaceUniforms) == 880u);
	CHECK(op.bindingLayout->uniformBuffers[4].stages == Kld::ShaderStage::Fragment);
	CHECK(op.bindingLayout->uniformBuffers[5].slot == 4);
	CHECK(op.bindingLayout->uniformBuffers[5].size == sizeof(Lotte::Gfx::ObjectUniforms));
	CHECK(op.bindingLayout->uniformBuffers[5].stages == Kld::ShaderStage::Vertex);

	// The shadow map: one 2D texture unit and one sampler, both read by the fragment stage. They are
	// declared once, unconditionally, and `shadowParameters.x` gates the fetch.
	// The table is one sampled slot per (image, sampler) pair the GL translation emits, and a GL
	// fragment stage has at most 32 sampler units - which is why the six point-shadow faces are
	// one atlas binding (slot 11) rather than six.
	REQUIRE(op.bindingLayout->sampledTextureCount
		== Lotte::Gfx::ForwardPassSampledTextureSlotCount);
	REQUIRE(Lotte::Gfx::ForwardPassSampledTextureSlotCount
		<= Lotte::Gfx::ForwardPassSampledTextureSlotLimit);
	REQUIRE(op.bindingLayout->sampledTextures != nullptr);
	CHECK(op.bindingLayout->sampledTextures[0].slot == 0);
	CHECK(op.bindingLayout->sampledTextures[0].type == Kld::TextureBindingType::Texture2D);
	CHECK(op.bindingLayout->sampledTextures[0].stages == Kld::ShaderStage::Fragment);
	REQUIRE(op.bindingLayout->samplerCount == Lotte::Gfx::ForwardPassSamplerSlotLimit);
	REQUIRE(op.bindingLayout->samplerCount == 16);
	REQUIRE(op.bindingLayout->samplers != nullptr);
	for (std::uint32_t slot = 0; slot < Lotte::Gfx::ForwardPassSamplerSlotLimit; ++slot) {
		CHECK(op.bindingLayout->samplers[slot].slot == slot);
		CHECK(op.bindingLayout->samplers[slot].count == 1);
		CHECK(op.bindingLayout->samplers[slot].stages == Kld::ShaderStage::Fragment);
	}
	// The core material textures occupy sampled slots 1..5 and sampler channels 1..5.
	for (std::uint32_t slot = 1; slot < 6; ++slot) {
		CHECK(op.bindingLayout->sampledTextures[slot].slot == slot);
		CHECK(op.bindingLayout->sampledTextures[slot].type ==
			Kld::TextureBindingType::Texture2D);
	}
	// The environment cube and its sampler, then the point light's face atlas.
	CHECK(op.bindingLayout->sampledTextures[10].slot == 10);
	CHECK(op.bindingLayout->sampledTextures[10].type == Kld::TextureBindingType::TextureCube);
	CHECK(op.bindingLayout->samplers[6].slot == 6);
	CHECK(op.bindingLayout->sampledTextures[11].slot == 11);
	CHECK(op.bindingLayout->sampledTextures[11].type == Kld::TextureBindingType::Texture2D);
	CHECK(op.bindingLayout->sampledTextures[11].stages == Kld::ShaderStage::Fragment);
	// The precomputed IBL set at 12..14: the irradiance array, the prefiltered array and the
	// split-sum BRDF LUT.
	CHECK(op.bindingLayout->sampledTextures[12].slot == 12);
	CHECK(op.bindingLayout->sampledTextures[12].type == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(op.bindingLayout->sampledTextures[13].slot == 13);
	CHECK(op.bindingLayout->sampledTextures[13].type == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(op.bindingLayout->sampledTextures[14].slot == 14);
	CHECK(op.bindingLayout->sampledTextures[14].type == Kld::TextureBindingType::Texture2D);
	// The 64 x 64 LTC table is a storage buffer at slot 3 (two float4 texels per cell), not two
	// more sampled textures: the fragment stage is already at the 32-sampler ceiling.
	// Slots 0..5 plus the radiance-cascade read-out at 7 and 8 (its ladder descriptor and its
	// intervals): a non-morph pipeline does not declare the vertex-stage morph slot.
	REQUIRE(op.bindingLayout->storageBufferCount == 8);
	{
		bool found = false;
		for (std::uint32_t index = 0; index < op.bindingLayout->storageBufferCount; ++index) {
			const Kld::StorageBufferBindingLayout& storage =
				op.bindingLayout->storageBuffers[index];
			if (storage.slot != 3u) continue;
			found = true;
			CHECK(storage.stages == Kld::ShaderStage::Fragment);
			CHECK(storage.access == Kld::StorageAccess::ReadOnly);
			CHECK(storage.size == std::uint32_t(sizeof(glm::fvec4)
				* Lotte::Material::LtcTable::Size * Lotte::Material::LtcTable::Size * 2u));
		}
		CHECK(found);
	}
	// The named glTF extension texture slots occupy 17..29, the detail layer binds at 30, macro at
	// 31, portal at 32 and the parallax height field at 33 - one row per slot, index + 2 from 15.
	CHECK(op.bindingLayout->sampledTextures[15].slot == 17);
	for (std::uint32_t index = 15; index < 32; ++index) {
		CHECK(op.bindingLayout->sampledTextures[index].slot == index + 2);
		CHECK(op.bindingLayout->sampledTextures[index].type ==
			Kld::TextureBindingType::Texture2D);
		CHECK(op.bindingLayout->sampledTextures[index].stages ==
			Kld::ShaderStage::Fragment);
	}
	CHECK(op.bindingLayout->sampledTextures[28].slot == 30);
	CHECK(op.bindingLayout->sampledTextures[29].slot == 31);
	CHECK(op.bindingLayout->sampledTextures[30].slot == 32);
	CHECK(op.bindingLayout->sampledTextures[31].slot == 33);

	// The nearest-filter sampler the depth comparison needs.
	const Kld::GfxOp* sampler = nullptr;
	for (const Kld::GfxOp& candidate : ops) {
		if (candidate.opcode == Kld::Opcode::CreateSampler) {
			sampler = &candidate;
			break;
		}
	}
	REQUIRE(sampler != nullptr);
	CHECK(sampler->opt.opCreateSampler.filtering == Kld::SamplerFiltering::NEAREST);

	// Nothing has been drawn yet, and neither block has been uploaded.
	CHECK(findOp(ops, Kld::Opcode::BeginRenderPass) == ops.size());
	CHECK(pass.frameUniformBuffer() == 0);
	CHECK(pass.surfaceUniformBuffer() == 0);
}

TEST_CASE("A forward pass records the documented sequence", "[forwardpass][lotte]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	REQUIRE(ranges.size() == 1);

	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	const RenderTarget target = smallTarget(factory);
	// A buffer cannot be created inside a render pass, so the first frame also prepends the two
	// uniform-buffer creations. Warm that up, then assert the steady-state sequence.
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, uploaded.view(mesh),
				ranges.front());
	const std::size_t before = writeOps(commands).size();
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, uploaded.view(mesh),
				ranges.front());

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	REQUIRE(ops.size() > before);

	const std::vector<Kld::Opcode> expected {
		Kld::Opcode::SetScissor,
		Kld::Opcode::BeginRenderPass,
		Kld::Opcode::SetViewport,
		Kld::Opcode::BindPipeline,
		Kld::Opcode::BindVertexBuffer,
		Kld::Opcode::BindIndexBuffer,
		// The six shadow/material texture units and their samplers, followed by the cluster map's
		// texture-only binding (it is sampled with Load).
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindSampler,
		// The thirteen named extension texture slots, sampled directly with materialSampler.
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		// The detail layer's texture binding (slot 30), the macro binding (slot 31), the
		// portal/mirror target binding (slot 32) and the height map (slot 33).
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		// The remaining material sampler channels 7..15 (clearcoat, sheen, transmission,
		// iridescence, anisotropy/multiscatter, specular, detail, macro, height).
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindSampler,
		// Environment cubemap and sampler, the precomputed IBL set (irradiance array, prefiltered
		// array, BRDF LUT at slots 12..14), the point-shadow face atlas (one binding for all six
		// faces), then the cluster map.
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindSampler,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindTexture,
		Kld::Opcode::BindUniformBuffer,
		Kld::Opcode::BindUniformBuffer,
		Kld::Opcode::BindUniformBuffer,
		Kld::Opcode::BindUniformBuffer,
		Kld::Opcode::BindUniformBuffer,
		// The palette fallback, the identity instance-record fallback, cluster counts, the LTC area
	// table, cluster indices and the probe grid are storage buffers in set 3, then the
	// cascade read-out: its intervals at slot 8 and its ladder descriptor at slot 7.
		Kld::Opcode::BindStorageBuffer,
		Kld::Opcode::BindStorageBuffer,
		Kld::Opcode::BindStorageBuffer,
		Kld::Opcode::BindStorageBuffer,
		Kld::Opcode::BindStorageBuffer,
		Kld::Opcode::BindStorageBuffer,
		Kld::Opcode::BindStorageBuffer,
		Kld::Opcode::BindStorageBuffer,
		Kld::Opcode::DrawIndexedTriangles,
		Kld::Opcode::EndRenderPass,
	};
	CHECK(opcodesUntil(ops, before, Kld::Opcode::EndRenderPass) == expected);

	// The pass begins into the target's framebuffer and uses the target's extents as its viewport.
	const std::size_t begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	REQUIRE(begin < ops.size());
	REQUIRE(ops[begin].opt.opBeginRenderPass.descriptor != nullptr);
	CHECK(ops[begin].opt.opBeginRenderPass.descriptor->framebuffer == target.framebuffer());

	const Kld::OpSetViewport& viewport = ops[begin + 1].opt.opSetViewport;
	CHECK(viewport.x == Catch::Approx(0.0f));
	CHECK(viewport.y == Catch::Approx(0.0f));
	CHECK(viewport.width == Catch::Approx(64.0f));
	CHECK(viewport.height == Catch::Approx(32.0f));
	// The viewport's depth range is the clip-space one, not the OpenGL form.
	CHECK(viewport.minDepth == Catch::Approx(0.0f));
	CHECK(viewport.maxDepth == Catch::Approx(1.0f));

	CHECK(ops[begin + 2].opt.opBindPipeline.id == pass.pipeline());
}

TEST_CASE("The draw takes its stride, index width and offsets from the mesh", "[forwardpass][lotte]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);

	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	const RenderTarget target = smallTarget(factory);
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view, ranges.front());

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const std::size_t bindVertex = findOp(ops, Kld::Opcode::BindVertexBuffer);
	REQUIRE(bindVertex < ops.size());
	CHECK(ops[bindVertex].opt.opBindVertexBuffer.buffer == view.vertexBuffer);
	CHECK(ops[bindVertex].opt.opBindVertexBuffer.stride
		  == static_cast<std::uint32_t>(layout.stride()));
	CHECK(ops[bindVertex].opt.opBindVertexBuffer.instanceDivisor == 0u);

	const std::size_t bindIndex = findOp(ops, Kld::Opcode::BindIndexBuffer);
	REQUIRE(bindIndex < ops.size());
	CHECK(ops[bindIndex].opt.opBindIndexBuffer.buffer == view.indexBuffer);
	CHECK(ops[bindIndex].opt.opBindIndexBuffer.type == Kld::IndexType::Uint32);

	const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTriangles);
	REQUIRE(draw < ops.size());
	const Kld::OpDrawIndexedTriangles& op = ops[draw].opt.opDrawIndexedTriangles;
	// `KaldiOperation.hpp` documents the offset as bytes, so the range's index offset is scaled.
	CHECK(op.indexOffset == ranges.front().indexOffset * sizeof(std::uint32_t));
	CHECK(op.indexCount == ranges.front().indexCount);
	CHECK(op.vertexOffset == ranges.front().vertexOffset);
	CHECK(op.indexCount == 6u);
}

TEST_CASE("A uniform block is uploaded once and again only when it changes", "[forwardpass][lotte]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();

	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	const RenderTarget target = smallTarget(factory);

	const auto uploadsOf = [](std::uint32_t size) {
		return [size](const std::vector<Kld::GfxOp>& ops) {
			return std::count_if(ops.begin(), ops.end(), [size](const Kld::GfxOp& op) {
				// The policy matters: a vertex buffer can be any size, and a size-only filter
				// would count one that happens to match the block's byte count.
				return op.opcode == Kld::Opcode::CreateBufferObject
					   && op.opt.opCreateBufferObject.policy == Kld::BUFFER_USAGE_UNIFORM
					   && op.opt.opCreateBufferObject.size == size;
			});
		};
	};
	const auto frameUploads = uploadsOf(sizeof(FrameUniforms));
	const auto surfaceUploads = uploadsOf(sizeof(Lotte::Material::SurfaceConstants));

	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view, range);
	const std::vector<Kld::GfxOp> first = writeOps(commands);
	CHECK(frameUploads(first) == 1);
	CHECK(surfaceUploads(first) == 1);
	REQUIRE(pass.frameUniformBuffer() != 0);
	REQUIRE(pass.surfaceUniformBuffer() != 0);

	// The same frame and the same surface: both handles are reused, no new allocation.
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view, range);
	const std::vector<Kld::GfxOp> second = writeOps(commands);
	CHECK(frameUploads(second) == 1);
	CHECK(surfaceUploads(second) == 1);

	// A moved light rebuilds the frame block and leaves the surface block alone.
	FrameUniforms moved = frameFromPlusZ();
	moved.lightColour = glm::fvec4(0.5f, 0.5f, 0.5f, 0.0f);
	pass.record(target, moved, Lotte::Material::SurfaceConstants {}, view, range);
	const std::vector<Kld::GfxOp> third = writeOps(commands);
	CHECK(frameUploads(third) == 2);
	CHECK(surfaceUploads(third) == 1);
}

TEST_CASE("An empty range records no pass at all", "[forwardpass][lotte]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	const RenderTarget target = smallTarget(factory);

	// A default `MeshView` has no handles and an empty range has no indices, so neither can produce
	// a draw: the pass is not opened (clearing a target is the caller's decision, not a side effect).
	const std::size_t before = writeOps(commands).size();
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, MeshView {},
				MeshDrawRange {});
	CHECK(writeOps(commands).size() == before);
}

TEST_CASE("An unbuilt pass refuses to record", "[forwardpass][lotte]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const RenderTarget target = smallTarget(factory);
	ForwardPass pass;
	CHECK_FALSE(pass.isValid());
	CHECK_THROWS(pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
							MeshView {}, MeshDrawRange {}));

	// A pipeline with no shader binary cannot be created either.
	CHECK_THROWS(ForwardPass::create(factory, Pipeline {}));
}

TEST_CASE("A skinned pass uploads the palette and binds it before the draw", "[forwardpass][skin]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = skinnedLayout();
	const MeshData mesh = skinnedQuad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();

	ForwardPass pass = ForwardPass::create(factory, skinnedPipeline(layout), true);
	UploadedSkinPalette palette(1);
	palette.recordCreate(commands);
	REQUIRE(palette.isValid());
	palette.palette().setJoint(0, glm::mat4(1.0f));
	const RenderTarget target = smallTarget(factory);

	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view, range,
				palette);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);

	const std::size_t update = findOp(ops, Kld::Opcode::UpdateBufferObject);
	const std::size_t passBegin = findOp(ops, Kld::Opcode::BeginRenderPass);
	const std::size_t binding = findOp(ops, Kld::Opcode::BindStorageBuffer);
	const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTriangles);
	REQUIRE(update < ops.size());
	REQUIRE(passBegin < ops.size());
	REQUIRE(binding < ops.size());
	REQUIRE(draw < ops.size());
	CHECK(update < passBegin);          // the buffer update happens outside the pass
	CHECK(passBegin < binding);
	CHECK(binding < draw);

	const Kld::OpBindStorageBuffer& storage = ops[binding].opt.opBindStorageBuffer;
	CHECK(storage.slot == 0u);
	CHECK(storage.buffer == palette.bufferHandle());
	CHECK(storage.size == palette.sizeBytes());
	CHECK(storage.access == Kld::StorageAccess::ReadOnly);
}

TEST_CASE("An instanced pass binds the instance records and draws one instance per record",
  "[forwardpass][instancing]")
{
CommandBuffer commands;
ResourceFactory factory(commands);
const VertexLayout layout = quadLayout();
const MeshData mesh = quad();
const UploadedMesh uploaded = uploadMesh(commands, mesh);
const MeshView view = uploaded.view(mesh);
const MeshDrawRange range = drawRangesOf(mesh).front();
const RenderTarget target = smallTarget(factory);

ForwardPass pass = ForwardPass::createInstanced(factory, instancedPipeline(layout));
REQUIRE(pass.isValid());
CHECK(pass.instanced());

// Slot 1 of set 3 is the per-instance record stream: five `float4`s per instance, read by the
// vertex stage and declared for every pipeline the pass creates.
{
const std::vector<Kld::GfxOp> created = writeOps(commands);
const std::size_t create = findOp(created, Kld::Opcode::CreatePipeline);
REQUIRE(create < created.size());
const Kld::PipelineBindingLayout* binding =
created[create].opt.opCreatePipeline.bindingLayout;
REQUIRE(binding != nullptr);
REQUIRE(binding->storageBufferCount == 8);
const Kld::StorageBufferBindingLayout* instances = nullptr;
for (std::uint32_t index = 0; index < binding->storageBufferCount; ++index) {
if (binding->storageBuffers[index].slot == 1u)
instances = &binding->storageBuffers[index];
}
REQUIRE(instances != nullptr);
CHECK(instances->stages == Kld::ShaderStage::Vertex);
CHECK(instances->access == Kld::StorageAccess::ReadOnly);
CHECK(instances->size
  == std::uint32_t(sizeof(glm::fvec4) * InstanceTexels * ForwardPassInstanceLimit));
}

// An instanced pass has no records to read until the caller uploads them, and it refuses a
// draw that would index past the upload.
CHECK_THROWS(pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
 view, range));
const std::vector<InstanceRecord> records(3);
const InstanceBuffer instances = InstanceBuffer::create(factory, records);
REQUIRE(instances.isValid());
REQUIRE(instances.count() == 3u);
pass.setInstanceBuffer(instances.handle(), instances.count());
CHECK(pass.instanceBuffer() == instances.handle());
CHECK(pass.instanceCount() == 3u);
MeshDrawRange tooMany = range;
tooMany.instanceCount = 4;
CHECK_THROWS(pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
 view, tooMany));

MeshDrawRange instancedRange = range;
instancedRange.instanceCount = 3;
pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view,
instancedRange);
const std::vector<Kld::GfxOp> ops = writeOps(commands);
const std::size_t passBegin = findOp(ops, Kld::Opcode::BeginRenderPass);
const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTrianglesInstanced);
REQUIRE(passBegin < ops.size());
REQUIRE(draw < ops.size());
CHECK(passBegin < draw);
// An instanced pass never emits the plain draw opcode.
CHECK(findOp(ops, Kld::Opcode::DrawIndexedTriangles) == ops.size());

bool boundInstances = false;
for (std::size_t at = passBegin; at < draw; ++at) {
if (ops[at].opcode != Kld::Opcode::BindStorageBuffer)
continue;
const Kld::OpBindStorageBuffer& storage = ops[at].opt.opBindStorageBuffer;
if (storage.slot != 1u)
continue;
boundInstances = true;
CHECK(storage.buffer == instances.handle());
CHECK(storage.size == std::uint32_t(sizeof(glm::fvec4) * InstanceTexels * 3u));
CHECK(storage.access == Kld::StorageAccess::ReadOnly);
}
CHECK(boundInstances);
const Kld::OpDrawIndexedTrianglesInstanced& instancedDraw =
ops[draw].opt.opDrawIndexedTrianglesInstanced;
CHECK(instancedDraw.instanceCount == 3u);
CHECK(instancedDraw.firstInstance == 0u);
CHECK(instancedDraw.indexCount == range.indexCount);
CHECK(instancedDraw.vertexOffset == range.vertexOffset);
}

TEST_CASE("The world-space forward pass refuses an instanced range", "[forwardpass][instancing]")
{
CommandBuffer commands;
ResourceFactory factory(commands);
const VertexLayout layout = quadLayout();
const MeshData mesh = quad();
const UploadedMesh uploaded = uploadMesh(commands, mesh);
const MeshView view = uploaded.view(mesh);
MeshDrawRange range = drawRangesOf(mesh).front();
range.instanceCount = 2;
ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
REQUIRE(pass.isValid());
CHECK_FALSE(pass.instanced());
const RenderTarget target = smallTarget(factory);
CHECK_THROWS(pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
 view, range));
range.instanceCount = 1;
pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view, range);
const std::vector<Kld::GfxOp> ops = writeOps(commands);
CHECK(findOp(ops, Kld::Opcode::DrawIndexedTriangles) < ops.size());
CHECK(findOp(ops, Kld::Opcode::DrawIndexedTrianglesInstanced) == ops.size());
}

TEST_CASE("The probe grid is bound at storage slot 5 and the constant ambient is the fallback",
		"[forwardpass][probes]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	REQUIRE(!ranges.empty());
	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	const RenderTarget target = smallTarget(factory);

	// No probe buffer set: the pass binds its zeroed fallback at slot 5 with the fallback size.
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, uploaded.view(mesh),
		ranges.front());
	{
		const std::vector<Kld::GfxOp> ops = writeOps(commands);
		bool found = false;
		for (const Kld::GfxOp& op : ops) {
			if (op.opcode == Kld::Opcode::BindStorageBuffer
					&& op.opt.opBindStorageBuffer.slot == 5u) {
				found = true;
				CHECK(op.opt.opBindStorageBuffer.size
					== ForwardPassProbeLimit * Lotte::Material::ShProbeFloat4s
						* sizeof(glm::fvec4));
				CHECK(op.opt.opBindStorageBuffer.access == Kld::StorageAccess::ReadOnly);
			}
		}
		CHECK(found);
	}

	// With a probe buffer, slot 5 binds that handle and its byte size.
	const std::size_t before = writeOps(commands).size();
	pass.setProbeBuffer(4242, 256);
	FrameUniforms probeFrame = frameFromPlusZ();
	probeFrame.probeBoundsMin = glm::fvec4(-1.0f, 0.0f, -1.0f, 1.0f);
	probeFrame.probeBoundsMax = glm::fvec4(1.0f, 2.0f, 1.0f, 0.0f);
	probeFrame.probeCounts = glm::fvec4(4.0f, 2.0f, 4.0f, 0.0f);
	pass.record(target, probeFrame, Lotte::Material::SurfaceConstants {}, uploaded.view(mesh),
		ranges.front());
	{
		const std::vector<Kld::GfxOp> ops = writeOps(commands);
		bool found = false;
		for (std::size_t index = before; index < ops.size(); ++index) {
			const Kld::GfxOp& op = ops[index];
			if (op.opcode == Kld::Opcode::BindStorageBuffer
					&& op.opt.opBindStorageBuffer.slot == 5u) {
				found = true;
				CHECK(op.opt.opBindStorageBuffer.buffer == 4242u);
				CHECK(op.opt.opBindStorageBuffer.size == 256u);
			}
		}
		CHECK(found);
	}

	// The radiance-cascade read-out: with no cascade the pass binds its zeroed ladder header at
	// slot 7 and its single zeroed interval at slot 8, so the shader reads "no cascade".
	{
		const std::size_t cascadeBefore = writeOps(commands).size();
		pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
			uploaded.view(mesh), ranges.front());
		const std::vector<Kld::GfxOp> ops = writeOps(commands);
		bool ladder = false;
		bool intervals = false;
		for (std::size_t index = cascadeBefore; index < ops.size(); ++index) {
			const Kld::GfxOp& op = ops[index];
			if (op.opcode != Kld::Opcode::BindStorageBuffer) {
				continue;
			}
			if (op.opt.opBindStorageBuffer.slot == 7u) {
				ladder = true;
				CHECK(op.opt.opBindStorageBuffer.size
					== sizeof(glm::fvec4) * 3u * (ForwardPassCascadeMaxLevels + 1u));
				CHECK(op.opt.opBindStorageBuffer.access == Kld::StorageAccess::ReadOnly);
			}
			if (op.opt.opBindStorageBuffer.slot == 8u) {
				intervals = true;
				CHECK(op.opt.opBindStorageBuffer.size == sizeof(glm::fvec4));
				CHECK(op.opt.opBindStorageBuffer.access == Kld::StorageAccess::ReadOnly);
			}
		}
		CHECK(ladder);
		CHECK(intervals);
	}
	// With a cascade both slots bind the caller's handles and their byte sizes.
	{
		const std::size_t cascadeBefore = writeOps(commands).size();
		pass.setCascadeBuffer(5151, 48, 5252, 1024);
		pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
			uploaded.view(mesh), ranges.front());
		const std::vector<Kld::GfxOp> ops = writeOps(commands);
		bool ladder = false;
		bool intervals = false;
		for (std::size_t index = cascadeBefore; index < ops.size(); ++index) {
			const Kld::GfxOp& op = ops[index];
			if (op.opcode != Kld::Opcode::BindStorageBuffer) {
				continue;
			}
			if (op.opt.opBindStorageBuffer.slot == 7u) {
				ladder = true;
				CHECK(op.opt.opBindStorageBuffer.buffer == 5151u);
				CHECK(op.opt.opBindStorageBuffer.size == 48u);
			}
			if (op.opt.opBindStorageBuffer.slot == 8u) {
				intervals = true;
				CHECK(op.opt.opBindStorageBuffer.buffer == 5252u);
				CHECK(op.opt.opBindStorageBuffer.size == 1024u);
			}
		}
		CHECK(ladder);
		CHECK(intervals);
	}
}

TEST_CASE("A non-skinned pass refuses a palette", "[forwardpass][skin]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const RenderTarget target = smallTarget(factory);
	UploadedSkinPalette palette(1);
	palette.recordCreate(commands);

	CHECK_THROWS(pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
							 uploaded.view(mesh), drawRangesOf(mesh).front(), palette));
}

TEST_CASE("A palette texture pass uploads the image and binds it at the palette slot",
		"[forwardpass][skin]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = skinnedLayout();
	const MeshData mesh = skinnedQuad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();
	const RenderTarget target = smallTarget(factory);

	ForwardPass pass = ForwardPass::createSkinned(factory,
			skinnedPipeline(layout, "lambert_skinned_tex.vert"), SkinPaletteForm::Matrix,
			SkinPaletteBinding::Texture);
	REQUIRE(pass.isValid());
	CHECK(pass.skinning());
	CHECK(pass.paletteForm() == SkinPaletteForm::Matrix);
	CHECK(pass.paletteBinding() == SkinPaletteBinding::Texture);

	UploadedSkinPaletteTexture palette(1);
	palette.recordCreate(commands);
	REQUIRE(palette.isValid());
	palette.palette().setJoint(0, glm::mat4(1.0f));

	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view, range,
			palette);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);

	const std::size_t update = findOp(ops, Kld::Opcode::UpdateTexture2D);
	const std::size_t passBegin = findOp(ops, Kld::Opcode::BeginRenderPass);
	std::size_t binding = ops.size();
	for (std::size_t index = 0; index < ops.size(); ++index) {
		if (ops[index].opcode == Kld::Opcode::BindTexture
			&& ops[index].opt.opBindTexture.slot == SkinPaletteTextureSlot)
			binding = index;
	}
	const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTriangles);
	REQUIRE(update < ops.size());
	REQUIRE(passBegin < ops.size());
	REQUIRE(binding < ops.size());
	REQUIRE(draw < ops.size());
	CHECK(update < passBegin); // the image update happens outside the pass
	CHECK(passBegin < binding);
	CHECK(binding < draw);
	CHECK(ops[binding].opt.opBindTexture.texture == palette.textureHandle());
	CHECK(ops[binding].opt.opBindTexture.type == Kld::TextureBindingType::Texture2D);

	// The storage-buffer form of the palette is refused by a texture pass; the payload form is
	// checked too.
	UploadedSkinPalette bufferPalette(1);
	bufferPalette.recordCreate(commands);
	REQUIRE(bufferPalette.isValid());
	CHECK_THROWS(pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
			view, range, bufferPalette));
	UploadedSkinPalette dualBuffer(1, SkinPaletteForm::DualQuaternion);
	dualBuffer.recordCreate(commands);
	UploadedSkinPaletteTexture dualTexture(1, SkinPaletteForm::DualQuaternion);
	dualTexture.recordCreate(commands);
	CHECK_THROWS(pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
			view, range, dualBuffer));
	CHECK_THROWS(pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
			view, range, dualTexture));

	// A storage-buffer pass refuses the texture form, and a dual-quaternion pass refuses a
	// matrix palette.
	ForwardPass dualPass = ForwardPass::createSkinned(factory,
			skinnedPipeline(layout, "lambert_skinned_dq.vert"),
			SkinPaletteForm::DualQuaternion, SkinPaletteBinding::StorageBuffer);
	REQUIRE(dualPass.isValid());
	CHECK(dualPass.paletteForm() == SkinPaletteForm::DualQuaternion);
	CHECK(dualPass.paletteBinding() == SkinPaletteBinding::StorageBuffer);
	CHECK_THROWS(dualPass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
			view, range, palette));
	CHECK_THROWS(dualPass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
			view, range, bufferPalette));
	dualPass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view,
			range, dualBuffer);
}

TEST_CASE("The shadow map is bound at texture slot 0, or a lit fallback is", "[forwardpass][shadow]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();
	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));

	RenderTargetDescription targetDescription;
	targetDescription.width = 32;
	targetDescription.height = 32;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);

	// A frame whose shadow block was filled by the map: the pass binds the *caller's* depth image.
	Lotte::Gfx::DirectionalShadowMapDescription shadowDescription;
	shadowDescription.resolution = 8;
	Lotte::Gfx::DirectionalShadowMap map(shadowDescription);
	RenderTargetDescription shadowTarget;
	shadowTarget.width = 8;
	shadowTarget.height = 8;
	shadowTarget.depth = true;
	const RenderTarget shadow = RenderTarget::create(factory, shadowTarget);
	FrameUniforms frame = frameFromPlusZ();
	map.applyTo(frame);
	REQUIRE(frame.shadowParameters.x == Catch::Approx(1.0f));
	CHECK(frame.lightViewProjection == map.lightViewProjection());
	CHECK(frame.shadowParameters.y == Catch::Approx(1.0f / 8.0f));

	pass.record(target, frame, Lotte::Material::SurfaceConstants {}, view, range,
				shadow.depthImage().id());
	const std::vector<Kld::GfxOp> withMap = writeOps(commands);
	const Kld::GfxOp* bind = nullptr;
	for (const Kld::GfxOp& op : withMap) {
		if (op.opcode == Kld::Opcode::BindTexture && op.opt.opBindTexture.slot == 0) {
			bind = &op;
		}
	}
	REQUIRE(bind != nullptr);
	CHECK(bind->opt.opBindTexture.texture == shadow.depthImage().id());
	CHECK(bind->opt.opBindTexture.type == Kld::TextureBindingType::Texture2D);

	// A frame without a map still binds a descriptor - a 1x1 texture holding 1.0 - because a declared
	// binding without a resource is undefined behaviour on Vulkan, not an ignored fetch.
	const std::size_t before = writeOps(commands).size();
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {}, view, range);
	const std::vector<Kld::GfxOp> withoutMap = writeOps(commands);
	const Kld::GfxOp* shadowUnit = nullptr;
	const Kld::GfxOp* baseUnit = nullptr;
	for (std::size_t at = before; at < withoutMap.size(); ++at) {
		if (withoutMap[at].opcode != Kld::Opcode::BindTexture)
			continue;
		if (withoutMap[at].opt.opBindTexture.slot == 0)
			shadowUnit = &withoutMap[at];
		else if (withoutMap[at].opt.opBindTexture.slot == 1)
			baseUnit = &withoutMap[at];
	}
	// Slot 0 carries the pass's fully-lit shadow fallback when no map is given...
	REQUIRE(shadowUnit != nullptr);
	CHECK(shadowUnit->opt.opBindTexture.texture != 0);
	CHECK(shadowUnit->opt.opBindTexture.texture != shadow.depthImage().id());
	// ...and slot 1 the material's white base colour, which is what keeps a material without a
	// texture rendering exactly as it did before the texture step.
	REQUIRE(baseUnit != nullptr);
	CHECK(baseUnit->opt.opBindTexture.texture != 0);
	CHECK(baseUnit->opt.opBindTexture.texture != shadowUnit->opt.opBindTexture.texture);
}

TEST_CASE("A graphics pipeline cache reuses equal pipelines and passes borrow its handle",
	  "[graphics][pipeline][cache]")
{
	using namespace Lotte::Gfx;
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const Pipeline pipeline = surfacePipeline(layout);
	GraphicsPipelineCache cache;
	CHECK(cache.size() == 0u);
	const Kld::HandleId first = cache.acquire(factory, "CachedForward", pipeline);
	const Kld::HandleId again = cache.acquire(factory, "CachedForwardAgain", pipeline);
	CHECK(first != 0);
	CHECK(again == first);
	CHECK(cache.size() == 1u);
	// A different pipeline content gets a distinct entry.
	Pipeline changed = pipeline;
	changed.setVertexAttributes(layout.attributes(), layout.stride() + 4u);
	const Kld::HandleId different = cache.acquire(factory, "Changed", changed);
	CHECK(different != first);
	CHECK(cache.size() == 2u);

	ForwardPass pass = ForwardPass::create(factory, pipeline, false, &cache);
	CHECK(pass.isValid());
	CHECK(pass.pipeline() != 0);
	const std::size_t afterForward = cache.size();
	ForwardPass second = ForwardPass::create(factory, pipeline, false, &cache);
	CHECK(second.pipeline() == pass.pipeline());
	CHECK(cache.size() == afterForward);
	ShadowPass shadow = ShadowPass::create(factory, pipeline, false, &cache);
	ShadowPass shadowAgain = ShadowPass::create(factory, pipeline, false, &cache);
	CHECK(shadow.isValid());
	CHECK(shadow.pipeline() != 0);
	CHECK(shadowAgain.pipeline() == shadow.pipeline());
	// The instanced shadow layout (slot 1 storage) is a distinct cache entry and reuses its own.
	ShadowPass shadowInstanced = ShadowPass::createInstanced(factory, pipeline, &cache);
	ShadowPass shadowInstancedAgain = ShadowPass::createInstanced(factory, pipeline, &cache);
	CHECK(shadowInstanced.isValid());
	CHECK(shadowInstanced.pipeline() != 0);
	CHECK(shadowInstanced.pipeline() != shadow.pipeline());
	CHECK(shadowInstancedAgain.pipeline() == shadowInstanced.pipeline());
	CHECK(cache.size() >= 5u);
}

TEST_CASE("Render state cache coalesces unchanged material fixed-function state",
	  "[graphics][pipeline][cache]")
{
	using namespace Lotte::Gfx;
	CommandBuffer commands;
	RenderStateCache cache;
	Lotte::Material::RenderState state;
	cache.record(commands, state, Kld::FrontFace::CounterClockwise);
	const std::vector<Kld::GfxOp> first = writeOps(commands);
	CHECK(first.size() == 3u);
	CHECK(first[0].opcode == Kld::Opcode::SetRasterizerState);
	CHECK(first[1].opcode == Kld::Opcode::SetDepthStencilState);
	CHECK(first[2].opcode == Kld::Opcode::SetBlendState);
	const std::size_t before = writeOps(commands).size();
	cache.record(commands, state, Kld::FrontFace::CounterClockwise);
	CHECK(writeOps(commands).size() == before);
	state.wireframe = true;
	cache.record(commands, state, Kld::FrontFace::CounterClockwise);
	CHECK(writeOps(commands).size() == before + 3u);
	cache.reset();
	CHECK_FALSE(cache.hasState());
	cache.record(commands, state, Kld::FrontFace::CounterClockwise);
	CHECK(cache.hasState());
	CHECK(writeOps(commands).size() == before + 6u);

	// Alpha-to-coverage is part of the state: it reaches the recorded blend op and the cache
	// re-records when it flips. That is the flag a masked material turns on for an MSAA target
	// (`[transparency][msaa]`).
	state.blend.alphaToCoverage = true;
	cache.record(commands, state, Kld::FrontFace::CounterClockwise);
	const std::vector<Kld::GfxOp> covered = writeOps(commands);
	CHECK(covered.size() == before + 9u);
	REQUIRE(covered.back().opcode == Kld::Opcode::SetBlendState);
	CHECK(covered.back().opt.opSetBlendState.alphaToCoverage);
	state.blend.alphaToCoverage = false;
	cache.record(commands, state, Kld::FrontFace::CounterClockwise);
	const std::vector<Kld::GfxOp> uncovered = writeOps(commands);
	CHECK(uncovered.size() == before + 12u);
	REQUIRE(uncovered.back().opcode == Kld::Opcode::SetBlendState);
	CHECK_FALSE(uncovered.back().opt.opSetBlendState.alphaToCoverage);
}

TEST_CASE("A material pipeline cache bakes the fixed-function state into the pipeline it creates",
	  "[graphics][pipeline][cache][material]")
{
	using namespace Lotte::Gfx;
	using Lotte::Material::RenderState;
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const Pipeline pipeline = surfacePipeline(layout);

	RenderState opaque;
	opaque.cull = Kld::CullMode::Back;
	opaque.depth.testEnabled = true;
	opaque.depth.writeEnabled = true;
	opaque.depth.compare = Kld::CompareOp::LessOrEqual;
	opaque.polygonOffset = true;
	opaque.polygonOffsetFactor = -1.0f;
	opaque.polygonOffsetUnits = -2.0f;
	const Kld::GraphicsPipelineState fixed =
		pipelineStateFor(opaque, Kld::FrontFace::Clockwise);
	CHECK(fixed.depthStencil.depthTestEnabled);
	CHECK(fixed.depthStencil.depthWriteEnabled);
	CHECK(fixed.depthStencil.depthCompare == Kld::CompareOp::LessOrEqual);
	CHECK_FALSE(fixed.depthStencil.stencilTestEnabled);
	CHECK(fixed.rasterizer.cullMode == Kld::CullMode::Back);
	CHECK(fixed.rasterizer.frontFace == Kld::FrontFace::Clockwise);
	CHECK(fixed.rasterizer.polygonMode == Kld::PolygonMode::Fill);
	CHECK(fixed.rasterizer.depthBiasEnabled);
	CHECK(fixed.rasterizer.depthBiasSlopeFactor == Catch::Approx(-1.0f));
	CHECK(fixed.rasterizer.depthBiasConstantFactor == Catch::Approx(-2.0f));
	CHECK_FALSE(fixed.blend.enabled);
	CHECK(fixed.blend.colorWriteMask == Kld::COLOR_WRITE_ALL);

	// The dynamic path records exactly the same three blocks: one mapping feeds both.
	CommandBuffer dynamic;
	applyMaterialState(dynamic, opaque, Kld::FrontFace::Clockwise);
	const std::vector<Kld::GfxOp> recorded = writeOps(dynamic);
	REQUIRE(recorded.size() == 3u);
	CHECK(recorded[0].opcode == Kld::Opcode::SetRasterizerState);
	CHECK(recorded[0].opt.opSetRasterizerState.depthBiasEnabled);
	CHECK(recorded[0].opt.opSetRasterizerState.depthBiasSlopeFactor
		== Catch::Approx(fixed.rasterizer.depthBiasSlopeFactor));
	CHECK(recorded[0].opt.opSetRasterizerState.cullMode == fixed.rasterizer.cullMode);
	CHECK(recorded[1].opt.opSetDepthStencilState.depthCompare
		== fixed.depthStencil.depthCompare);
	CHECK(recorded[2].opt.opSetBlendState.enabled == fixed.blend.enabled);

	MaterialPipelineCache cache;
	CHECK(cache.size() == 0u);
	const std::size_t opsBefore = writeOps(commands).size();
	const Kld::HandleId first =
		cache.acquire(factory, "MaterialOpaque", pipeline, opaque, Kld::FrontFace::Clockwise);
	const Kld::HandleId again =
		cache.acquire(factory, "MaterialOpaqueAgain", pipeline, opaque, Kld::FrontFace::Clockwise);
	CHECK(first != 0);
	CHECK(again == first);
	CHECK(cache.size() == 1u);
	// One create command for the pair, and it carries the fixed state.
	const std::vector<Kld::GfxOp> created = writeOps(commands);
	std::size_t creates = 0;
	const Kld::OpCreatePipeline* createOp = nullptr;
	for (const Kld::GfxOp& op : created) {
		if (op.opcode == Kld::Opcode::CreatePipeline && op.opt.opCreatePipeline.id == first) {
			++creates;
			createOp = &op.opt.opCreatePipeline;
		}
	}
	CHECK(created.size() > opsBefore);
	CHECK(creates == 1u);
	REQUIRE(createOp != nullptr);
	REQUIRE(createOp->state != nullptr);
	CHECK(createOp->state->depthStencil.depthCompare == Kld::CompareOp::LessOrEqual);
	CHECK(createOp->state->rasterizer.cullMode == Kld::CullMode::Back);
	CHECK(createOp->state->rasterizer.frontFace == Kld::FrontFace::Clockwise);
	CHECK(createOp->state->rasterizer.depthBiasEnabled);

	// A different material state is a different pipeline and a different cache entry.
	RenderState blended = opaque;
	blended.blend.enabled = true;
	blended.blend.srcColour = Kld::BlendFactor::SrcAlpha;
	blended.blend.dstColour = Kld::BlendFactor::OneMinusSrcAlpha;
	blended.blend.srcAlpha = Kld::BlendFactor::One;
	blended.blend.dstAlpha = Kld::BlendFactor::OneMinusSrcAlpha;
	const Kld::HandleId blendedId =
		cache.acquire(factory, "MaterialBlended", pipeline, blended, Kld::FrontFace::Clockwise);
	CHECK(blendedId != first);
	CHECK(cache.size() == 2u);
	// The front face is part of the state a backend's rasterizer object carries.
	const Kld::HandleId flipped =
		cache.acquire(factory, "MaterialFlipped", pipeline, opaque, Kld::FrontFace::CounterClockwise);
	CHECK(flipped != first);
	CHECK(flipped != blendedId);
	CHECK(cache.size() == 3u);
	// The state hash separates states that differ in one field; equal states hash equal.
	CHECK(pipelineStateHash(fixed)
		== pipelineStateHash(pipelineStateFor(opaque, Kld::FrontFace::Clockwise)));
	CHECK(pipelineStateHash(fixed)
		!= pipelineStateHash(pipelineStateFor(blended, Kld::FrontFace::Clockwise)));
	RenderState otherBias = opaque;
	otherBias.polygonOffsetUnits = -3.0f;
	CHECK(pipelineStateHash(fixed)
		!= pipelineStateHash(pipelineStateFor(otherBias, Kld::FrontFace::Clockwise)));
	RenderState wireframe = opaque;
	wireframe.wireframe = true;
	CHECK(pipelineStateHash(fixed)
		!= pipelineStateHash(pipelineStateFor(wireframe, Kld::FrontFace::Clockwise)));
	// A precomputed state enters the same table: the acquire goes through `pipelineStateFor`.
	CHECK(cache.acquireFixed(factory, "MaterialFixed", pipeline, fixed) == first);
}

TEST_CASE("A forward pass binds the state-baked pipeline a material cache hands it",
	  "[graphics][pipeline][cache][forwardpass][material]")
{
	using namespace Lotte::Gfx;
	using Lotte::Material::RenderState;
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const Pipeline pipeline = surfacePipeline(layout);
	ForwardPass pass = ForwardPass::create(factory, pipeline);
	REQUIRE(pass.isValid());
	const Kld::HandleId ownPipeline = pass.pipeline();
	CHECK(ownPipeline != 0);

	RenderState state;
	state.depth.testEnabled = true;
	state.depth.writeEnabled = true;
	state.cull = Kld::CullMode::Back;
	MaterialPipelineCache cache;
	const Kld::HandleId baked =
		pass.setRenderState(cache, state, Kld::FrontFace::CounterClockwise);
	CHECK(baked != 0);
	CHECK(baked != ownPipeline);
	CHECK(pass.pipeline() == baked);
	CHECK(cache.size() == 1u);
	// The same state is the same handle and no second pipeline.
	CHECK(pass.setRenderState(cache, state, Kld::FrontFace::CounterClockwise) == baked);
	CHECK(cache.size() == 1u);
	state.wireframe = true;
	const Kld::HandleId wireframe =
		pass.setRenderState(cache, state, Kld::FrontFace::CounterClockwise);
	CHECK(wireframe != baked);
	CHECK(cache.size() == 2u);
	// Clearing returns the pass to the pipeline it was built with.
	pass.clearRenderState();
	CHECK(pass.pipeline() == ownPipeline);
}

TEST_CASE("Material height scale reaches the forward surface block and height slot",
	  "[material][height]")
{
	using namespace Lotte::Gfx;
	Lotte::Material::MaterialDescription material;
	material.heightScale = 0.05f;
	material.parallaxSilhouetteClip = true;
	material.parallaxCurvedHorizon = true;
	material.parallaxCurvature = glm::vec2(0.25f, -0.5f);
	material.parallaxSelfShadow = 0.75f;
	material.parallaxSteps = 32u;
	const MaterialSurfaceUniforms uniforms = materialSurfaceUniforms(material);
	CHECK(uniforms.surface.w == Catch::Approx(0.05f));
	CHECK(uniforms.parallax.x == Catch::Approx(1.0f));
	CHECK(uniforms.parallax.y == Catch::Approx(1.0f));
	CHECK(uniforms.parallax.z == Catch::Approx(0.75f));
	CHECK(uniforms.parallax.w == Catch::Approx(32.0f));
	CHECK(uniforms.curvature.x == Catch::Approx(0.25f));
	CHECK(uniforms.curvature.y == Catch::Approx(-0.5f));
	CHECK(sizeof(MaterialSurfaceUniforms) == 880u);
}

TEST_CASE("Material samplers resolve per binding into the 16 forward sampler channels",
	  "[forwardpass][sampler]")
{
	using namespace Lotte::Gfx;
	using Lotte::Material::SamplerDescription;
	using Lotte::Material::TextureSlot;
	Lotte::Material::MaterialDescription material;
	SamplerDescription base;
	base.filtering = Kld::SamplerFiltering::NEAREST;
	base.wrapS = Kld::SamplerWrapping::CLAMP_TO_EDGE;
	base.wrapT = Kld::SamplerWrapping::CLAMP_TO_EDGE;
	material.textures[static_cast<std::size_t>(TextureSlot::BaseColour)].texture = 0;
	material.textures[static_cast<std::size_t>(TextureSlot::BaseColour)].sampler = base;
	material.textures[static_cast<std::size_t>(TextureSlot::Normal)].texture = 0;
	SamplerDescription normal;
	normal.filtering = Kld::SamplerFiltering::LINEAR;
	normal.wrapS = Kld::SamplerWrapping::MIRRORED_REPEAT;
	normal.wrapT = Kld::SamplerWrapping::MIRRORED_REPEAT;
	material.textures[static_cast<std::size_t>(TextureSlot::Normal)].sampler = normal;
	material.textures[static_cast<std::size_t>(TextureSlot::Detail)].texture = 0;
	SamplerDescription detail;
	detail.filtering = Kld::SamplerFiltering::NEAREST;
	detail.wrapS = Kld::SamplerWrapping::REPEAT;
	detail.wrapT = Kld::SamplerWrapping::REPEAT;
	detail.lodBias = -0.5f;
	material.textures[static_cast<std::size_t>(TextureSlot::Detail)].sampler = detail;
	// A family channel resolves from the first bound slot in it: clearcoat wins over roughness.
	SamplerDescription clearcoat;
	clearcoat.filtering = Kld::SamplerFiltering::LINEAR;
	clearcoat.wrapS = Kld::SamplerWrapping::CLAMP_TO_BORDER;
	clearcoat.wrapT = Kld::SamplerWrapping::CLAMP_TO_BORDER;
	material.textures[static_cast<std::size_t>(TextureSlot::Clearcoat)].texture = 0;
	material.textures[static_cast<std::size_t>(TextureSlot::Clearcoat)].sampler = clearcoat;
	material.textures[static_cast<std::size_t>(TextureSlot::ClearcoatRoughness)].texture = 1;
	material.textures[static_cast<std::size_t>(TextureSlot::ClearcoatRoughness)].sampler = normal;

	CHECK(forwardSamplerSlotFor(TextureSlot::BaseColour) == 1u);
	CHECK(forwardSamplerSlotFor(TextureSlot::Normal) == 3u);
	CHECK(forwardSamplerSlotFor(TextureSlot::ClearcoatRoughness) == 7u);
	CHECK(forwardSamplerSlotFor(TextureSlot::Detail) == 13u);
	CHECK(forwardSamplerSlotFor(TextureSlot::Macro) == 14u);
	CHECK(forwardSamplerSlotFor(TextureSlot::HeightMap) == 15u);
	CHECK(forwardSamplerSlotFor(TextureSlot::Ambient) == 0u);
	CHECK(forwardSamplerSlotFor(TextureSlot::Unknown) == 0u);

	const MaterialSamplerDescriptions descriptions = materialSamplerDescriptions(material);
	CHECK(descriptions.slots[0] == Lotte::Material::defaultSampler);
	CHECK(descriptions.slots[1] == base);
	CHECK(descriptions.slots[2] == Lotte::Material::defaultSampler);
	CHECK(descriptions.slots[3] == normal);
	CHECK(descriptions.slots[6] == Lotte::Material::defaultSampler);
	CHECK(descriptions.slots[7] == clearcoat);
	CHECK(descriptions.slots[13] == detail);
	CHECK(descriptions.slots[14] == Lotte::Material::defaultSampler);
	CHECK(descriptions.slots[15] == Lotte::Material::defaultSampler);

	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	REQUIRE(!ranges.empty());
	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	const RenderTarget target = smallTarget(factory);
	const std::size_t before = writeOps(commands).size();
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
		uploaded.view(mesh), ranges.front(), std::array<Kld::HandleId, 3>{},
		MaterialTextureHandles{}, descriptions);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);

	std::vector<Kld::OpCreateSampler> created;
	for (std::size_t index = before; index < ops.size(); ++index) {
		if (ops[index].opcode == Kld::Opcode::CreateSampler) {
			created.push_back(ops[index].opt.opCreateSampler);
		}
	}
	REQUIRE(created.size() == 4u);
	const auto handleFor = [&](const SamplerDescription& description) -> Kld::HandleId {
		for (const Kld::OpCreateSampler& sampler : created) {
			if (sampler.filtering == description.filtering
				&& sampler.wrapping[0] == description.wrapS
				&& sampler.wrapping[1] == description.wrapT
				&& sampler.wrapping[2] == description.wrapR
				&& sampler.maxAnisotropy == description.maxAnisotropy
				&& sampler.lodBias == description.lodBias) {
				return sampler.id;
			}
		}
		return 0;
	};
	const Kld::HandleId baseHandle = handleFor(base);
	const Kld::HandleId normalHandle = handleFor(normal);
	const Kld::HandleId detailHandle = handleFor(detail);
	const Kld::HandleId clearcoatHandle = handleFor(clearcoat);
	REQUIRE(baseHandle != 0);
	REQUIRE(normalHandle != 0);
	REQUIRE(detailHandle != 0);
	REQUIRE(clearcoatHandle != 0);

	std::array<Kld::HandleId, ForwardPassSamplerSlotLimit> bound {};
	std::array<std::uint32_t, ForwardPassSamplerSlotLimit> bindCount {};
	bool insidePass = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BeginRenderPass) {
			insidePass = true;
			continue;
		}
		if (op.opcode == Kld::Opcode::EndRenderPass) {
			break;
		}
		if (!insidePass || op.opcode != Kld::Opcode::BindSampler) {
			continue;
		}
		const std::uint32_t slot = op.opt.opBindSampler.slot;
		if (slot < ForwardPassSamplerSlotLimit) {
			bound[slot] = op.opt.opBindSampler.sampler;
			++bindCount[slot];
		}
	}
	for (std::uint32_t slot = 0; slot < ForwardPassSamplerSlotLimit; ++slot) {
		CHECK(bindCount[slot] == 1u);
	}
	CHECK(bound[1] == baseHandle);
	CHECK(bound[3] == normalHandle);
	CHECK(bound[7] == clearcoatHandle);
	CHECK(bound[13] == detailHandle);
	// Default channels share the pass's default material sampler; channel 6 is environment.
	CHECK(bound[2] == bound[4]);
	CHECK(bound[2] == bound[5]);
	CHECK(bound[2] == bound[14]);
	CHECK(bound[0] != 0);
	CHECK(bound[6] != 0);
}

TEST_CASE("A morphing forward pass declares and binds the morph target blocks",
	"[forwardpass][morph]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const Lotte::Gfx::EmbeddedShader& vertex =
		Lotte::Gfx::embeddedShader("lambert_morph.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	const Pipeline pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
		ShaderBinary(fragment.stage, fragment.wordSpan()) },
		layout.attributes(), layout.stride());
	ForwardPass pass = ForwardPass::createMorphed(factory, pipeline);
	REQUIRE(pass.isValid());
	CHECK(pass.morphing());

	const std::vector<Kld::GfxOp> createOps = writeOps(commands);
	const std::size_t create = findOp(createOps, Kld::Opcode::CreatePipeline);
	REQUIRE(create < createOps.size());
	const Kld::OpCreatePipeline& op = createOps[create].opt.opCreatePipeline;
	REQUIRE(op.bindingLayout != nullptr);
	REQUIRE(op.bindingLayout->uniformBufferCount == 7u);
	CHECK(op.bindingLayout->uniformBuffers[6].slot == 5u);
	CHECK(op.bindingLayout->uniformBuffers[6].size
		  == sizeof(Lotte::Gfx::MorphUniforms));
	CHECK(op.bindingLayout->uniformBuffers[6].stages == Kld::ShaderStage::Vertex);
	// 0..6 plus the cascade read-out at 7 and 8.
	REQUIRE(op.bindingLayout->storageBufferCount == 9u);
	CHECK(op.bindingLayout->storageBuffers[6].slot == 6u);
	CHECK(op.bindingLayout->storageBuffers[6].stages == Kld::ShaderStage::Vertex);

	MorphTargetSet morphSet;
	morphSet.setVertexCount(4);
	MorphTarget morphTarget;
	morphTarget.positions = { glm::fvec3(0.1f, 0.0f, 0.0f), glm::fvec3(0.0f, 0.1f, 0.0f),
		glm::fvec3(0.0f, 0.0f, 0.1f), glm::fvec3(0.1f, 0.1f, 0.0f) };
	REQUIRE(morphSet.addTarget(morphTarget));
	morphSet.setWeight(0, 0.5f);
	UploadedMorphTargets uploadedMorph = UploadedMorphTargets::create(factory, morphSet);
	REQUIRE(uploadedMorph.isValid());
	pass.setMorphTargets(&uploadedMorph);

	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	const RenderTarget target = smallTarget(factory);
	pass.record(target, frameFromPlusZ(), Lotte::Material::SurfaceConstants {},
		uploaded.view(mesh), ranges.front());
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	bool morphUniform = false;
	bool morphStorage = false;
	for (const Kld::GfxOp& recorded : ops) {
		if (recorded.opcode == Kld::Opcode::BindUniformBuffer
			&& recorded.opt.opBindUniformBuffer.slot == 5u
			&& recorded.opt.opBindUniformBuffer.size == sizeof(Lotte::Gfx::MorphUniforms))
			morphUniform = true;
		if (recorded.opcode == Kld::Opcode::BindStorageBuffer
			&& recorded.opt.opBindStorageBuffer.slot == 6u
			&& recorded.opt.opBindStorageBuffer.buffer == uploadedMorph.handle())
			morphStorage = true;
	}
	CHECK(morphUniform);
	CHECK(morphStorage);
	CHECK(pass.morphBuffer() == uploadedMorph.handle());
}

TEST_CASE("ForwardPass::recordBatch emits one render pass and deduplicates state",
	"[forwardpass][batch]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	const Pipeline pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
		ShaderBinary(fragment.stage, fragment.wordSpan()) },
		layout.attributes(), layout.stride());
	ForwardPass pass = ForwardPass::create(factory, pipeline);
	REQUIRE(pass.isValid());

	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	const RenderTarget target = smallTarget(factory);

	Lotte::Material::SurfaceConstants surfaceA {};
	surfaceA.baseColour = glm::fvec4(1.0f, 0.0f, 0.0f, 1.0f);
	Lotte::Material::SurfaceConstants surfaceB {};
	surfaceB.baseColour = glm::fvec4(0.0f, 1.0f, 0.0f, 1.0f);

	std::array<ForwardPass::BatchDraw, 3> draws {};
	for (auto& d : draws) {
		d.mesh = uploaded.view(mesh);
		d.range = ranges.front();
	}
	draws[0].surface = surfaceA;
	draws[1].surface = surfaceA;
	draws[2].surface = surfaceB;

	const std::size_t beforeFirst = writeOps(commands).size();
	pass.recordBatch(target, frameFromPlusZ(), draws, {});
	const std::vector<Kld::GfxOp> ops1 = writeOps(commands);
	std::size_t begins = 0, ends = 0, drawsIssued = 0, bindsPipe = 0, bindsTex = 0;
	Kld::HandleId surfaceBuf1 = 0;
	for (std::size_t i = beforeFirst; i < ops1.size(); ++i) {
		const Kld::GfxOp& op = ops1[i];
		if (op.opcode == Kld::Opcode::BeginRenderPass) ++begins;
		if (op.opcode == Kld::Opcode::EndRenderPass) ++ends;
		if (op.opcode == Kld::Opcode::DrawIndexedTriangles) ++drawsIssued;
		if (op.opcode == Kld::Opcode::BindPipeline) ++bindsPipe;
		if (op.opcode == Kld::Opcode::BindTexture) ++bindsTex;
		if (op.opcode == Kld::Opcode::BindUniformBuffer
			&& op.opt.opBindUniformBuffer.slot == 1u && surfaceBuf1 == 0) {
			surfaceBuf1 = op.opt.opBindUniformBuffer.buffer;
		}
	}
	CHECK(begins == 1u);
	CHECK(ends == 1u);
	CHECK(drawsIssued == 3u);
	CHECK(bindsPipe == 1u);
	CHECK(bindsTex == ForwardPassSampledTextureSlotCount); // all 32 slots bound once, zero rebinds
	CHECK(surfaceBuf1 != 0u);

	// Calls 2..6 rotate through distinct ring slots; call 7 wraps around and reuses slot 0.
	const auto findSurfaceBuf = [&](std::size_t from) {
		const std::vector<Kld::GfxOp> opsN = writeOps(commands);
		for (std::size_t i = from; i < opsN.size(); ++i) {
			if (opsN[i].opcode == Kld::Opcode::BindUniformBuffer
				&& opsN[i].opt.opBindUniformBuffer.slot == 1u) {
				return opsN[i].opt.opBindUniformBuffer.buffer;
			}
		}
		return Kld::HandleId{ 0u };
	};
	std::array<Kld::HandleId, 6> ringBuffers {};
	ringBuffers[0] = surfaceBuf1;
	for (std::size_t slot = 1u; slot < ringBuffers.size(); ++slot) {
		const std::size_t beforeCall = writeOps(commands).size();
		pass.recordBatch(target, frameFromPlusZ(), draws, {});
		ringBuffers[slot] = findSurfaceBuf(beforeCall);
		CHECK(ringBuffers[slot] != 0u);
		for (std::size_t prev = 0u; prev < slot; ++prev) {
			CHECK(ringBuffers[slot] != ringBuffers[prev]);
		}
	}

	const std::size_t beforeWrap = writeOps(commands).size();
	pass.recordBatch(target, frameFromPlusZ(), draws, {});
	const std::vector<Kld::GfxOp> opsWrap = writeOps(commands);
	bool reusedViaUpdate = false;
	for (std::size_t i = beforeWrap; i < opsWrap.size(); ++i) {
		const Kld::GfxOp& op = opsWrap[i];
		if (op.opcode == Kld::Opcode::UpdateBufferObject
			&& op.opt.opUpdateBufferObject.id == surfaceBuf1) {
			reusedViaUpdate = true;
		}
	}
	CHECK(reusedViaUpdate);
}

TEST_CASE("Material stencil state maps through pipelineStateFor, caches, and RenderStateCache",
		"[forwardpass][stencil][material]")
{
	Lotte::Material::RenderState base;
	Lotte::Material::RenderState maskWrite = base;
	maskWrite.stencil.enabled = true;
	maskWrite.stencil.front.compare = Kld::CompareOp::AlwaysPass;
	maskWrite.stencil.front.passOp = Kld::StencilOp::Replace;
	maskWrite.stencil.front.reference = 1u;
	maskWrite.stencil.front.writeMask = 0xFFu;
	maskWrite.stencil.back = maskWrite.stencil.front;

	Lotte::Material::RenderState maskTest = maskWrite;
	maskTest.stencil.front.compare = Kld::CompareOp::Equal;
	maskTest.stencil.front.passOp = Kld::StencilOp::Keep;
	maskTest.stencil.front.writeMask = 0u;
	maskTest.stencil.back = maskTest.stencil.front;

	const Kld::GraphicsPipelineState baseFixed = pipelineStateFor(base, Kld::FrontFace::CounterClockwise);
	const Kld::GraphicsPipelineState writeFixed = pipelineStateFor(maskWrite, Kld::FrontFace::CounterClockwise);
	const Kld::GraphicsPipelineState testFixed = pipelineStateFor(maskTest, Kld::FrontFace::CounterClockwise);
	CHECK_FALSE(baseFixed.depthStencil.stencilTestEnabled);
	CHECK(writeFixed.depthStencil.stencilTestEnabled);
	CHECK(writeFixed.depthStencil.front.passOp == Kld::StencilOp::Replace);
	CHECK(writeFixed.depthStencil.front.compareOp == Kld::CompareOp::AlwaysPass);
	CHECK(writeFixed.depthStencil.front.reference == 1u);
	CHECK(writeFixed.depthStencil.back.reference == 1u);
	CHECK(pipelineStateHash(baseFixed) != pipelineStateHash(writeFixed));
	CHECK(pipelineStateHash(writeFixed) != pipelineStateHash(testFixed));

	// RenderStateCache emits on first record, coalesces identical state, and re-emits on stencil change.
	CommandBuffer commands;
	RenderStateCache stateCache;
	stateCache.record(commands, maskWrite, Kld::FrontFace::CounterClockwise);
	const std::size_t afterFirst = writeOps(commands).size();
	stateCache.record(commands, maskWrite, Kld::FrontFace::CounterClockwise);
	CHECK(writeOps(commands).size() == afterFirst);
	stateCache.record(commands, maskTest, Kld::FrontFace::CounterClockwise);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(ops.size() > afterFirst);
	bool sawEqualOp = false;
	for (std::size_t i = afterFirst; i < ops.size(); ++i) {
		if (ops[i].opcode == Kld::Opcode::SetDepthStencilState
			&& ops[i].opt.opSetDepthStencilState.stencilTestEnabled
			&& ops[i].opt.opSetDepthStencilState.front.compareOp == Kld::CompareOp::Equal) {
			sawEqualOp = true;
		}
	}
	CHECK(sawEqualOp);

	// MaterialPipelineCache creates distinct pipelines for distinct stencil states.
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const Pipeline pipe = surfacePipeline(layout);
	MaterialPipelineCache psoCache;
	const Kld::HandleId writePso = psoCache.acquire(factory, "StencilWrite", pipe, maskWrite,
		Kld::FrontFace::CounterClockwise);
	const Kld::HandleId testPso = psoCache.acquire(factory, "StencilTest", pipe, maskTest,
		Kld::FrontFace::CounterClockwise);
	const Kld::HandleId writePsoAgain = psoCache.acquire(factory, "StencilWrite", pipe, maskWrite,
		Kld::FrontFace::CounterClockwise);
	CHECK(writePso != testPso);
	CHECK(writePso == writePsoAgain);
	CHECK(psoCache.size() == 2u);
}

TEST_CASE("ForwardPass prepareBatch and recordPreparedBatch compose multiple batches inside one pass",
		"[forwardpass][stencil][batch]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = quadLayout();
	const MeshData mesh = quad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	REQUIRE(ranges.size() == 1);
	const MeshDrawRange range = ranges.front();
	ForwardPass pass = ForwardPass::create(factory, surfacePipeline(layout));
	REQUIRE(pass.isValid());

	RenderTargetDescription desc;
	desc.width = 64;
	desc.height = 32;
	desc.depthFormat = Kld::TextureFormat::DEPTH24_STENCIL8;
	const RenderTarget target = RenderTarget::create(factory, desc);
	REQUIRE(target.hasStencil());

	MaterialPipelineCache psoCache;
	ForwardPass::BatchDraw maskDraw;
	maskDraw.mesh = view;
	maskDraw.range = range;
	maskDraw.pipelineCache = &psoCache;
	maskDraw.state.stencil.enabled = true;
	maskDraw.state.stencil.front.compare = Kld::CompareOp::AlwaysPass;
	maskDraw.state.stencil.front.passOp = Kld::StencilOp::Replace;
	maskDraw.state.stencil.front.reference = 1u;
	maskDraw.state.stencil.back = maskDraw.state.stencil.front;

	ForwardPass::BatchDraw interiorDraw = maskDraw;
	interiorDraw.state.stencil.front.compare = Kld::CompareOp::Equal;
	interiorDraw.state.stencil.front.passOp = Kld::StencilOp::Keep;
	interiorDraw.state.stencil.front.writeMask = 0u;
	interiorDraw.state.stencil.back = interiorDraw.state.stencil.front;

	FrameUniforms exteriorFrame = frameFromPlusZ();
	FrameUniforms interiorFrame = frameFromPlusZ();
	interiorFrame.cameraPosition = glm::fvec4(10.0f, 0.0f, 0.0f, 0.0f);

	const std::array<ForwardPass::BatchDraw, 1> maskSpan { maskDraw };
	const std::array<ForwardPass::BatchDraw, 1> interiorSpan { interiorDraw };

	// Empty prepared batch reports empty and emits nothing.
	const ForwardPass::PreparedBatch emptyBatch = pass.prepareBatch(target, exteriorFrame, {}, {});
	CHECK(emptyBatch.empty());
	CHECK(emptyBatch.drawCount() == 0u);

	ForwardPass::PreparedBatch maskBatch = pass.prepareBatch(target, exteriorFrame, maskSpan, {});
	ForwardPass::PreparedBatch interiorBatch = pass.prepareBatch(target, interiorFrame, interiorSpan, {});
	REQUIRE(maskBatch.drawCount() == 1u);
	REQUIRE(interiorBatch.drawCount() == 1u);

	// Open ONE render pass and record both prepared batches inside it.
	const std::size_t passStart = writeOps(commands).size();
	{
		RenderPassOptions options;
		options.clearColor = true;
		options.clearDepth = true;
		options.clearStencil = true;
		RenderPassScope scope = target.beginPass(commands, options);
		pass.recordPreparedBatch(target, emptyBatch, true);
		pass.recordPreparedBatch(target, maskBatch, true);
		pass.recordPreparedBatch(target, interiorBatch, false);
	}
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	std::size_t begins = 0, ends = 0, draws = 0, viewports = 0, forbidden = 0;
	for (std::size_t i = passStart; i < ops.size(); ++i) {
		switch (ops[i].opcode) {
			case Kld::Opcode::BeginRenderPass: ++begins; break;
			case Kld::Opcode::EndRenderPass: ++ends; break;
			case Kld::Opcode::DrawIndexedTriangles: ++draws; break;
			case Kld::Opcode::SetViewport: ++viewports; break;
			case Kld::Opcode::CreateBufferObject:
			case Kld::Opcode::UpdateBufferObject:
			case Kld::Opcode::CreateTexture2D:
			case Kld::Opcode::CreateSampler:
			case Kld::Opcode::CreatePipeline:
				++forbidden;
				break;
			default: break;
		}
	}
	CHECK(begins == 1u);
	CHECK(ends == 1u);
	CHECK(draws == 2u);
	CHECK(viewports == 1u); // second call passed setViewport = false
	CHECK(forbidden == 0u);

	// Empty recordBatch with clearStencil = true still opens the clear pass.
	const std::size_t clearStart = writeOps(commands).size();
	RenderPassOptions stencilClearOnly;
	stencilClearOnly.clearColor = false;
	stencilClearOnly.clearDepth = false;
	stencilClearOnly.clearStencil = true;
	pass.recordBatch(target, exteriorFrame, {}, {}, stencilClearOnly);
	const std::vector<Kld::GfxOp> clearOps = writeOps(commands);
	std::size_t clearBegins = 0;
	for (std::size_t i = clearStart; i < clearOps.size(); ++i) {
		if (clearOps[i].opcode == Kld::Opcode::BeginRenderPass) ++clearBegins;
	}
	CHECK(clearBegins == 1u);
}

TEST_CASE("isCorePbrEligible ignores unbound default detail/macro settings",
		  "[forwardpass][material]")
{
	FrameUniforms frame {};
	frame.shadowParameters = glm::fvec4(1.0f, 1.0f / 1024.0f, 0.001f, 0.002f);
	frame.shadowAtlas = glm::fvec4(2.0f, 2.0f, 0.0f, 0.0f);
	frame.shadowCascadeSplits = glm::fvec4(10.0f, 30.0f, 3.0f, 0.1f);
	Lotte::Material::SurfaceConstants surface {};
	const MaterialSurfaceUniforms defaultMat =
		materialSurfaceUniforms(Lotte::Material::MaterialDescription {});
	MaterialTextureHandles textures {};

	// Default `DetailSettings` has strength=0.5 and quality=Full, so without a bound detail
	// texture it must still qualify for the lean Core-PBR shader.
	CHECK(isCorePbrEligible(frame, surface, defaultMat, textures, false));

	// Binding a detail texture or enabling clearcoat routes to the full uber-shader.
	MaterialTextureHandles withDetail = textures;
	withDetail.detail = 42u;
	CHECK_FALSE(isCorePbrEligible(frame, surface, defaultMat, withDetail, false));

	MaterialSurfaceUniforms coated = defaultMat;
	coated.clearcoat.x = 0.5f;
	CHECK_FALSE(isCorePbrEligible(frame, surface, coated, textures, false));

	// Non-identity UV transforms on core slots remain Core-PBR eligible (`uvForFast`).
	MaterialSurfaceUniforms transformed = defaultMat;
	transformed.uvRow0[0] = glm::fvec4(2.0f, 0.0f, 0.5f, 1.0f);
	CHECK(isCorePbrEligible(frame, surface, transformed, textures, false));
}

