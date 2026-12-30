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

/// @brief Binding layout of the layered resolve: background plus three textures per layer.
struct LayeredLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 10> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 6, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 7, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 8, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 9, Kld::TextureBindingType::Texture2D, 1,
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

/// @brief Binding layout shared by the two emit pipelines (frame, surface, info, two maps, sampler).
struct EmitLayout {
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 5> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 1,
			static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::ShaderStage::Fragment },
		// `WboitPass::EmitInfo` (static_asserted 48 bytes): layer count, layer, seed, then the
		// weight range and the view direction.
		Kld::UniformBufferBindingLayout { 2, 48u, Kld::ShaderStage::Fragment },
		// `ObjectUniforms` (80 bytes): vertex-stage transform and tint required by `lambert.vert`.
		Kld::UniformBufferBindingLayout { 4, static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
			Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::SampledTextureBindingLayout, 3> sampledTextures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		// Slot 2: the moment target the moment tier's composite pass samples.
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Creates one emit pipeline from a caller-built `Pipeline` and its shared layout.
Lotte::Pipeline createEmitPipeline(ResourceFactory& factory, const char* name,
		const Pipeline& source, std::shared_ptr<EmitLayout>& layout,
		std::uint32_t textureCount = 2u)
{
	layout = std::make_shared<EmitLayout>();
	layout->binaries = source.shaderDescriptors();
	layout->vertexInput = source.vertexInput();
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layout->uniformBuffers.size());
	layout->binding.sampledTextures = layout->sampledTextures.data();
	layout->binding.sampledTextureCount = textureCount;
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
		std::uint16_t height, ClipSpaceConventions conventions, std::uint8_t layers,
		Kld::HandleId sharedDepth, WboitTier tier)
{
	return WboitPass::create(factory, width, height, WboitShaderOverrides {}, conventions,
		layers, sharedDepth, tier);
}

