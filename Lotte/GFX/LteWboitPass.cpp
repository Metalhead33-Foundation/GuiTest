#include <Lotte/GFX/LteWboitPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 3> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 16, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Binding layout shared by the two emit pipelines (frame, surface, two maps, sampler).
struct EmitLayout {
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 3> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 1,
			static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SampledTextureBindingLayout, 2> sampledTextures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Creates one emit pipeline from a caller-built `Pipeline` and its shared layout.
Lotte::Pipeline createEmitPipeline(ResourceFactory& factory, const char* name,
		const Pipeline& source, std::shared_ptr<EmitLayout>& layout)
{
	layout = std::make_shared<EmitLayout>();
	layout->binaries = source.shaderDescriptors();
	layout->vertexInput = source.vertexInput();
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layout->uniformBuffers.size());
	layout->binding.sampledTextures = layout->sampledTextures.data();
	layout->binding.sampledTextureCount =
		static_cast<std::uint32_t>(layout->sampledTextures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	factory.retain(layout);
	return factory.createPipeline(name, layout->binaries.data(),
		static_cast<std::uint32_t>(layout->binaries.size()), &layout->vertexInput,
		&layout->binding);
}

} // namespace

WboitPass::WboitPass() = default;
WboitPass::~WboitPass() = default;
WboitPass::WboitPass(WboitPass&&) noexcept = default;
WboitPass& WboitPass::operator=(WboitPass&&) noexcept = default;

WboitPass WboitPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("WboitPass: the target extent is zero");
	WboitPass pass;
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
	const EmbeddedShader& compute = embeddedShader("wboit.resolve");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteWboit", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);

	RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.depth = false;
	description.mipLevels = 1;
	description.sampleable = true;
	// Accumulation clears to transparent black; revealage clears to 1 ("nothing in front").
	description.clearColor = glm::fvec4(0.0f);
	pass.accumulation_ = RenderTarget::create(factory, description);
	description.clearColor = glm::fvec4(1.0f, 0.0f, 0.0f, 0.0f);
	pass.revealage_ = RenderTarget::create(factory, description);
	description.clearColor = glm::fvec4(0.0f);
	pass.result_ = RenderTarget::create(factory, description);

	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->flipV = 1.0f;
	pass.uniformData_->targetTexelX = 1.0f / float(width);
	pass.uniformData_->targetTexelY = 1.0f / float(height);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void WboitPass::setEmitPipelines(const Pipeline& accumulatePipeline,
		const Pipeline& revealagePipeline)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	if (accumulatePipeline.shaderBinaries().empty() || revealagePipeline.shaderBinaries().empty())
		throw std::invalid_argument("WboitPass: the emit pipeline has no shader binary");
	emitAccumulatePipeline_ = accumulatePipeline;
	emitRevealagePipeline_ = revealagePipeline;
	std::shared_ptr<EmitLayout> accumulateLayout;
	std::shared_ptr<EmitLayout> revealageLayout;
	emitAccumulateHandle_ = createEmitPipeline(*factory_, "LotteWboitAccumulate",
		emitAccumulatePipeline_, accumulateLayout);
	emitRevealageHandle_ = createEmitPipeline(*factory_, "LotteWboitRevealage",
		emitRevealagePipeline_, revealageLayout);
	emitSampler_ = factory_->createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
		Kld::SamplerWrapping::REPEAT);
	if (!emitWhiteFallback_) {
		static const std::array<std::uint8_t, 4> white { 255u, 255u, 255u, 255u };
		emitWhiteFallback_.emplace(
			factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1, white.data()));
	}
}

void WboitPass::recordClear()
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	RenderPassOptions options;
	options.clearColor = true;
	options.clearDepth = false;
	{
		RenderPassScope pass = accumulation_.beginPass(commands, options);
	}
	{
		RenderPassScope pass = revealage_.beginPass(commands, options);
	}
}

void WboitPass::record(Kld::HandleId background)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	record(background, accumulation_.colorImage().id(), revealage_.colorImage().id());
}

