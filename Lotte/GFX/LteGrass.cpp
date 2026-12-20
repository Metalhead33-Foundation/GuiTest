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

/// @brief Heap layout block: the grass create op keeps pointers into it until submission.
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
	std::array<Kld::StorageBufferBindingLayout, 2> storage { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
		Kld::StorageBufferBindingLayout { 1, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
	} };
	Kld::PipelineBindingLayout binding {};
};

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
	static_assert(sizeof(Material::SurfaceConstants) == 64,
		"the material block must stay one 64-byte uniform block");
	GrassDraw pass;
	pass.factory_ = &factory;
	pass.maxInstances_ = maxInstances;
	pass.maxChunks_ = maxChunks;

	auto layout = std::make_shared<GrassDrawLayout>();
	layout->binaries[0] = embeddedShader("grass.vert").descriptor();
	layout->binaries[1] = embeddedShader("grass.frag").descriptor();
	const VertexLayout vertexLayout = grassVertexLayout();
	layout->attributes.assign(vertexLayout.attributes().begin(), vertexLayout.attributes().end());
	layout->vertexInput.stride = vertexLayout.stride();
	layout->vertexInput.descriptors = layout->attributes;
	layout->storage[0].size = maxInstances * static_cast<std::uint32_t>(sizeof(GrassInstance));
	layout->storage[1].size = maxChunks * static_cast<std::uint32_t>(sizeof(std::uint32_t));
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
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::REPEAT);
	pass.cull_ = GpuCullPass::create(factory, maxChunks);
	return pass;
}

bool GrassDraw::isValid() const noexcept
{
	return factory_ != nullptr && pipeline_.id() != 0 && cull_.isValid();
}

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

	// 2. Frame and material blocks once; the grass constants per LOD pass (the far flag flips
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
	const glm::fvec2 origin = grassFieldOrigin(settings);
	const float extent = grassFieldExtent(settings);

	const auto recordLod = [&](bool farPass, const MeshView& mesh, const MeshDrawRange& range) {
		constantsData_->wind =
			glm::fvec4(options.time, settings.windStrength, settings.windFrequency, 0.0f);
		constantsData_->field = glm::fvec4(origin.x, origin.y, extent, settings.chunkSize);
		constantsData_->lod = glm::fvec4(settings.lodDistance, farPass ? 1.0f : 0.0f, 0.0f, 0.0f);
		constantsData_->counts = glm::uvec4(chunkCount, instanceCount, settings.seed, 0u);
		constantsData_->colour = glm::fvec4(1.0f);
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
			{ .opBindStorageBuffer = { 1, cull_.visibleBuffer(), 0,
				chunkTotal * static_cast<std::uint32_t>(sizeof(std::uint32_t)),
				Kld::StorageAccess::ReadOnly } } });
		MeshDrawRange draw = range;
		draw.instanceCount = instanceCount;
		Gfx::recordDrawInstanced(commands, mesh, draw, 0u);
	};
	if (nearValid) {
		recordLod(false, nearMesh, nearRange);
	}
	if (farValid) {
		recordLod(true, farMesh, farRange);
	}
}

} // namespace Gfx
} // namespace Lotte
