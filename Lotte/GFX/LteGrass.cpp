#include <Lotte/GFX/LteGrass.hpp>
#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>
#include <vector>

namespace Lotte {
namespace Gfx {
namespace {

/// @brief The three channels the blade meshes and the grass shaders share.
VertexLayout grassVertexLayout()
{
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::TexCoord0)
		.build();
}

/// @brief A strip of @p steps quads: root at `y = 0`, tip at `y = 1`, `uv.y` = height fraction.
MeshData grassStrip(std::uint32_t steps, float rootWidth, float tipWidth)
{
	MeshData mesh { grassVertexLayout() };
	const float normal[3] { 0.0f, 0.0f, 1.0f };
	for (std::uint32_t step = 0; step <= steps; ++step) {
		const float t = float(step) / float(steps);
		const float halfWidth = 0.5f * (rootWidth + (tipWidth - rootWidth) * t);
		const float positions[2][3] { { -halfWidth, t, 0.0f }, { halfWidth, t, 0.0f } };
		const float uvs[2][2] { { 0.0f, t }, { 1.0f, t } };
		for (int side = 0; side < 2; ++side) {
			const std::uint32_t index = mesh.pushVertex();
			(void)mesh.setVertexChannel(index, VertexChannel::Position, positions[side]);
			(void)mesh.setVertexChannel(index, VertexChannel::Normal, normal);
			(void)mesh.setVertexChannel(index, VertexChannel::TexCoord0, uvs[side]);
		}
	}
	mesh.openSubmesh();
	std::vector<std::uint32_t> indices;
	indices.reserve(std::size_t(steps) * 6u);
	for (std::uint32_t step = 0; step < steps; ++step) {
		const std::uint32_t base = step * 2u;
		indices.push_back(base + 0u);
		indices.push_back(base + 1u);
		indices.push_back(base + 2u);
		indices.push_back(base + 1u);
		indices.push_back(base + 3u);
		indices.push_back(base + 2u);
	}
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

} // namespace

MeshData grassBladeMesh(std::uint32_t segments)
{
	return grassStrip(std::max(segments, 1u), 0.12f, 0.02f);
}

MeshData grassQuadMesh()
{
	return grassStrip(1u, 0.12f, 0.12f);
}

/// @brief `grass_scatter.comp.hlsl`'s GrassSettings, member for member (48 bytes).
struct GrassScatterPass::SettingsBlock {
	glm::uvec4 dimensions { 0u };  ///< x dimension, y seed, z/w reserved
	glm::fvec4 layout { 0.0f };    ///< x cell, y jitter (world units), z minScale, w maxScale
	glm::fvec4 placement { 0.0f }; ///< x extent, y heightBias, z heightRange, w reserved
};

namespace {

/// @brief Heap layout block: the scatter create op keeps pointers into it until submission.
struct ScatterLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 48, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageBufferBindingLayout, 1> storage { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

GrassScatterPass::GrassScatterPass() = default;
GrassScatterPass::~GrassScatterPass() = default;
GrassScatterPass::GrassScatterPass(GrassScatterPass&&) noexcept = default;
GrassScatterPass& GrassScatterPass::operator=(GrassScatterPass&&) noexcept = default;

GrassScatterPass GrassScatterPass::create(ResourceFactory& factory, std::uint32_t maxInstances)
{
	if (maxInstances == 0) {
		throw std::invalid_argument("GrassScatterPass: maxInstances must be non-zero");
	}
	static_assert(sizeof(SettingsBlock) == 48,
		"the scatter settings block must stay one 48-byte uniform block");
	GrassScatterPass pass;
	pass.factory_ = &factory;
	pass.capacity_ = maxInstances;
	pass.settingsData_ = std::make_shared<SettingsBlock>();

	auto layout = std::make_shared<ScatterLayout>();
	layout->shader = embeddedShader("grass_scatter.comp").descriptor();
	layout->storage[0].size =
		maxInstances * static_cast<std::uint32_t>(sizeof(GrassInstance));
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 1u;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1u;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1u;
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = 1u;
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteGrassScatter", &layout->shader,
		&layout->binding);
	pass.instances_ = factory.createBuffer(layout->storage[0].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settingsBuffer_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(SettingsBlock)),
		Kld::BUFFER_USAGE_UNIFORM, pass.settingsData_.get(), pass.settingsData_);
	pass.heightSampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);
	return pass;
}

bool GrassScatterPass::isValid() const noexcept
{
	return factory_ != nullptr && pipeline_.id() != 0 && instances_.id() != 0;
}

void GrassScatterPass::record(const GrassFieldSettings& settings, Kld::HandleId heightTexture)
{
	if (!isValid()) {
		throw std::logic_error("GrassScatterPass: the pass is invalid");
	}
	const std::uint32_t dimension = std::max(settings.dimension, 1u);
	const std::uint32_t count = dimension * dimension;
	settings_ = settings;
	count_ = count;
	if (count > capacity_) {
		// Grow the storage buffer and rebuild the pipeline: its binding layout declares the
		// storage range, and a larger field must re-declare it.
		capacity_ = count;
		auto layout = std::make_shared<ScatterLayout>();
		layout->shader = embeddedShader("grass_scatter.comp").descriptor();
		layout->storage[0].size =
			capacity_ * static_cast<std::uint32_t>(sizeof(GrassInstance));
		layout->binding.sampledTextures = layout->textures.data();
		layout->binding.sampledTextureCount = 1u;
		layout->binding.samplers = layout->samplers.data();
		layout->binding.samplerCount = 1u;
		layout->binding.uniformBuffers = layout->uniforms.data();
		layout->binding.uniformBufferCount = 1u;
		layout->binding.storageBuffers = layout->storage.data();
		layout->binding.storageBufferCount = 1u;
		factory_->retain(layout);
		pipeline_ = factory_->createComputePipeline("LotteGrassScatter", &layout->shader,
			&layout->binding);
		instances_ = factory_->createBuffer(layout->storage[0].size, Kld::BUFFER_USAGE_STORAGE);
	}

	const float cell = std::max(settings.cellSize, 0.0f) * std::max(settings.scale, 0.0f);
	settingsData_->dimensions = glm::uvec4(dimension, settings.seed, 0u, 0u);
	settingsData_->layout = glm::fvec4(cell, std::max(settings.jitter, 0.0f) * cell,
		std::min(settings.minScale, settings.maxScale),
		std::max(settings.minScale, settings.maxScale));
	settingsData_->placement = glm::fvec4(grassFieldExtent(settings), settings.heightBias, 1.0f,
		0.0f);
	settingsBuffer_.update(0, static_cast<std::uint32_t>(sizeof(SettingsBlock)),
		settingsData_.get());

	Kld::HandleId height = heightTexture;
	if (height == 0) {
		if (!heightFallback_) {
			heightFallback_.emplace(factory_->createTexture2D(
				Kld::TextureFormat::R32F, 1, 1, zeroHeight_.data()));
		}
		height = heightFallback_->id();
	}

	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, height, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, heightSampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, settingsBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(SettingsBlock)) } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, instances_.id(), 0,
			count * static_cast<std::uint32_t>(sizeof(GrassInstance)),
			Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groups = std::max((count + 63u) / 64u, 1u);
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groups, 1u, 1u } } });
}

