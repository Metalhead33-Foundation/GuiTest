#include <Lotte/GFX/LteIblPrefilter.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Heap layout for the irradiance and prefilter shaders: source cube + uniform + array output.
struct CubeSourceLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::TextureCube, 1,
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

/// @brief Heap layout for the BRDF LUT shader: uniform + 2D output image.
struct BrdfLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 16, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
										 Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

void bindCubeSourceLayout(CubeSourceLayout& layout)
{
	layout.binding.sampledTextures = layout.textures.data();
	layout.binding.sampledTextureCount = 1;
	layout.binding.samplers = layout.samplers.data();
	layout.binding.samplerCount = 1;
	layout.binding.uniformBuffers = layout.uniforms.data();
	layout.binding.uniformBufferCount = 1;
	layout.binding.storageImages = layout.images.data();
	layout.binding.storageImageCount = 1;
}

void bindBrdfLayout(BrdfLayout& layout)
{
	layout.binding.uniformBuffers = layout.uniforms.data();
	layout.binding.uniformBufferCount = 1;
	layout.binding.storageImages = layout.images.data();
	layout.binding.storageImageCount = 1;
}

} // namespace
IblPrefilterPass::IblPrefilterPass() = default;
IblPrefilterPass::~IblPrefilterPass() = default;
IblPrefilterPass::IblPrefilterPass(IblPrefilterPass&&) noexcept = default;
IblPrefilterPass& IblPrefilterPass::operator=(IblPrefilterPass&&) noexcept = default;

bool IblPrefilterPass::isValid() const noexcept
{
	return irradiancePipeline_.id() != 0 && prefilterPipeline_.id() != 0
		&& brdfPipeline_.id() != 0 && sampler_.id() != 0 && irradiance_.isValid()
		&& prefiltered_.isValid() && brdfLut_.isValid() && irradianceUniform_.id() != 0
		&& brdfUniform_.id() != 0 && !prefilterUniforms_.empty();
}

IblPrefilterPass IblPrefilterPass::create(ResourceFactory& factory,
					  const IblPrefilterSettings& settings)
{
	if (settings.irradianceSize == 0 || settings.prefilterBaseSize == 0 || settings.brdfSize == 0
	    || settings.prefilterLevelCount == 0 || settings.irradianceSamples == 0
	    || settings.prefilterSamples == 0 || settings.brdfSamples == 0) {
		throw std::invalid_argument("IblPrefilterPass: an extent, level count or sample count is zero");
	}
	if (settings.prefilterLevelCount > 16u) {
		throw std::invalid_argument("IblPrefilterPass: too many prefilter mip levels");
	}
	IblPrefilterPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;

	auto irradianceLayout = std::make_shared<CubeSourceLayout>();
	bindCubeSourceLayout(*irradianceLayout);
	irradianceLayout->shader = embeddedShader("ibl.irradiance").descriptor();
	factory.retain(irradianceLayout);
	pass.irradiancePipeline_ = factory.createComputePipeline("LotteIblIrradiance",
								  &irradianceLayout->shader,
								  &irradianceLayout->binding);

	auto prefilterLayout = std::make_shared<CubeSourceLayout>();
	bindCubeSourceLayout(*prefilterLayout);
	prefilterLayout->shader = embeddedShader("ibl.prefilter").descriptor();
	factory.retain(prefilterLayout);
	pass.prefilterPipeline_ = factory.createComputePipeline("LotteIblPrefilter",
								 &prefilterLayout->shader,
								 &prefilterLayout->binding);

	auto brdfLayout = std::make_shared<BrdfLayout>();
	bindBrdfLayout(*brdfLayout);
	brdfLayout->shader = embeddedShader("ibl.brdf").descriptor();
	factory.retain(brdfLayout);
	pass.brdfPipeline_ = factory.createComputePipeline("LotteIblBrdf", &brdfLayout->shader,
							    &brdfLayout->binding);

	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	StorageTextureArrayDescription irradianceDescription;
	irradianceDescription.width = settings.irradianceSize;
	irradianceDescription.height = settings.irradianceSize;
	irradianceDescription.layers = 6;
	irradianceDescription.format = Kld::TextureFormat::RGBA16F;
	irradianceDescription.mipLevels = 1;
	pass.irradiance_ = StorageTextureArray::create(factory, irradianceDescription);

	StorageTextureArrayDescription prefilteredDescription;
	prefilteredDescription.width = settings.prefilterBaseSize;
	prefilteredDescription.height = settings.prefilterBaseSize;
	prefilteredDescription.layers = 6;
	prefilteredDescription.format = Kld::TextureFormat::RGBA16F;
	prefilteredDescription.mipLevels = settings.prefilterLevelCount;
	pass.prefiltered_ = StorageTextureArray::create(factory, prefilteredDescription);

	StorageTargetDescription brdfDescription;
	brdfDescription.width = settings.brdfSize;
	brdfDescription.height = settings.brdfSize;
	brdfDescription.format = Kld::TextureFormat::RGBA16F;
	brdfDescription.mipLevels = 1;
	pass.brdfLut_ = StorageTarget::create(factory, brdfDescription);

	pass.irradianceUniformData_ = std::make_shared<Uniforms>();
	pass.irradianceUniformData_->faceSize = settings.irradianceSize;
	pass.irradianceUniformData_->sampleCount = settings.irradianceSamples;
	pass.irradianceUniform_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
			Kld::BUFFER_USAGE_UNIFORM, pass.irradianceUniformData_.get(),
			pass.irradianceUniformData_);

	pass.brdfUniformData_ = std::make_shared<Uniforms>();
	pass.brdfUniformData_->faceSize = settings.brdfSize;
	pass.brdfUniformData_->sampleCount = settings.brdfSamples;
	pass.brdfUniform_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
			Kld::BUFFER_USAGE_UNIFORM, pass.brdfUniformData_.get(), pass.brdfUniformData_);

	pass.prefilterUniformData_.reserve(settings.prefilterLevelCount);
	pass.prefilterUniforms_.reserve(settings.prefilterLevelCount);
	for (std::uint8_t level = 0; level < settings.prefilterLevelCount; ++level) {
		auto data = std::make_shared<Uniforms>();
		data->faceSize = std::max<std::uint32_t>(1u, settings.prefilterBaseSize >> level);
		data->sampleCount = settings.prefilterSamples;
		data->roughness = settings.prefilterLevelCount > 1
			? float(level) / float(settings.prefilterLevelCount - 1u) : 0.0f;
		pass.prefilterUniforms_.push_back(factory.createBuffer(
			static_cast<std::uint32_t>(sizeof(Uniforms)), Kld::BUFFER_USAGE_UNIFORM,
			data.get(), data));
		pass.prefilterUniformData_.push_back(std::move(data));
	}
	return pass;
}