void WboitPass::recordEmit(const FrameUniforms& frame, std::span<const WboitEmitDraw> draws)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	if (!hasEmit() || !emitWhiteFallback_)
		throw std::logic_error("WboitPass: the emit stage has no pipeline");
	// The frame block and every per-draw surface block are created before either render pass
	// opens: creating a resource inside a pass is invalid on every backend.
	emitFrameData_ = std::make_shared<FrameUniforms>(frame);
	emitFrameBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(FrameUniforms)), Kld::BUFFER_USAGE_UNIFORM,
		emitFrameData_.get(), emitFrameData_);
	emitSurfaceBuffers_.clear();
	emitSurfaceBuffers_.reserve(draws.size());
	for (const WboitEmitDraw& draw : draws) {
		auto payload = std::make_shared<Material::SurfaceConstants>(draw.surface);
		emitSurfaceBuffers_.push_back(factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::BUFFER_USAGE_UNIFORM, payload.get(), payload));
	}
	recordEmitPass(accumulation_, true, draws, emitSurfaceBuffers_);
	recordEmitPass(revealage_, false, draws, emitSurfaceBuffers_);
}

void WboitPass::recordEmitPass(const RenderTarget& target, bool accumulate,
		std::span<const WboitEmitDraw> draws, std::span<const Buffer> surfaceBuffers)
{
	CommandBuffer& commands = factory_->commands();
	RenderPassOptions options;
	options.clearColor = true;
	options.clearDepth = false;
	RenderPassScope pass = target.beginPass(commands, options);
	const float height = static_cast<float>(target.height());
	const PixelRect pixels { 0.0f, 0.0f, static_cast<float>(target.width()), height };
	const PixelRect viewport = conventions_.halRect(pixels, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
		0.0f, 1.0f);
	Kld::OpSetDepthStencilState depth {};
	depth.depthTestEnabled = false;
	depth.depthWriteEnabled = false;
	depth.depthCompare = Kld::CompareOp::AlwaysPass;
	depth.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = depth } });
	Kld::OpSetBlendState blend {};
	blend.enabled = true;
	blend.colorOp = Kld::BlendOp::Add;
	blend.alphaOp = Kld::BlendOp::Add;
	blend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	if (accumulate) {
		blend.srcColor = Kld::BlendFactor::One;
		blend.dstColor = Kld::BlendFactor::One;
		blend.srcAlpha = Kld::BlendFactor::One;
		blend.dstAlpha = Kld::BlendFactor::One;
	} else {
		blend.srcColor = Kld::BlendFactor::Zero;
		blend.dstColor = Kld::BlendFactor::OneMinusSrcAlpha;
		blend.srcAlpha = Kld::BlendFactor::Zero;
		blend.dstAlpha = Kld::BlendFactor::OneMinusSrcAlpha;
	}
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blend } });
	commands.push({ Kld::Opcode::BindPipeline,
		{ .opBindPipeline = { (accumulate ? emitAccumulateHandle_ : emitRevealageHandle_).id() } } });
	commands.push({ Kld::Opcode::BindSampler,
		{ .opBindSampler = { 0, emitSampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, emitFrameBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
	const Kld::HandleId white = emitWhiteFallback_ ? emitWhiteFallback_->id() : Kld::HandleId(0);
	Kld::CullMode lastCull = Kld::CullMode::NoCulling;
	bool hasCull = false;
	for (std::size_t index = 0; index < draws.size(); ++index) {
		const WboitEmitDraw& draw = draws[index];
		if (!draw.mesh.isValid() || draw.range.indexCount == 0
			|| index >= surfaceBuffers.size()) {
			continue;
		}
		if (!hasCull || draw.cull != lastCull) {
			Kld::OpSetRasterizerState raster {};
			raster.cullMode = draw.cull;
			raster.frontFace = conventions_.frontFace(Kld::FrontFace::CounterClockwise);
			raster.polygonMode = Kld::PolygonMode::Fill;
			commands.push({ Kld::Opcode::SetRasterizerState,
				{ .opSetRasterizerState = raster } });
			lastCull = draw.cull;
			hasCull = true;
		}
		Lotte::Gfx::recordBind(commands, draw.mesh);
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0,
				draw.baseColourTexture != 0 ? draw.baseColourTexture : white,
				Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 1,
				draw.metallicRoughnessTexture != 0 ? draw.metallicRoughnessTexture : white,
				Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 1, surfaceBuffers[index].id(), 0,
				static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)) } } });
		Lotte::Gfx::recordDraw(commands, draw.mesh, draw.range);
	}
}

void WboitPass::record(Kld::HandleId background, Kld::HandleId accumulation,
		Kld::HandleId revealage)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, background, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, accumulation, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, revealage, Kld::TextureBindingType::Texture2D } } });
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