/// @brief `grass_common.hlsl`'s GrassConstants, member for member (80 bytes).
struct GrassDraw::Constants {
	glm::fvec4 wind { 0.0f };    ///< x time, y windStrength, z windFrequency, w unused
	glm::fvec4 field { 0.0f };   ///< x fieldMinX, y fieldMinZ, z extent, w chunkSize
	glm::fvec4 lod { 0.0f };     ///< x lodDistance, y farLodPass, z/w unused
	glm::uvec4 counts { 0u };    ///< x chunkCount, y instanceCount, z seed, w unused
	glm::fvec4 colour { 1.0f };  ///< rgb blade tint multiplier, a unused
};

namespace {

/// @brief Heap layout block: the grass draw create op keeps pointers into it until submission.
struct GrassDrawLayout {
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
	std::vector<Kld::AttributeDescriptor> attributes;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 5> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 1, 80u, Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, 80u, Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 2,
			static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	/// Slot 0 the scatter instances; slots 1 and 2 the near/far compact instance lists.
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
		Kld::StorageBufferBindingLayout { 1, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
		Kld::StorageBufferBindingLayout { 2, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Heap layout block of the vote (`grass_cull.comp`).
struct GrassCullLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 4> storage { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 3, 0, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Heap layout block of the scan/scatter (`grass_compact.comp`).
struct GrassCompactLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 6> storage { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 0, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 0, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 3, 20, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 4, 20, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 5, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Heap layout block of the depth-only shadow pipeline (`grass_shadow.vert`/`.frag`).
struct GrassShadowLayout {
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
	std::vector<Kld::AttributeDescriptor> attributes;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 5> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 1, 80u, Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, 80u, Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 2,
			static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 3, static_cast<std::uint32_t>(sizeof(glm::mat4)),
			Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::StorageBufferBindingLayout, 2> storage { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
		Kld::StorageBufferBindingLayout { 1, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief The compaction handles gathered from `GrassDraw`.
struct GrassCompactionResources {
	Kld::HandleId cullPipeline = 0;
	Kld::HandleId compactPipeline = 0;
	Kld::HandleId cullSettingsBuffer = 0;
	Kld::HandleId votesBuffer = 0;
	Kld::HandleId nearIndicesBuffer = 0;
	Kld::HandleId farIndicesBuffer = 0;
	Kld::HandleId nearArgsBuffer = 0;
	Kld::HandleId farArgsBuffer = 0;
};

/**
 * @brief Uploads the vote settings and the two indirect arguments, then dispatches the vote and
 *        the compaction scan.
 *
 * The arguments carry the LOD ranges with `instanceCount = 0`; `grass_compact.comp`'s
 * `InterlockedAdd` on each `instanceCount` word fills the count and the draws read the buffers
 * with `OpDrawIndexedIndirect` (`drawCount = 1`, stride 20). The visibility buffer is
 * `GpuCullPass::visibleBuffer()`, one word per chunk.
 */
void recordGrassCompaction(CommandBuffer& commands, const GrassCompactionResources& resources,
		Buffer& cullSettingsBuffer, const GrassCullSettings& settings, Kld::HandleId instances,
		Kld::HandleId visibility, std::uint32_t chunkTotal, std::uint32_t instanceCount,
		const MeshDrawRange& nearRange, const MeshDrawRange& farRange, bool nearEnabled,
		bool farEnabled, std::array<std::uint32_t, 5>& nearArgs,
		std::array<std::uint32_t, 5>& farArgs, Buffer& nearArgsBuffer, Buffer& farArgsBuffer)
{
	const std::uint32_t instanceBytes =
		instanceCount * static_cast<std::uint32_t>(sizeof(GrassInstance));
	const std::uint32_t listBytes =
		instanceCount * static_cast<std::uint32_t>(sizeof(std::uint32_t));
	const std::uint32_t visibilityBytes =
		chunkTotal * static_cast<std::uint32_t>(sizeof(std::uint32_t));
	const std::uint32_t settingsBytes = static_cast<std::uint32_t>(sizeof(GrassCullSettings));
	cullSettingsBuffer.update(0, settingsBytes, &settings);
	nearArgs = { nearEnabled ? nearRange.indexCount : 0u, 0u, nearRange.indexOffset,
		nearRange.vertexOffset, 0u };
	farArgs = { farEnabled ? farRange.indexCount : 0u, 0u, farRange.indexOffset,
		farRange.vertexOffset, 0u };
	nearArgsBuffer.update(0, 20u, nearArgs.data());
	farArgsBuffer.update(0, 20u, farArgs.data());

	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { resources.cullPipeline } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, instances, 0, instanceBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, visibility, 0, visibilityBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2, resources.cullSettingsBuffer, 0, settingsBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 3, resources.votesBuffer, 0, listBytes,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { (instanceCount + 63u) / 64u, 1u, 1u } } });

	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { resources.compactPipeline } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, resources.votesBuffer, 0, listBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, resources.nearIndicesBuffer, 0, listBytes,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2, resources.farIndicesBuffer, 0, listBytes,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 3, resources.nearArgsBuffer, 0, 20u,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 4, resources.farArgsBuffer, 0, 20u,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 5, resources.cullSettingsBuffer, 0, settingsBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { (instanceCount + 255u) / 256u, 1u, 1u } } });
}

} // namespace

GrassDraw::GrassDraw() = default;
GrassDraw::~GrassDraw() = default;
GrassDraw::GrassDraw(GrassDraw&&) noexcept = default;
GrassDraw& GrassDraw::operator=(GrassDraw&&) noexcept = default;

GrassDraw GrassDraw::create(ResourceFactory& factory, std::uint32_t maxInstances,
		std::uint32_t maxChunks)
{
	if (maxInstances == 0 || maxChunks == 0) {
		throw std::invalid_argument("GrassDraw: maxInstances and maxChunks must be non-zero");
	}
	static_assert(sizeof(Constants) == 80,
			"the grass constants block must stay one 80-byte uniform block");
	static_assert(sizeof(GrassCullSettings) == 80,
			"the grass cull settings block must match grass_common.hlsl");
	static_assert(sizeof(Material::SurfaceConstants) == 64,
			"the material block must stay one 64-byte uniform block");
	GrassDraw pass;
	pass.factory_ = &factory;
	pass.maxInstances_ = maxInstances;
	pass.maxChunks_ = maxChunks;

	const VertexLayout vertexLayout = grassVertexLayout();
	const std::uint32_t instanceBytes =
		maxInstances * static_cast<std::uint32_t>(sizeof(GrassInstance));
	const std::uint32_t listBytes =
		maxInstances * static_cast<std::uint32_t>(sizeof(std::uint32_t));
	const std::uint32_t settingsBytes = static_cast<std::uint32_t>(sizeof(GrassCullSettings));

	auto layout = std::make_shared<GrassDrawLayout>();
	layout->binaries[0] = embeddedShader("grass.vert").descriptor();
	layout->binaries[1] = embeddedShader("grass.frag").descriptor();
	layout->attributes.assign(vertexLayout.attributes().begin(), vertexLayout.attributes().end());
	layout->vertexInput.stride = vertexLayout.stride();
	layout->vertexInput.descriptors = layout->attributes;
	layout->storage[0].size = instanceBytes;
	layout->storage[1].size = listBytes;
	layout->storage[2].size = listBytes;
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layout->uniformBuffers.size());
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 1u;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1u;
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount =
		static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteGrass", layout->binaries.data(),
		static_cast<std::uint32_t>(layout->binaries.size()), &layout->vertexInput,
		&layout->binding);