void IblPrefilterPass::record(Kld::HandleId sourceCube)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("IblPrefilterPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	const auto bindCommon = [&](Kld::HandleId pipeline, Kld::HandleId uniform) {
		commands.push({ Kld::Opcode::BindComputePipeline,
				{ .opBindComputePipeline = { pipeline } } });
		commands.push({ Kld::Opcode::BindTexture,
				{ .opBindTexture = { 0, sourceCube, Kld::TextureBindingType::TextureCube } } });
		commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
				{ .opBindUniformBuffer = { 0, uniform, 0,
						   static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	};
	const auto dispatch = [&](std::uint32_t x, std::uint32_t y, std::uint32_t z) {
		commands.push({ Kld::Opcode::DispatchCompute,
				{ .opDispatchCompute = { std::max(x, 1u), std::max(y, 1u), std::max(z, 1u) } } });
	};
	const auto barrier = [&](Kld::HandleId image) {
		recordImageBarrier(commands, image, Kld::ResourceState::ShaderWrite,
				   Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
				   Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
				   Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	};

	// Irradiance: one dispatch, six faces on z.
	bindCommon(irradiancePipeline_.id(), irradianceUniform_.id());
	irradiance_.bindStorage(0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t irradianceGroups = (settings_.irradianceSize + 7u) / 8u;
	dispatch(irradianceGroups, irradianceGroups, 6u);
	barrier(irradiance_.imageHandle());

	// Prefiltered radiance: one dispatch per roughness mip, each bound at that mip.
	for (std::uint8_t level = 0; level < settings_.prefilterLevelCount; ++level) {
		bindCommon(prefilterPipeline_.id(), prefilterUniforms_[level].id());
		prefiltered_.bindStorageMip(0, level, Kld::StorageAccess::WriteOnly);
		const std::uint32_t faceSize = std::max<std::uint32_t>(
			1u, settings_.prefilterBaseSize >> level);
		const std::uint32_t groups = (faceSize + 7u) / 8u;
		dispatch(groups, groups, 6u);
	}
	barrier(prefiltered_.imageHandle());

	// Split-sum BRDF LUT: one 2D dispatch.
	bindCommon(brdfPipeline_.id(), brdfUniform_.id());
	brdfLut_.bindStorage(0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t brdfGroups = (settings_.brdfSize + 7u) / 8u;
	dispatch(brdfGroups, brdfGroups, 1u);
	barrier(brdfLut_.imageHandle());
}

} // namespace Gfx
} // namespace Lotte