WboitPass WboitPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, const WboitShaderOverrides& shaders,
		ClipSpaceConventions conventions, std::uint8_t layers,
		Kld::HandleId sharedDepth, WboitTier tier)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("WboitPass: the target extent is zero");
	if (layers == 0 || layers > Material::kWboitMaxLayers)
		throw std::invalid_argument("WboitPass: the layer count must be 1..kWboitMaxLayers");
	if (tier == WboitTier::Moment && layers != 1)
		throw std::invalid_argument("WboitPass: the moment tier has no layers");
	WboitPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
	pass.tier_ = tier;
	pass.layerCount_ = layers;

	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	if (shaders.resolveCompute) {
		auto bin = std::make_shared<ShaderBinary>(*shaders.resolveCompute);
		layout->shader = bin->descriptor();
		factory.retain(std::move(bin));
	} else {
		const EmbeddedShader& compute = embeddedShader("wboit.resolve");
		layout->shader = compute.descriptor();
	}
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteWboit", &layout->shader,
		&layout->binding);

	auto layered = std::make_shared<LayeredLayout>();
	layered->binding.sampledTextures = layered->textures.data();
	layered->binding.sampledTextureCount =
		static_cast<std::uint32_t>(layered->textures.size());
	layered->binding.samplers = layered->samplers.data();
	layered->binding.samplerCount = static_cast<std::uint32_t>(layered->samplers.size());
	layered->binding.uniformBuffers = layered->uniforms.data();
	layered->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layered->uniforms.size());
	layered->binding.storageImages = layered->images.data();
	layered->binding.storageImageCount =
		static_cast<std::uint32_t>(layered->images.size());
	if (shaders.layeredResolveCompute) {
		auto bin = std::make_shared<ShaderBinary>(*shaders.layeredResolveCompute);
		layered->shader = bin->descriptor();
		factory.retain(std::move(bin));
	} else {
		const EmbeddedShader& layeredCompute = embeddedShader("wboit_resolve_layered.comp");
		layered->shader = layeredCompute.descriptor();
	}
	factory.retain(layered);
	pass.layeredPipeline_ = factory.createComputePipeline("LotteWboitLayered",
		&layered->shader, &layered->binding);
	if (tier == WboitTier::Moment) {
		// The moment resolve reads the background, the accumulation target and the moment target -
		// the same three-sampler layout the single-bucket resolve uses.
		auto momentLayout = std::make_shared<Layout>();
		momentLayout->binding.sampledTextures = momentLayout->textures.data();
		momentLayout->binding.sampledTextureCount =
			static_cast<std::uint32_t>(momentLayout->textures.size());
		momentLayout->binding.samplers = momentLayout->samplers.data();
		momentLayout->binding.samplerCount =
			static_cast<std::uint32_t>(momentLayout->samplers.size());
		momentLayout->binding.uniformBuffers = momentLayout->uniforms.data();
		momentLayout->binding.uniformBufferCount =
			static_cast<std::uint32_t>(momentLayout->uniforms.size());
		momentLayout->binding.storageImages = momentLayout->images.data();
		momentLayout->binding.storageImageCount =
			static_cast<std::uint32_t>(momentLayout->images.size());
		if (shaders.momentResolveCompute) {
			auto bin = std::make_shared<ShaderBinary>(*shaders.momentResolveCompute);
			momentLayout->shader = bin->descriptor();
			factory.retain(std::move(bin));
		} else {
			const EmbeddedShader& momentCompute = embeddedShader("moment.resolve");
			momentLayout->shader = momentCompute.descriptor();
		}
		factory.retain(momentLayout);
		pass.momentPipeline_ = factory.createComputePipeline("LotteMomentOit",
			&momentLayout->shader, &momentLayout->binding);
	}
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);

	RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.depth = sharedDepth != 0;
	description.externalDepth = sharedDepth;
	description.mipLevels = 1;
	description.sampleable = true;
	// One target per layer: attachment 0 (`RGBA16F`) clears to `(0, 0, 0, 1)` - no weighted colour
	// and a revealage of `1`, "nothing in front"; attachment 1 (`R16F`) is the weight sum every
	// layer divides by, and attachment 2 (`R16F`) is the weighted depth moment only the layered
	// resolve reads, so a single-layer pass allocates neither the moment nor a revealage target.
	if (tier == WboitTier::Moment) {
		// The moment tier: one moment target (`RGBA16F`, `b0..b3`) and one accumulation target
		// (`RGBA16F`: rgb the transmittance-weighted colour, a the weight sum). No layers, no
		// revealage target, 128 bits per pixel for the pair.
		description.clearColor = glm::fvec4(0.0f);
		pass.moment_ = RenderTarget::create(factory, description);
		pass.accumulation_.push_back(RenderTarget::create(factory, description));
	} else {
		description.clearColor = glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f);
		description.extraColorFormats = { Kld::TextureFormat::R16F };
		description.extraClearColors = { glm::fvec4(0.0f) };
		if (layers > 1) {
			description.extraColorFormats.push_back(Kld::TextureFormat::R16F);
			description.extraClearColors.push_back(glm::fvec4(0.0f));
		}
		for (std::uint8_t layer = 0; layer < layers; ++layer)
			pass.accumulation_.push_back(RenderTarget::create(factory, description));
	}
	description.extraColorFormats.clear();
	description.extraClearColors.clear();
	description.depth = false;
	description.externalDepth = 0;
	description.clearColor = glm::fvec4(0.0f);
	pass.result_ = RenderTarget::create(factory, description);

	pass.uniformData_ = std::make_shared<Uniforms>();
	// Background, accumulation, weight/moment, and result targets all share the backend's native
	// render-target row order (`pixel` in -> `pixel` out); `ColorGradingPass` performs the single
	// y-down -> bottom-up normalization at the end of `HdrChain`.
	(void)conventions;
	pass.uniformData_->flipV = 1.0f;
	pass.uniformData_->targetTexelX = 1.0f / float(width);
	pass.uniformData_->targetTexelY = 1.0f / float(height);
	pass.uniformData_->layerCount = float(layers);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	pass.emitObjectData_ = std::make_shared<ObjectUniforms>();
	pass.emitObjectBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(ObjectUniforms)), Kld::BUFFER_USAGE_UNIFORM,
		pass.emitObjectData_.get(), pass.emitObjectData_);
	return pass;
}