	auto shadowLayout = std::make_shared<GrassShadowLayout>();
	shadowLayout->binaries[0] = embeddedShader("grass_shadow.vert").descriptor();
	shadowLayout->binaries[1] = embeddedShader("grass_shadow.frag").descriptor();
	shadowLayout->attributes.assign(vertexLayout.attributes().begin(),
			vertexLayout.attributes().end());
	shadowLayout->vertexInput.stride = vertexLayout.stride();
	shadowLayout->vertexInput.descriptors = shadowLayout->attributes;
	shadowLayout->storage[0].size = instanceBytes;
	shadowLayout->storage[1].size = listBytes;
	shadowLayout->binding.uniformBuffers = shadowLayout->uniformBuffers.data();
	shadowLayout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(shadowLayout->uniformBuffers.size());
	shadowLayout->binding.sampledTextures = shadowLayout->textures.data();
	shadowLayout->binding.sampledTextureCount = 1u;
	shadowLayout->binding.samplers = shadowLayout->samplers.data();
	shadowLayout->binding.samplerCount = 1u;
	shadowLayout->binding.storageBuffers = shadowLayout->storage.data();
	shadowLayout->binding.storageBufferCount =
		static_cast<std::uint32_t>(shadowLayout->storage.size());
	factory.retain(shadowLayout);
	pass.shadowPipeline_ = factory.createPipeline("LotteGrassShadow",
			shadowLayout->binaries.data(),
			static_cast<std::uint32_t>(shadowLayout->binaries.size()), &shadowLayout->vertexInput,
			&shadowLayout->binding);

