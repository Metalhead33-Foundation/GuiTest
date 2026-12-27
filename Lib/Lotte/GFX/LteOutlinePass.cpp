#include <Lotte/GFX/LteOutlinePass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Binding layout of the outline composite (`outline.comp`).
struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 2> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 32, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Binding layout shared by the world/instanced mask pipelines.
struct MaskLayout {
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	Kld::UniformBufferBindingLayout frame {
		0, static_cast<std::uint32_t>(sizeof(FrameUniforms)), Kld::ShaderStage::Vertex
	};
	/// @brief The per-instance records (`Gfx::instanceTexels`), declared only for the instanced
	///        pipeline at the same slot `ForwardPass::createInstanced` uses.
	Kld::StorageBufferBindingLayout instances {
		1, static_cast<std::uint32_t>(sizeof(glm::fvec4) * InstanceTexels * ForwardPassInstanceLimit),
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex
	};
	Kld::PipelineBindingLayout binding {};
};

/// @brief Binding layout for skinned mask pipelines (`b0`, `b4`, plus SSBO or texture palette).
struct SkinnedMaskLayout {
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 2> uniforms { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 4, static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
			Kld::ShaderStage::Vertex },
	} };
	Kld::StorageBufferBindingLayout palette {
		0, static_cast<std::uint32_t>(sizeof(glm::mat4)),
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex
	};
	Kld::SampledTextureBindingLayout paletteTexture {
		SkinPaletteTextureSlot, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Vertex
	};
	Kld::PipelineBindingLayout binding {};
};

/// @brief Creates one mask pipeline from a caller-built `Pipeline` and its shared layout.
Lotte::Pipeline createMaskPipeline(ResourceFactory& factory, const char* name,
		const Pipeline& source, bool instanced, std::shared_ptr<MaskLayout>& layout)
{
	layout = std::make_shared<MaskLayout>();
	layout->binaries = source.shaderDescriptors();
	layout->vertexInput = source.vertexInput();
	layout->binding.uniformBuffers = &layout->frame;
	layout->binding.uniformBufferCount = 1;
	if (instanced) {
		layout->binding.storageBuffers = &layout->instances;
		layout->binding.storageBufferCount = 1;
	}
	factory.retain(layout);
	return factory.createPipeline(name, layout->binaries.data(),
		static_cast<std::uint32_t>(layout->binaries.size()), &layout->vertexInput,
		&layout->binding);
}

} // namespace

OutlinePass::OutlinePass() = default;
OutlinePass::~OutlinePass() = default;
OutlinePass::OutlinePass(OutlinePass&&) noexcept = default;
OutlinePass& OutlinePass::operator=(OutlinePass&&) noexcept = default;

OutlinePass OutlinePass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, ClipSpaceConventions conventions, Kld::HandleId sharedDepth)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("OutlinePass: the target extent is zero");
	OutlinePass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;

	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	const EmbeddedShader& compute = embeddedShader("outline.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteOutline", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);

	RenderTargetDescription maskDescription;
	maskDescription.width = width;
	maskDescription.height = height;
	maskDescription.colorFormat = Kld::TextureFormat::RGBA8U;
	maskDescription.depth = sharedDepth != 0;
	maskDescription.externalDepth = sharedDepth;
	maskDescription.sampleable = true;
	maskDescription.clearColor = glm::fvec4(0.0f);
	pass.mask_ = RenderTarget::create(factory, maskDescription);

	RenderTargetDescription resultDescription;
	resultDescription.width = width;
	resultDescription.height = height;
	resultDescription.colorFormat = Kld::TextureFormat::RGBA16F;
	resultDescription.depth = false;
	resultDescription.sampleable = true;
	resultDescription.clearColor = glm::fvec4(0.0f);
	pass.result_ = RenderTarget::create(factory, resultDescription);

	pass.uniformData_ = std::make_shared<Uniforms>();
	// `sceneColour`, `outlineMask`, and `result_` all share the backend's native render-target row
	// order (`pixel` in -> `pixel` out); `ColorGradingPass` performs the single y-down -> bottom-up
	// normalization at the end of `HdrChain`.
	(void)conventions;
	pass.uniformData_->flipV = 1.0f;
	pass.uniformData_->targetTexelX = 1.0f / float(width);
	pass.uniformData_->targetTexelY = 1.0f / float(height);
	pass.uniformData_->thickness = float(outlineThickness(OutlineSettings {}));
	const OutlineSettings defaults;
	pass.uniformData_->colour =
		glm::fvec4(defaults.colour, Elv::Util::clamp01(defaults.opacity));
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void OutlinePass::setMaskPipelines(const Pipeline& worldPipeline,
		const Pipeline& instancedPipeline)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("OutlinePass: the pass is invalid");
	if (worldPipeline.shaderBinaries().empty())
		throw std::invalid_argument("OutlinePass: the mask pipeline has no shader binary");
	worldMaskPipeline_ = worldPipeline;
	instancedMaskPipeline_ = instancedPipeline;
	std::shared_ptr<MaskLayout> worldLayout;
	std::shared_ptr<MaskLayout> instancedLayout;
	worldMaskHandle_ = createMaskPipeline(*factory_, "LotteOutlineMask", worldMaskPipeline_,
		false, worldLayout);
	if (!instancedPipeline.shaderBinaries().empty()) {
		instancedMaskHandle_ = createMaskPipeline(*factory_, "LotteOutlineMaskInstanced",
			instancedMaskPipeline_, true, instancedLayout);
	} else {
		instancedMaskPipeline_ = Pipeline();
		instancedMaskHandle_ = Lotte::Pipeline();
	}
}