void WboitPass::setEmitPipeline(const Pipeline& accumulatePipeline)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	if (tier_ == WboitTier::Moment)
		throw std::logic_error("WboitPass: the moment tier uses setMomentPipelines");
	if (accumulatePipeline.shaderBinaries().empty())
		throw std::invalid_argument("WboitPass: the emit pipeline has no shader binary");
	emitPipeline_ = accumulatePipeline;
	std::shared_ptr<EmitLayout> layout;
	emitHandle_ = createEmitPipeline(*factory_, "LotteWboitAccumulate", emitPipeline_, layout,
		2u);
	emitSampler_ = factory_->createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
		Kld::SamplerWrapping::REPEAT);
	if (!emitWhiteFallback_) {
		static const std::array<std::uint8_t, 4> white { 255u, 255u, 255u, 255u };
		emitWhiteFallback_.emplace(
			factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1, white.data()));
	}
}

void WboitPass::setEmitPipelineFromShaders(const ShaderLibrary& library,
											 const Material::CustomShaderSpec& spec,
											 std::vector<Kld::AttributeDescriptor> attributes,
											 std::size_t stride)
{
	const std::string_view fallbackFrag = layerCount_ > 1
		? "wboit_accumulate_layered.frag"
		: "wboit_accumulate.frag";
	Pipeline pipe = library.buildGraphicsPipeline(
		spec, std::move(attributes), stride, 0u, "lambert.vert", fallbackFrag);
	setEmitPipeline(pipe);
}

void WboitPass::setMomentPipelines(const Pipeline& momentsPipeline,
		const Pipeline& compositePipeline)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	if (tier_ != WboitTier::Moment)
		throw std::logic_error("WboitPass: setMomentPipelines needs the moment tier");
	if (momentsPipeline.shaderBinaries().empty() || compositePipeline.shaderBinaries().empty())
		throw std::invalid_argument("WboitPass: the moment pipeline has no shader binary");
	momentEmitPipeline_ = momentsPipeline;
	momentCompositePipeline_ = compositePipeline;
	std::shared_ptr<EmitLayout> momentsLayout;
	std::shared_ptr<EmitLayout> compositeLayout;
	momentEmitHandle_ = createEmitPipeline(*factory_, "LotteMomentEmit", momentEmitPipeline_,
		momentsLayout, 2u);
	momentCompositeHandle_ = createEmitPipeline(*factory_, "LotteMomentComposite",
		momentCompositePipeline_, compositeLayout, 3u);
	emitSampler_ = factory_->createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
		Kld::SamplerWrapping::REPEAT);
	if (!emitWhiteFallback_) {
		static const std::array<std::uint8_t, 4> white { 255u, 255u, 255u, 255u };
		emitWhiteFallback_.emplace(
			factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1, white.data()));
	}
}

void WboitPass::setWeightRange(const Material::WboitWeightRange& range,
		const glm::vec3& viewDirection) noexcept
{
	weightRange_ = range;
	const float length = glm::length(viewDirection);
	viewDirection_ = length > 1e-6f ? viewDirection / length : glm::vec3(0.0f, 0.0f, -1.0f);
}

void WboitPass::recordClear()
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	RenderPassOptions options;
	options.clearColor = true;
	options.clearDepth = false;
	for (const RenderTarget& accumulation : accumulation_) {
		RenderPassScope pass = accumulation.beginPass(commands, options);
	}
	if (moment_.isValid()) {
		RenderPassScope pass = moment_.beginPass(commands, options);
	}
}

void WboitPass::record(Kld::HandleId background)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	if (tier_ == WboitTier::Moment) {
		recordSingle(momentPipeline_.id(), background, accumulation_.front().colorImage(0).id(),
			moment_.colorImage().id());
		return;
	}
	if (layerCount_ <= 1) {
		recordSingle(pipeline_.id(), background, accumulation_.front().colorImage(0).id(),
			accumulation_.front().colorImage(1).id());
		return;
	}
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { layeredPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, background, Kld::TextureBindingType::Texture2D } } });
	// Three bindings per layer: attachment 0 (weighted colour, revealage in `a`), attachment 1 (the
	// weight sum) and attachment 2 (the weighted depth moment). Slots beyond `layerCount_` repeat
	// layer 0's targets so every declared descriptor is valid; the shader only reads the active
	// layers.
	for (std::uint32_t layer = 0; layer < Material::kWboitMaxLayers; ++layer) {
		const std::size_t index = layer < accumulation_.size() ? layer : 0;
		const std::uint32_t slot = 1u + layer * 3u;
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { slot, accumulation_[index].colorImage(0).id(),
				Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { slot + 1u, accumulation_[index].colorImage(1).id(),
				Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { slot + 2u, accumulation_[index].colorImage(2).id(),
				Kld::TextureBindingType::Texture2D } } });
	}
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