	auto cullLayout = std::make_shared<GrassCullLayout>();
	cullLayout->shader = embeddedShader("grass_cull.comp").descriptor();
	cullLayout->storage[0].size = instanceBytes;
	cullLayout->storage[1].size =
		maxChunks * static_cast<std::uint32_t>(sizeof(std::uint32_t));
	cullLayout->storage[2].size = settingsBytes;
	cullLayout->storage[3].size = listBytes;
	cullLayout->binding.storageBuffers = cullLayout->storage.data();
	cullLayout->binding.storageBufferCount =
		static_cast<std::uint32_t>(cullLayout->storage.size());
	factory.retain(cullLayout);
	pass.cullPipeline_ = factory.createComputePipeline("LotteGrassCull", &cullLayout->shader,
			&cullLayout->binding);

	auto compactLayout = std::make_shared<GrassCompactLayout>();
	compactLayout->shader = embeddedShader("grass_compact.comp").descriptor();
	compactLayout->storage[0].size = listBytes;
	compactLayout->storage[1].size = listBytes;
	compactLayout->storage[2].size = listBytes;
	compactLayout->storage[5].size = settingsBytes;
	compactLayout->binding.storageBuffers = compactLayout->storage.data();
	compactLayout->binding.storageBufferCount =
		static_cast<std::uint32_t>(compactLayout->storage.size());
	factory.retain(compactLayout);
	pass.compactPipeline_ = factory.createComputePipeline("LotteGrassCompact",
			&compactLayout->shader, &compactLayout->binding);