void OutlinePass::setSkinnedMaskPipeline(const Pipeline& skinnedPipeline,
		SkinPaletteBinding binding)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("OutlinePass: the pass is invalid");
	if (skinnedPipeline.shaderBinaries().empty())
		throw std::invalid_argument("OutlinePass: the skinned mask pipeline has no shader binary");
	skinnedMaskPipeline_ = skinnedPipeline;
	skinnedMaskBinding_ = binding;
	auto layout = std::make_shared<SkinnedMaskLayout>();
	layout->binaries = skinnedMaskPipeline_.shaderDescriptors();
	layout->vertexInput = skinnedMaskPipeline_.vertexInput();
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	if (binding == SkinPaletteBinding::StorageBuffer) {
		layout->binding.storageBuffers = &layout->palette;
		layout->binding.storageBufferCount = 1;
	} else {
		layout->binding.sampledTextures = &layout->paletteTexture;
		layout->binding.sampledTextureCount = 1;
	}
	factory_->retain(layout);
	skinnedMaskHandle_ = factory_->createPipeline("LotteOutlineMaskSkinned",
		layout->binaries.data(), static_cast<std::uint32_t>(layout->binaries.size()),
		&layout->vertexInput, &layout->binding);
	objectData_ = std::make_shared<ObjectUniforms>();
	objectBuffer_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, objectData_.get(), objectData_);
}