void WboitPass::recordEmit(const FrameUniforms& frame, std::span<const WboitEmitDraw> draws)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	if (!hasEmit() || !emitWhiteFallback_)
		throw std::logic_error("WboitPass: the emit stage has no pipeline");
	// The frame block, the per-layer emit info blocks and every per-draw surface block are
	// created before any render pass opens: creating a resource inside a pass is invalid on
	// every backend.
	emitFrameData_ = std::make_shared<FrameUniforms>(frame);
	emitFrameBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(FrameUniforms)), Kld::BUFFER_USAGE_UNIFORM,
		emitFrameData_.get(), emitFrameData_);
	emitInfoBuffers_.clear();
	emitInfoBuffers_.reserve(layerCount_);
	for (std::uint8_t layer = 0; layer < layerCount_; ++layer) {
		auto payload = std::make_shared<EmitInfo>();
		payload->layerInfo = glm::fvec4(float(layerCount_), float(layer), float(layerSeed_), 0.0f);
		payload->weightRange =
			glm::fvec4(weightRange_.nearPlane, weightRange_.farPlane, 0.0f, 0.0f);
		payload->viewDirection = glm::fvec4(viewDirection_, 0.0f);
		emitInfoBuffers_.push_back(factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(EmitInfo)), Kld::BUFFER_USAGE_UNIFORM,
			payload.get(), payload));
	}
	emitSurfaceBuffers_.clear();
	emitSurfaceBuffers_.reserve(draws.size());
	for (const WboitEmitDraw& draw : draws) {
		auto payload = std::make_shared<Material::SurfaceConstants>(draw.surface);
		emitSurfaceBuffers_.push_back(factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::BUFFER_USAGE_UNIFORM, payload.get(), payload));
	}
	// Pre-resolve any per-draw custom emit pipelines BEFORE opening the render pass.
	perDrawEmitPipelines_.clear();
	const bool anyCustomPipeline = std::any_of(draws.begin(), draws.end(),
		[](const WboitEmitDraw& d) { return d.customPipeline != nullptr; });
	if (anyCustomPipeline) {
		const std::uint32_t textureCount = tier_ == WboitTier::Moment ? 3u : 2u;
		auto customLayout = std::make_shared<EmitLayout>();
		customLayout->binding.uniformBuffers = customLayout->uniformBuffers.data();
		customLayout->binding.uniformBufferCount =
			static_cast<std::uint32_t>(customLayout->uniformBuffers.size());
		customLayout->binding.sampledTextures = customLayout->sampledTextures.data();
		customLayout->binding.sampledTextureCount = textureCount;
		customLayout->binding.samplers = customLayout->samplers.data();
		customLayout->binding.samplerCount =
			static_cast<std::uint32_t>(customLayout->samplers.size());
		factory_->retain(customLayout);
		perDrawEmitPipelines_.reserve(draws.size());
		for (const WboitEmitDraw& draw : draws) {
			if (draw.customPipeline != nullptr) {
				if (draw.pipelineCache == nullptr) {
					throw std::logic_error(
						"WboitPass::recordEmit: WboitEmitDraw::customPipeline requires pipelineCache");
				}
				perDrawEmitPipelines_.push_back(draw.pipelineCache->acquire(
					*factory_, "LotteWboitCustomEmit", *draw.customPipeline,
					&customLayout->binding));
			} else {
				perDrawEmitPipelines_.push_back(0u);
			}
		}
	}

	if (tier_ == WboitTier::Moment) {
		recordMomentEmit(draws, emitSurfaceBuffers_);
		return;
	}
	for (std::uint8_t layer = 0; layer < layerCount_; ++layer) {
		recordEmitDraws(accumulation_[layer], emitHandle_.id(), layer, draws, emitSurfaceBuffers_);
	}
}