	pass.frameData_ = std::make_shared<FrameUniforms>();
	pass.frameBuffer_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(FrameUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.frameData_.get(), pass.frameData_);
	pass.constantsData_ = std::make_shared<Constants>();
	pass.constantsBuffer_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Constants)),
		Kld::BUFFER_USAGE_UNIFORM, pass.constantsData_.get(), pass.constantsData_);
	pass.surfaceData_ = std::make_shared<Material::SurfaceConstants>();
	pass.surfaceBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)), Kld::BUFFER_USAGE_UNIFORM,
		pass.surfaceData_.get(), pass.surfaceData_);
	pass.shadowProjection_ = std::make_shared<glm::mat4>(1.0f);
	pass.shadowProjectionBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::mat4)), Kld::BUFFER_USAGE_UNIFORM,
		pass.shadowProjection_.get(), pass.shadowProjection_);
	pass.cullSettingsData_ = std::make_shared<GrassCullSettings>();
	pass.cullSettingsBuffer_ = factory.createBuffer(settingsBytes, Kld::BUFFER_USAGE_STORAGE,
		pass.cullSettingsData_.get(), pass.cullSettingsData_);
	pass.votesBuffer_ = factory.createBuffer(listBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.nearIndicesBuffer_ = factory.createBuffer(listBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.farIndicesBuffer_ = factory.createBuffer(listBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.nearArgsBuffer_ = factory.createBuffer(20u,
		Kld::BUFFER_USAGE_STORAGE | Kld::BUFFER_USAGE_INDIRECT);
	pass.farArgsBuffer_ = factory.createBuffer(20u,
		Kld::BUFFER_USAGE_STORAGE | Kld::BUFFER_USAGE_INDIRECT);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::REPEAT);
	pass.cull_ = GpuCullPass::create(factory, maxChunks);
	return pass;
}

bool GrassDraw::isValid() const noexcept
{
	return factory_ != nullptr && pipeline_.id() != 0 && shadowPipeline_.id() != 0
		&& cullPipeline_.id() != 0 && compactPipeline_.id() != 0 && cull_.isValid();
}

namespace {

/// @brief The compaction handles of one `GrassDraw` instance.
GrassCompactionResources compactionOf(Kld::HandleId cull, Kld::HandleId compact,
		Kld::HandleId settings, Kld::HandleId votes, Kld::HandleId nearIndices,
		Kld::HandleId farIndices, Kld::HandleId nearArgs, Kld::HandleId farArgs) noexcept
{
	GrassCompactionResources resources;
	resources.cullPipeline = cull;
	resources.compactPipeline = compact;
	resources.cullSettingsBuffer = settings;
	resources.votesBuffer = votes;
	resources.nearIndicesBuffer = nearIndices;
	resources.farIndicesBuffer = farIndices;
	resources.nearArgsBuffer = nearArgs;
	resources.farArgsBuffer = farArgs;
	return resources;
}

} // namespace

void GrassDraw::record(const RenderTarget& target, const FrameUniforms& frame,
		const Material::SurfaceConstants& surface, const Camera& camera,
		const GrassScatterPass& scatter, std::span<const GrassChunk> chunks,
		const MeshView& nearMesh, const MeshDrawRange& nearRange, const MeshView& farMesh,
		const MeshDrawRange& farRange, const GrassDrawOptions& options)
{
	if (!isValid()) {
		throw std::logic_error("GrassDraw: the pass is invalid");
	}
	if (!target.isValid()) {
		throw std::logic_error("GrassDraw: the target is invalid");
	}
	if (!scatter.isValid() || scatter.count() == 0u) {
		throw std::logic_error("GrassDraw: record the scatter pass first");
	}
	const GrassFieldSettings& settings = scatter.settings();
	const std::uint32_t chunkCount = grassChunkCount(settings);
	const std::uint32_t chunkTotal = chunkCount * chunkCount;
	if (chunkTotal > maxChunks_) {
		throw std::invalid_argument("GrassDraw: the field has more chunks than the cull capacity");
	}
	if (chunks.size() < chunkTotal) {
		throw std::invalid_argument("GrassDraw: the chunk table does not cover the field");
	}
	const std::uint32_t instanceCount = scatter.count();
	if (instanceCount > maxInstances_) {
		throw std::invalid_argument("GrassDraw: the field has more instances than the binding "
										"capacity");
	}
	const bool nearValid = nearMesh.isValid() && nearRange.indexCount > 0u;
	const bool farValid = farMesh.isValid() && farRange.indexCount > 0u;
	if (!nearValid && !farValid) {
		return;
	}

	CommandBuffer& commands = factory_->commands();
	// 1. The chunk cull: one GpuCullPass vote per chunk, outside any render pass.
	CullOptions cullOptions;
	cullOptions.ndcMargin = settings.cullMargin;
	cullOptions.cameraPosition = glm::fvec3(camera.position());
	cullOptions.cullDistance = settings.cullDistance;
	cull_.record(commands, camera.viewProjection(),
		grassChunkCullInstances(chunks.first(chunkTotal),
			nearValid ? nearRange.indexCount : farRange.indexCount),
		cullOptions);

	// 2. The vote and the compaction scan: the near/far lists and their indirect counts.
	const glm::fvec2 origin = grassFieldOrigin(settings);
	const float extent = grassFieldExtent(settings);
	GrassCullSettings cullSettings;
	cullSettings.field = glm::fvec4(origin.x, origin.y, extent, settings.chunkSize);
	cullSettings.lod = glm::fvec4(settings.lodDistance, nearValid ? 1.0f : 0.0f,
			farValid ? 1.0f : 0.0f, 0.0f);
	cullSettings.camera = glm::fvec4(camera.position(), 0.0f);
	cullSettings.counts = glm::uvec4(chunkCount, instanceCount, settings.seed, 0u);
	cullSettings.limits = glm::uvec4(maxInstances_, 0u, 0u, 0u);
	const GrassCompactionResources compaction = compactionOf(cullPipeline_.id(),
			compactPipeline_.id(), cullSettingsBuffer_.id(), votesBuffer_.id(),
			nearIndicesBuffer_.id(), farIndicesBuffer_.id(), nearArgsBuffer_.id(),
			farArgsBuffer_.id());
	recordGrassCompaction(commands, compaction, cullSettingsBuffer_, cullSettings,
			scatter.instanceBuffer(), cull_.visibleBuffer(), chunkTotal, instanceCount, nearRange,
			farRange, nearValid, farValid, nearArgs_, farArgs_, nearArgsBuffer_, farArgsBuffer_);

	// 3. Frame and material blocks once; the grass constants per LOD pass (the far flag flips
	// between the two draws, and a buffer update may not appear inside a render pass).
	*frameData_ = frame;
	frameBuffer_.update(0, static_cast<std::uint32_t>(sizeof(FrameUniforms)), frameData_.get());
	*surfaceData_ = surface;
	surfaceBuffer_.update(0, static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
		surfaceData_.get());
	Kld::HandleId baseColour = options.baseColourTexture;
	if (baseColour == 0) {
		if (!whiteFallback_) {
			whiteFallback_.emplace(
				factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1, whitePixels_.data()));
		}
		baseColour = whiteFallback_->id();
	}

	const auto recordLod = [&](bool farPass, const MeshView& mesh, const MeshDrawRange& range) {
		constantsData_->wind =
			glm::fvec4(options.time, settings.windStrength, settings.windFrequency, 0.0f);
		constantsData_->field = glm::fvec4(origin.x, origin.y, extent, settings.chunkSize);
		constantsData_->lod = glm::fvec4(settings.lodDistance, farPass ? 1.0f : 0.0f, 0.0f, 0.0f);
		constantsData_->counts = glm::uvec4(chunkCount, instanceCount, settings.seed, 0u);
		constantsData_->colour = glm::fvec4(1.0f, 1.0f, 1.0f,
			Elv::Util::clamp01(options.strandMask));
		constantsBuffer_.update(0, static_cast<std::uint32_t>(sizeof(Constants)),
			constantsData_.get());

		RenderPassScope pass = target.beginPass(commands, options.pass);
		const float height = static_cast<float>(target.height());
		const PixelRect viewport = factory_->conventions().halRect(
			PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
		KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
			0.0f, 1.0f);

		// Blades are two-sided strips: Cull Off, depth test and write on, no blending.
		Material::RenderState state;
		state.cull = Kld::CullMode::NoCulling;
		stateCache_.reset();
		stateCache_.record(commands, state,
			factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise));

		commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
		recordBind(commands, mesh);
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, frameBuffer_.id(), 0,
				static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 1, constantsBuffer_.id(), 0,
				static_cast<std::uint32_t>(sizeof(Constants)) } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 2, surfaceBuffer_.id(), 0,
				static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)) } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, baseColour, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 0, scatter.instanceBuffer(), 0,
				instanceCount * static_cast<std::uint32_t>(sizeof(GrassInstance)),
				Kld::StorageAccess::ReadOnly } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 1, nearIndicesBuffer_.id(), 0,
				instanceCount * static_cast<std::uint32_t>(sizeof(std::uint32_t)),
				Kld::StorageAccess::ReadOnly } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 2, farIndicesBuffer_.id(), 0,
				instanceCount * static_cast<std::uint32_t>(sizeof(std::uint32_t)),
				Kld::StorageAccess::ReadOnly } } });
		const Kld::HandleId args = farPass ? farArgsBuffer_.id() : nearArgsBuffer_.id();
		commands.push({ Kld::Opcode::DrawIndexedIndirect,
			{ .opDrawIndexedIndirect = { args, 0u, 1u, 20u } } });
	};
	if (nearValid) {
		recordLod(false, nearMesh, nearRange);
	}
	if (farValid) {
		recordLod(true, farMesh, farRange);
	}
}