void OutlinePass::recordMask(const FrameUniforms& frame, std::span<const OutlineDraw> draws)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("OutlinePass: the pass is invalid");
	if (!hasMaskPipelines() && !hasSkinnedMaskPipeline())
		throw std::logic_error("OutlinePass: the mask stage has no pipeline");
	// Validate every draw before any command is recorded: a bad selection must fail cleanly
	// without leaving a half-open mask pass behind.
	bool needsObjectBuffer = false;
	for (const OutlineDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0)
			continue;
		const bool skinned = draw.skinPalette != nullptr || draw.skinPaletteTexture != nullptr;
		if (skinned) {
			if (!hasSkinnedMaskPipeline())
				throw std::logic_error("OutlinePass: the skinned mask pipeline is not installed");
			if (draw.skinPalette != nullptr && !draw.skinPalette->isValid())
				throw std::logic_error("OutlinePass: the skin palette has no storage buffer");
			if (draw.skinPaletteTexture != nullptr && !draw.skinPaletteTexture->isValid())
				throw std::logic_error("OutlinePass: the skin palette has no texture");
			needsObjectBuffer = true;
			continue;
		}
		if (!hasMaskPipelines())
			throw std::logic_error("OutlinePass: the mask stage has no pipeline");
		if (draw.instances != nullptr) {
			if (instancedMaskHandle_.id() == 0)
				throw std::logic_error("OutlinePass: the instanced mask pipeline is not installed");
			if (!draw.instances->isValid())
				throw std::logic_error("OutlinePass: the instance buffer has no storage buffer");
			if (draw.range.instanceCount > draw.instances->count())
				throw std::logic_error("OutlinePass: the draw asks for more instances than were uploaded");
		} else if (draw.range.instanceCount > 1) {
			throw std::logic_error("OutlinePass: the mask pipeline was not created for instancing");
		}
	}

	CommandBuffer& commands = factory_->commands();
	if (!draws.empty()) {
		frameData_ = std::make_shared<FrameUniforms>(frame);
		frameBuffer_ = factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(FrameUniforms)), Kld::BUFFER_USAGE_UNIFORM,
			frameData_.get(), frameData_);
		for (const OutlineDraw& draw : draws) {
			if (draw.skinPalette != nullptr) draw.skinPalette->recordUpdate(commands);
			if (draw.skinPaletteTexture != nullptr) draw.skinPaletteTexture->recordUpdate(commands);
		}
		if (needsObjectBuffer && objectBuffer_.id() == 0) {
			objectData_ = std::make_shared<ObjectUniforms>();
			objectBuffer_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
				Kld::BUFFER_USAGE_UNIFORM, objectData_.get(), objectData_);
		}
	}
	RenderPassOptions options;
	options.clearColor = true;
	options.clearDepth = false;
	RenderPassScope pass = mask_.beginPass(commands, options);
	const float height = static_cast<float>(mask_.height());
	const PixelRect pixels { 0.0f, 0.0f, static_cast<float>(mask_.width()), height };
	const PixelRect viewport = conventions_.halRect(pixels, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
		0.0f, 1.0f);
	const bool hasDepth = mask_.description().depth;
	Kld::OpSetDepthStencilState depth {};
	depth.depthTestEnabled = hasDepth;
	depth.depthWriteEnabled = false;
	depth.depthCompare = hasDepth ? Kld::CompareOp::LessOrEqual : Kld::CompareOp::AlwaysPass;
	depth.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = depth } });
	Kld::OpSetRasterizerState raster {};
	raster.cullMode = Kld::CullMode::NoCulling;
	raster.frontFace = conventions_.frontFace(Kld::FrontFace::CounterClockwise);
	raster.polygonMode = Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = raster } });
	Kld::OpSetBlendState blend {};
	blend.enabled = false;
	blend.srcColor = Kld::BlendFactor::One;
	blend.dstColor = Kld::BlendFactor::Zero;
	blend.colorOp = Kld::BlendOp::Add;
	blend.srcAlpha = Kld::BlendFactor::One;
	blend.dstAlpha = Kld::BlendFactor::Zero;
	blend.alphaOp = Kld::BlendOp::Add;
	blend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	blend.alphaToCoverage = false;
	blend.logicalOpEnabled = false;
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blend } });
	if (!draws.empty()) {
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, frameBuffer_.id(), 0,
				static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
	}
	Kld::HandleId boundPipeline = 0;
	for (const OutlineDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0 || draw.range.instanceCount == 0)
			continue;
		const bool skinned = draw.skinPalette != nullptr || draw.skinPaletteTexture != nullptr;
		const bool instanced = !skinned && draw.instances != nullptr;
		const Kld::HandleId pipeline = skinned
			? skinnedMaskHandle_.id()
			: (instanced ? instancedMaskHandle_.id() : worldMaskHandle_.id());
		if (pipeline != boundPipeline) {
			commands.push({ Kld::Opcode::BindPipeline,
				{ .opBindPipeline = { pipeline } } });
			boundPipeline = pipeline;
		}
		Lotte::Gfx::recordBind(commands, draw.mesh);
		if (skinned) {
			commands.push({ Kld::Opcode::BindUniformBuffer,
				{ .opBindUniformBuffer = { 4, objectBuffer_.id(), 0,
					static_cast<std::uint32_t>(sizeof(ObjectUniforms)) } } });
			if (draw.skinPalette != nullptr) {
				commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 0, draw.skinPalette->bufferHandle(), 0,
						draw.skinPalette->sizeBytes(), Kld::StorageAccess::ReadOnly } } });
			} else if (draw.skinPaletteTexture != nullptr) {
				commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { SkinPaletteTextureSlot,
						draw.skinPaletteTexture->textureHandle(),
						Kld::TextureBindingType::Texture2D } } });
			}
			Lotte::Gfx::recordDraw(commands, draw.mesh, draw.range);
			continue;
		}
		if (instanced)
			draw.instances->recordBind(commands, 1);
		if (instanced)
			Lotte::Gfx::recordDrawInstanced(commands, draw.mesh, draw.range, 0);
		else
			Lotte::Gfx::recordDraw(commands, draw.mesh, draw.range);
	}
}

void OutlinePass::record(Kld::HandleId background, const OutlineSettings& settings)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("OutlinePass: the pass is invalid");
	uniformData_ = std::make_shared<Uniforms>();
	// Keep native render-target row order (`pixel` in -> `pixel` out); `ColorGradingPass` flips.
	uniformData_->flipV = 1.0f;
	uniformData_->targetTexelX = 1.0f / float(result_.width());
	uniformData_->targetTexelY = 1.0f / float(result_.height());
	uniformData_->thickness = float(outlineThickness(settings));
	uniformData_->colour = glm::fvec4(settings.colour, Elv::Util::clamp01(settings.opacity));
	uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(), uniformData_);
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, background, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, mask_.colorImage().id(), Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	result_.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(result_.width()) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(result_.height()) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, result_.colorImage().id(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

} // namespace Gfx
} // namespace Lotte