void WboitPass::recordMomentEmit(std::span<const WboitEmitDraw> draws,
		std::span<const Buffer> surfaceBuffers)
{
	// Pass one: the absorbance moments. Pass two: the colour, sampling the moments pass one
	// wrote through the moment target at slot 2 - the two additive passes of the tier.
	recordEmitDraws(moment_, momentEmitHandle_.id(), 0, draws, surfaceBuffers);
	recordEmitDraws(accumulation_.front(), momentCompositeHandle_.id(), 0, draws,
		surfaceBuffers, moment_.colorImage().id());
}

void WboitPass::recordEmitDraws(const RenderTarget& target, Kld::HandleId pipeline,
		std::size_t emitInfo, std::span<const WboitEmitDraw> draws,
		std::span<const Buffer> surfaceBuffers, Kld::HandleId sampledImage)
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
	// With a shared depth image attached the pass depth-tests `LessOrEqual` (never writing), so a
	// transparent fragment behind opaque geometry is rejected by the same projection the opaque
	// pass used. Without one there is no depth slot and the test stays off.
	const bool hasDepth = target.description().depth;
	Kld::OpSetDepthStencilState depth {};
	depth.depthTestEnabled = hasDepth;
	depth.depthWriteEnabled = false;
	depth.depthCompare = hasDepth ? Kld::CompareOp::LessOrEqual : Kld::CompareOp::AlwaysPass;
	depth.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = depth } });
	// One state covers both halves of WBOIT: the colour channels add (`rgb += colour * weight`, and
	// attachment 1 / attachment 2 with them) while the alpha channel multiplies by
	// `1 - coverage` - the fragment's coverage rides in `a`, so attachment 0's alpha accumulates the
	// revealage product. That is what lets one pass write every target.
	Kld::OpSetBlendState blend {};
	blend.enabled = true;
	blend.colorOp = Kld::BlendOp::Add;
	blend.alphaOp = Kld::BlendOp::Add;
	blend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	blend.srcColor = Kld::BlendFactor::One;
	blend.dstColor = Kld::BlendFactor::One;
	if (tier_ == WboitTier::Moment) {
		// Both moment passes are purely additive, alpha included: the accumulation target's
		// alpha is the weight sum and the moment target's four channels are power moments.
		blend.srcAlpha = Kld::BlendFactor::One;
		blend.dstAlpha = Kld::BlendFactor::One;
	} else {
		blend.srcAlpha = Kld::BlendFactor::Zero;
		blend.dstAlpha = Kld::BlendFactor::OneMinusSrcAlpha;
	}
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blend } });
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline } } });
	commands.push({ Kld::Opcode::BindSampler,
		{ .opBindSampler = { 0, emitSampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, emitFrameBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 4, emitObjectBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(ObjectUniforms)) } } });
	const Kld::HandleId info = emitInfo < emitInfoBuffers_.size()
		? emitInfoBuffers_[emitInfo].id() : Kld::HandleId(0);
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 2, info, 0,
			static_cast<std::uint32_t>(sizeof(EmitInfo)) } } });
	if (sampledImage != 0) {
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 2, sampledImage, Kld::TextureBindingType::Texture2D } } });
	}
	const Kld::HandleId white = emitWhiteFallback_ ? emitWhiteFallback_->id() : Kld::HandleId(0);
	Kld::HandleId activePipeline = pipeline;
	Kld::CullMode lastCull = Kld::CullMode::NoCulling;
	bool hasCull = false;
	for (std::size_t index = 0; index < draws.size(); ++index) {
		const WboitEmitDraw& draw = draws[index];
		if (!draw.mesh.isValid() || draw.range.indexCount == 0
			|| index >= surfaceBuffers.size()) {
			continue;
		}
		const Kld::HandleId drawPipeline =
			(index < perDrawEmitPipelines_.size() && perDrawEmitPipelines_[index] != 0u)
				? perDrawEmitPipelines_[index]
				: pipeline;
		if (drawPipeline != activePipeline) {
			commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { drawPipeline } } });
			activePipeline = drawPipeline;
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
		Kld::HandleId weight)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	recordSingle(pipeline_.id(), background, accumulation, weight);
}

void WboitPass::recordSingle(Kld::HandleId pipeline, Kld::HandleId background,
		Kld::HandleId accumulation, Kld::HandleId third)
{
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, background, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, accumulation, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, third, Kld::TextureBindingType::Texture2D } } });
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