void GrassDraw::recordShadow(const RenderTarget& shadowTarget, const glm::mat4& lightViewProjection,
		const glm::vec3& lightPosition, const FrameUniforms& frame,
		const Material::SurfaceConstants& surface, const GrassScatterPass& scatter,
		std::span<const GrassChunk> chunks, const MeshView& mesh, const MeshDrawRange& range,
		const GrassDrawOptions& options, const PixelRect* tile)
{
	if (!isValid()) {
		throw std::logic_error("GrassDraw: the pass is invalid");
	}
	if (!shadowTarget.isValid()) {
		throw std::logic_error("GrassDraw: the shadow target is invalid");
	}
	if (!scatter.isValid() || scatter.count() == 0u) {
		throw std::logic_error("GrassDraw: record the scatter pass first");
	}
	if (!mesh.isValid() || range.indexCount == 0u) {
		return;
	}
	const GrassFieldSettings& settings = scatter.settings();
	const std::uint32_t chunkCount = grassChunkCount(settings);
	const std::uint32_t chunkTotal = chunkCount * chunkCount;
	if (chunkTotal > maxChunks_) {
		throw std::invalid_argument("GrassDraw: the field has more chunks than the cull capacity");
	}
	if (chunks.size() < chunkTotal) {
		throw std::invalid_argument("GrassDraw: the chunk table does not cover the field");
	}
	const std::uint32_t instanceCount = scatter.count();
	if (instanceCount > maxInstances_) {
		throw std::invalid_argument("GrassDraw: the field has more instances than the binding "
										"capacity");
	}

	CommandBuffer& commands = factory_->commands();
	// 1. The chunk vote against the light's clip volume: no distance cull (the light frustum is the
	// bound), so the shadow covers every blade in a visible chunk.
	CullOptions cullOptions;
	cullOptions.ndcMargin = settings.cullMargin;
	cullOptions.cameraPosition = glm::fvec3(lightPosition);
	cullOptions.cullDistance = 0.0f;
	cull_.record(commands, lightViewProjection,
		grassChunkCullInstances(chunks.first(chunkTotal), range.indexCount), cullOptions);

	// 2. No LOD split (`lodDistance = 0`, near enabled, far disabled): every visible instance lands
	// in the near list the single shadow mesh draws.
	const glm::fvec2 origin = grassFieldOrigin(settings);
	const float extent = grassFieldExtent(settings);
	GrassCullSettings cullSettings;
	cullSettings.field = glm::fvec4(origin.x, origin.y, extent, settings.chunkSize);
	cullSettings.lod = glm::fvec4(0.0f, 1.0f, 0.0f, 0.0f);
	cullSettings.camera = glm::fvec4(lightPosition, 0.0f);
	cullSettings.counts = glm::uvec4(chunkCount, instanceCount, settings.seed, 0u);
	cullSettings.limits = glm::uvec4(maxInstances_, 0u, 0u, 0u);
	const GrassCompactionResources compaction = compactionOf(cullPipeline_.id(),
			compactPipeline_.id(), cullSettingsBuffer_.id(), votesBuffer_.id(),
			nearIndicesBuffer_.id(), farIndicesBuffer_.id(), nearArgsBuffer_.id(),
			farArgsBuffer_.id());
	recordGrassCompaction(commands, compaction, cullSettingsBuffer_, cullSettings,
			scatter.instanceBuffer(), cull_.visibleBuffer(), chunkTotal, instanceCount, range,
			MeshDrawRange {}, true, false, nearArgs_, farArgs_, nearArgsBuffer_, farArgsBuffer_);

	// 3. The blocks and the draw.
	*frameData_ = frame;
	frameBuffer_.update(0, static_cast<std::uint32_t>(sizeof(FrameUniforms)), frameData_.get());
	*surfaceData_ = surface;
	surfaceBuffer_.update(0, static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			surfaceData_.get());
	*shadowProjection_ = lightViewProjection;
	shadowProjectionBuffer_.update(0, static_cast<std::uint32_t>(sizeof(glm::mat4)),
			shadowProjection_.get());
	constantsData_->wind =
			glm::fvec4(options.time, settings.windStrength, settings.windFrequency, 0.0f);
	constantsData_->field = glm::fvec4(origin.x, origin.y, extent, settings.chunkSize);
	constantsData_->lod = glm::fvec4(0.0f, 0.0f, 0.0f, 0.0f);
	constantsData_->counts = glm::uvec4(chunkCount, instanceCount, settings.seed, 0u);
	constantsData_->colour = glm::fvec4(1.0f, 1.0f, 1.0f,
		Elv::Util::clamp01(options.strandMask));
	constantsBuffer_.update(0, static_cast<std::uint32_t>(sizeof(Constants)),
			constantsData_.get());
	Kld::HandleId baseColour = options.baseColourTexture;
	if (baseColour == 0) {
		if (!whiteFallback_) {
			whiteFallback_.emplace(
				factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1, whitePixels_.data()));
		}
		baseColour = whiteFallback_->id();
	}

	RenderPassScope pass = shadowTarget.beginPass(commands, options.pass);
	const float height = static_cast<float>(shadowTarget.height());
	const PixelRect pixels = tile != nullptr
		? *tile
		: PixelRect { 0.0f, 0.0f, static_cast<float>(shadowTarget.width()), height };
	const PixelRect viewport = factory_->conventions().halRect(pixels, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
			0.0f, 1.0f);
	KldOopDetail::setScissor(commands, static_cast<std::int32_t>(std::lround(viewport.x)),
			static_cast<std::int32_t>(std::lround(viewport.y)),
			static_cast<std::uint32_t>(std::lround(viewport.width)),
			static_cast<std::uint32_t>(std::lround(viewport.height)));
	Material::RenderState state;
	state.cull = Kld::CullMode::NoCulling;
	stateCache_.reset();
	stateCache_.record(commands, state,
			factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise));
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { shadowPipeline_.id() } } });
	recordBind(commands, mesh);
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, frameBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 1, constantsBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Constants)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 2, surfaceBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 3, shadowProjectionBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(glm::mat4)) } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, baseColour, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, scatter.instanceBuffer(), 0,
			instanceCount * static_cast<std::uint32_t>(sizeof(GrassInstance)),
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, nearIndicesBuffer_.id(), 0,
			instanceCount * static_cast<std::uint32_t>(sizeof(std::uint32_t)),
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::DrawIndexedIndirect,
		{ .opDrawIndexedIndirect = { nearArgsBuffer_.id(), 0u, 1u, 20u } } });
}

} // namespace Gfx
} // namespace Lotte
