#include <Lotte/GFX/LteMotionBlurPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

glm::fvec3 sampleBilinear(std::span<const glm::fvec3> colour, std::uint32_t width,
		std::uint32_t height, glm::fvec2 uv)
{
	const float x = std::clamp(uv.x, 0.0f, 1.0f) * float(width) - 0.5f;
	const float y = std::clamp(uv.y, 0.0f, 1.0f) * float(height) - 0.5f;
	const int x0 = std::clamp(static_cast<int>(std::floor(x)), 0, int(width) - 1);
	const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, int(height) - 1);
	const int x1 = std::min(x0 + 1, int(width) - 1);
	const int y1 = std::min(y0 + 1, int(height) - 1);
	const float fx = std::clamp(x - float(x0), 0.0f, 1.0f);
	const float fy = std::clamp(y - float(y0), 0.0f, 1.0f);
	const auto at = [&](int px, int py) {
		return colour[std::size_t(py) * width + std::size_t(px)];
	};
	return glm::mix(glm::mix(at(x0, y0), at(x1, y0), fx),
		glm::mix(at(x0, y1), at(x1, y1), fx), fy);
}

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

struct VelocityLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 144, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

struct DynamicVelocityLayout {
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 2> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 288u, Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 5, static_cast<std::uint32_t>(sizeof(MorphUniforms)),
			Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::StorageBufferBindingLayout, 4> storageBuffers { {
		Kld::StorageBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(glm::mat4)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
		Kld::StorageBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(glm::mat4)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
		Kld::StorageBufferBindingLayout { 6, static_cast<std::uint32_t>(sizeof(glm::fvec4)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
		Kld::StorageBufferBindingLayout { 7, static_cast<std::uint32_t>(sizeof(glm::fvec4)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

glm::fvec2 dynamicScreenVelocity(glm::fvec3 currentWorld, glm::fvec3 previousWorld,
		const glm::mat4& currentCanonicalViewProjection,
		const glm::mat4& previousCanonicalViewProjection,
		ClipSpaceConventions conventions) noexcept
{
	const glm::fvec4 curClip = currentCanonicalViewProjection * glm::fvec4(currentWorld, 1.0f);
	const glm::fvec4 prevClip = previousCanonicalViewProjection * glm::fvec4(previousWorld, 1.0f);
	if (curClip.w <= 1e-5f || prevClip.w <= 1e-5f)
		return glm::fvec2(0.0f);
	const glm::fvec2 curNdc(curClip.x / curClip.w, curClip.y / curClip.w);
	const glm::fvec2 prevNdc(prevClip.x / prevClip.w, prevClip.y / prevClip.w);
	glm::fvec2 curUv(curNdc.x * 0.5f + 0.5f, 0.5f - curNdc.y * 0.5f);
	glm::fvec2 prevUv(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
	if (!conventions.yDown()) {
		curUv.y = 1.0f - curUv.y;
		prevUv.y = 1.0f - prevUv.y;
	}
	return curUv - prevUv;
}

glm::fvec3 motionBlurPixel(std::span<const glm::fvec3> colour,
		std::span<const glm::fvec2> velocity, std::uint32_t width, std::uint32_t height,
		std::uint32_t x, std::uint32_t y, const MotionBlurSettings& settings)
{
	if (width == 0 || height == 0 || colour.size() < std::size_t(width) * height
		|| velocity.size() < std::size_t(width) * height)
		return glm::fvec3(0.0f);
	const std::uint32_t cx = std::min(x, width - 1u);
	const std::uint32_t cy = std::min(y, height - 1u);
	const std::size_t index = std::size_t(cy) * width + cx;
	glm::fvec2 pixelVelocity = velocity[index] * settings.scale * glm::fvec2(width, height);
	const float maxPixels = std::max(settings.maxVelocityPixels, 0.0f);
	const float length = glm::length(pixelVelocity);
	if (length > maxPixels && length > 1e-6f)
		pixelVelocity *= maxPixels / length;
	if (glm::dot(pixelVelocity, pixelVelocity) <= 1e-10f)
		return colour[index];
	const int taps = std::clamp(static_cast<int>(settings.samples), 1, 32);
	const glm::fvec2 origin = glm::fvec2(float(cx) + 0.5f, float(cy) + 0.5f)
		/ glm::fvec2(width, height);
	const glm::fvec2 delta = pixelVelocity / glm::fvec2(width, height);
	glm::fvec3 sum(0.0f);
	for (int tap = 0; tap < taps; ++tap) {
		const float t = taps > 1 ? float(tap) / float(taps - 1) : 0.5f;
		sum += sampleBilinear(colour, width, height, origin + delta * (t - 0.5f));
	}
	return sum / float(taps);
}

MotionBlurPass::MotionBlurPass() = default;
MotionBlurPass::~MotionBlurPass() = default;
MotionBlurPass::MotionBlurPass(MotionBlurPass&&) noexcept = default;
MotionBlurPass& MotionBlurPass::operator=(MotionBlurPass&&) noexcept = default;

MotionBlurPass MotionBlurPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, const MotionBlurSettings& settings,
		ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("MotionBlurPass: the target extent is zero");
	MotionBlurPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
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
	const EmbeddedShader& compute = embeddedShader("motion_blur.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteMotionBlur", &layout->shader,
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
	pass.result_ = RenderTarget::create(factory, description);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->parameters = glm::fvec4(settings.scale, settings.maxVelocityPixels,
		float(std::min<std::uint32_t>(settings.samples, 32u)),
		1.0f);
	pass.uniformData_->texelSize = glm::fvec4(1.0f / float(width), 1.0f / float(height),
		0.0f, 0.0f);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void MotionBlurPass::record(Kld::HandleId sceneColor, Kld::HandleId velocityTexture)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("MotionBlurPass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, velocityTexture, Kld::TextureBindingType::Texture2D } } });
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

VelocityPass::VelocityPass() = default;
VelocityPass::~VelocityPass() = default;
VelocityPass::VelocityPass(VelocityPass&&) noexcept = default;
VelocityPass& VelocityPass::operator=(VelocityPass&&) noexcept = default;

VelocityPass VelocityPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, ClipSpaceConventions conventions, Kld::HandleId sharedDepth)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("VelocityPass: the target extent is zero");
	VelocityPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
	auto layout = std::make_shared<VelocityLayout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	const EmbeddedShader& compute = embeddedShader("velocity.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteVelocity", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RG16F;
	description.depth = sharedDepth != 0;
	description.externalDepth = sharedDepth;
	description.mipLevels = 1;
	description.sampleable = true;
	pass.velocity_ = RenderTarget::create(factory, description);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->texelSize = glm::fvec4(1.0f / float(width), 1.0f / float(height),
		conventions.yDown() ? 0.0f : 1.0f, 0.0f);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void VelocityPass::setDynamicPipelines(const Pipeline& rigidPipeline,
		const Pipeline& skinnedPipeline)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("VelocityPass: the pass is invalid");
	if (rigidPipeline.shaderBinaries().empty())
		throw std::invalid_argument("VelocityPass: the rigid dynamic pipeline has no shader binary");
	rigidDynamicPipeline_ = rigidPipeline;
	auto rigidLayout = std::make_shared<DynamicVelocityLayout>();
	rigidLayout->binaries = rigidDynamicPipeline_.shaderDescriptors();
	rigidLayout->vertexInput = rigidDynamicPipeline_.vertexInput();
	rigidLayout->binding.uniformBuffers = rigidLayout->uniforms.data();
	rigidLayout->binding.uniformBufferCount = 1u;
	factory_->retain(rigidLayout);
	rigidDynamicHandle_ = factory_->createPipeline("LotteVelocityDynamicRigid",
		rigidLayout->binaries.data(), static_cast<std::uint32_t>(rigidLayout->binaries.size()),
		&rigidLayout->vertexInput, &rigidLayout->binding);

	if (!skinnedPipeline.shaderBinaries().empty()) {
		skinnedDynamicPipeline_ = skinnedPipeline;
		auto skinLayout = std::make_shared<DynamicVelocityLayout>();
		skinLayout->binaries = skinnedDynamicPipeline_.shaderDescriptors();
		skinLayout->vertexInput = skinnedDynamicPipeline_.vertexInput();
		skinLayout->binding.uniformBuffers = skinLayout->uniforms.data();
		skinLayout->binding.uniformBufferCount = 2u;
		skinLayout->binding.storageBuffers = skinLayout->storageBuffers.data();
		skinLayout->binding.storageBufferCount = 4u;
		factory_->retain(skinLayout);
		skinnedDynamicHandle_ = factory_->createPipeline("LotteVelocityDynamicSkinned",
			skinLayout->binaries.data(), static_cast<std::uint32_t>(skinLayout->binaries.size()),
			&skinLayout->vertexInput, &skinLayout->binding);
		morphFallback_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(glm::fvec4)),
			Kld::BUFFER_USAGE_STORAGE);
		morphPrevFallback_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(glm::fvec4)),
			Kld::BUFFER_USAGE_STORAGE);
	} else {
		skinnedDynamicPipeline_ = Pipeline();
		skinnedDynamicHandle_ = Lotte::Pipeline();
	}
}

void VelocityPass::record(Kld::HandleId sceneDepth, const glm::mat4& inverseViewProjection,
		const glm::mat4& previousViewProjection)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("VelocityPass: the pass is invalid");
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->previousViewProjection = previousViewProjection;
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	velocity_.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(velocity_.width()) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(velocity_.height()) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, velocity_.colorImage().id(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

void VelocityPass::recordDynamic(const glm::mat4& currentViewProjection,
		const glm::mat4& previousViewProjection, std::span<const DynamicVelocityDraw> draws,
		glm::fvec3 currentWorldOrigin, glm::fvec3 previousWorldOrigin)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("VelocityPass: the pass is invalid");
	if (draws.empty()) return;
	for (const DynamicVelocityDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0) continue;
		const bool skinned = draw.currentSkin != nullptr;
		if (skinned && !hasSkinnedDynamicPipeline())
			throw std::logic_error("VelocityPass: skinned dynamic pipeline is not installed");
		if (!skinned && !hasDynamicPipelines())
			throw std::logic_error("VelocityPass: rigid dynamic pipeline is not installed");
		if (skinned && !draw.currentSkin->isValid())
			throw std::logic_error("VelocityPass: current skin palette is invalid");
	}

	CommandBuffer& commands = factory_->commands();
	// Update any dirty skin palettes and allocate per-draw uniform buffers BEFORE opening the
	// render pass (Vulkan forbids buffer creation/updates inside BeginRenderPass..EndRenderPass).
	const float yUp = conventions_.yDown() ? 0.0f : 1.0f;
	dynamicUniformBuffers_.clear();
	dynamicUniformPayloads_.clear();
	morphUniformBuffers_.clear();
	morphUniformPayloads_.clear();
	for (const DynamicVelocityDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0) continue;
		if (draw.currentSkin != nullptr) draw.currentSkin->recordUpdate(commands);
		if (draw.previousSkin != nullptr && draw.previousSkin != draw.currentSkin)
			draw.previousSkin->recordUpdate(commands);

		auto dynData = std::make_shared<DynamicUniforms>();
		dynData->currentViewProjection = currentViewProjection;
		dynData->previousViewProjection = previousViewProjection;
		dynData->currentModel = draw.currentModel;
		dynData->previousModel = draw.previousModel;
		dynData->currentWorldOrigin = glm::fvec4(currentWorldOrigin, yUp);
		dynData->previousWorldOrigin = glm::fvec4(previousWorldOrigin, 0.0f);
		dynamicUniformBuffers_.push_back(factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(DynamicUniforms)),
			Kld::BUFFER_USAGE_UNIFORM, dynData.get(), dynData));
		dynamicUniformPayloads_.push_back(std::move(dynData));

		if (draw.currentSkin != nullptr) {
			const bool hasMorph = draw.morphTargets != nullptr && draw.morphTargets->isValid();
			auto morphData = std::make_shared<MorphUniforms>(
				hasMorph ? draw.morphTargets->uniforms(draw.morphVertexBase) : MorphUniforms {});
			morphUniformBuffers_.push_back(factory_->createBuffer(
				static_cast<std::uint32_t>(sizeof(MorphUniforms)),
				Kld::BUFFER_USAGE_UNIFORM, morphData.get(), morphData));
			morphUniformPayloads_.push_back(std::move(morphData));
		}
	}
	if (dynamicUniformBuffers_.empty()) return;

	RenderPassOptions passOptions;
	passOptions.clearColor = false;
	passOptions.clearDepth = false;
	passOptions.storeColor = true;
	passOptions.storeDepth = true;
	RenderPassScope scope = velocity_.beginPass(commands, passOptions);

	const float height = static_cast<float>(velocity_.height());
	const PixelRect viewport = conventions_.halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(velocity_.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
		0.0f, 1.0f);

	const bool hasDepth = velocity_.description().depth;
	Kld::OpSetDepthStencilState depth {};
	depth.depthTestEnabled = hasDepth;
	depth.depthWriteEnabled = false;
	depth.depthCompare = hasDepth ? Kld::CompareOp::LessOrEqual : Kld::CompareOp::AlwaysPass;
	depth.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = depth } });

	Kld::OpSetRasterizerState raster {};
	raster.cullMode = Kld::CullMode::NoCulling;
	raster.frontFace = conventions_.frontFace(Kld::FrontFace::CounterClockwise);
	raster.polygonMode = Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = raster } });

	Kld::OpSetBlendState blend {};
	blend.enabled = false;
	blend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blend } });

	Kld::HandleId boundPipeline = 0;
	std::size_t drawIndex = 0;
	std::size_t skinIndex = 0;
	for (const DynamicVelocityDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0) continue;
		const bool skinned = draw.currentSkin != nullptr;
		const Kld::HandleId pipe = skinned ? skinnedDynamicHandle_.id() : rigidDynamicHandle_.id();
		if (pipe != boundPipeline) {
			commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipe } } });
			boundPipeline = pipe;
		}

		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, dynamicUniformBuffers_[drawIndex++].id(), 0,
				static_cast<std::uint32_t>(sizeof(DynamicUniforms)) } } });

		Lotte::Gfx::recordBind(commands, draw.mesh);
		if (skinned) {
			UploadedSkinPalette* prev = (draw.previousSkin != nullptr && draw.previousSkin->isValid())
				? draw.previousSkin : draw.currentSkin;
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 0, draw.currentSkin->bufferHandle(), 0,
					draw.currentSkin->sizeBytes(), Kld::StorageAccess::ReadOnly } } });
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 1, prev->bufferHandle(), 0,
					prev->sizeBytes(), Kld::StorageAccess::ReadOnly } } });

			const bool hasMorph = draw.morphTargets != nullptr && draw.morphTargets->isValid();
			const bool hasPrevMorph = hasMorph && draw.previousMorphWeights != nullptr
				&& draw.previousMorphWeights->isValid();
			commands.push({ Kld::Opcode::BindUniformBuffer,
				{ .opBindUniformBuffer = { 5, morphUniformBuffers_[skinIndex++].id(), 0,
					static_cast<std::uint32_t>(sizeof(MorphUniforms)) } } });
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 6, hasMorph ? draw.morphTargets->handle() : morphFallback_.id(), 0,
					hasMorph ? draw.morphTargets->byteSize() : static_cast<std::uint32_t>(sizeof(glm::fvec4)),
					Kld::StorageAccess::ReadOnly } } });
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 7,
					hasPrevMorph ? draw.previousMorphWeights->handle() : morphPrevFallback_.id(), 0,
					hasPrevMorph ? draw.previousMorphWeights->byteSize()
						: static_cast<std::uint32_t>(sizeof(glm::fvec4)),
					Kld::StorageAccess::ReadOnly } } });
		}
		Lotte::Gfx::recordDraw(commands, draw.mesh, draw.range);
	}
	scope.end();
	recordImageBarrier(commands, velocity_.colorImage().id(),
		Kld::ResourceState::ColorAttachment, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_COLOR_ATTACHMENT_WRITE, Kld::ACCESS_SHADER_READ);
}

} // namespace Gfx
} // namespace Lotte
