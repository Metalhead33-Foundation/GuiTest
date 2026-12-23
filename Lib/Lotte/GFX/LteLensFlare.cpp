#include <Lotte/GFX/LteLensFlare.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 80, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageBufferBindingLayout, 1> storageBuffers { {
		Kld::StorageBufferBindingLayout { 0,
			static_cast<std::uint32_t>(sizeof(glm::fvec4) * 2
				* LensFlareLookSettings::MaximumFlares),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

float flareWindow(float x, float centre, float radius) noexcept
{
	if (radius <= 1e-6f) {
		return 0.0f;
	}
	const float d = std::min(std::abs(x - centre) / radius, 1.0f);
	return 1.0f - d * d * (3.0f - 2.0f * d);
}

float flareStreakNoise(const glm::fvec2& offset, const LensFlareLookSettings& settings) noexcept
{
	const float strength = std::clamp(settings.streakNoiseStrength, 0.0f, 1.0f);
	if (strength <= 0.0f) {
		return 1.0f;
	}
	const float angle = std::atan2(offset.y, offset.x) / 6.28318530718f;
	const float radial = glm::length(offset);
	const float frequency = std::max(settings.streakNoiseFrequency, 0.0f);
	const std::uint32_t seed = settings.streakNoiseSeed & 0x00FFFFFFu;
	const float noise = Euph::Util::Noise::latticeGradient2D(
		angle * frequency, radial * frequency, seed);
	const float mask = 0.35f + 0.65f * noise;
	return glm::mix(1.0f, mask, strength);
}

glm::fvec3 lensFlareLayer(std::span<const ScreenFlare> flares, const glm::fvec2& uv,
		std::uint32_t width, std::uint32_t height, const LensFlareLookSettings& settings)
{
	if (width == 0 || height == 0 || settings.intensity == 0.0f) {
		return glm::fvec3(0.0f);
	}
	const float aspect = float(width) / float(height);
	const float texelY = 1.0f / float(height);
	const glm::fvec2 p = (uv - glm::fvec2(0.5f)) * glm::fvec2(aspect, 1.0f);
	const int ghosts = std::clamp(static_cast<int>(settings.ghostCount), 0,
			static_cast<int>(LensFlareLookSettings::MaximumGhosts));
	glm::fvec3 sum(0.0f);
	std::uint32_t drawn = 0;
	for (const ScreenFlare& flare : flares) {
		if (drawn >= LensFlareLookSettings::MaximumFlares) {
			break;
		}
		if (!flare.visible || flare.visibility <= 0.0f) {
			continue;
		}
		++drawn;
		const glm::fvec3 colour = flare.colour * flare.visibility;
		const glm::fvec2 lightUv = flare.ndc * 0.5f + glm::fvec2(0.5f);
		const glm::fvec2 lightPoint = (lightUv - glm::fvec2(0.5f)) * glm::fvec2(aspect, 1.0f);
		const float radius = 0.5f * flare.sizePixels * texelY;
		const float chromaticAberration = std::clamp(settings.ghostChromaticAberration, 0.0f, 0.5f);
		for (int g = 0; g < ghosts; ++g) {
			const float t = float(g + 1) * settings.ghostSpacing;
			const glm::fvec2 ghost = lightPoint * (1.0f - t);
			const float ghostRadius = radius * settings.ghostSizeScale
				* (1.0f + 0.35f * float(g));
			if (chromaticAberration > 0.0f) {
				const float red = flareWindow(glm::length(p - ghost * (1.0f - chromaticAberration)),
					0.0f, ghostRadius);
				const float green = flareWindow(glm::length(p - ghost), 0.0f, ghostRadius);
				const float blue = flareWindow(glm::length(p - ghost * (1.0f + chromaticAberration)),
					0.0f, ghostRadius);
				sum += colour * glm::vec3(red, green, blue) / float(g + 1);
			} else {
				sum += colour * (flareWindow(glm::length(p - ghost), 0.0f, ghostRadius)
					/ float(g + 1));
			}
		}
		sum += colour * (settings.haloWeight
			* flareWindow(glm::length(p), settings.haloRadius, settings.haloThickness));
		const glm::fvec2 offset = p - lightPoint;
		sum += colour * (settings.streakWeight
			* flareWindow(offset.x, 0.0f, settings.streakLength)
			* flareWindow(offset.y, 0.0f, settings.streakWidth)
			* flareStreakNoise(offset, settings));
	}
	return sum * settings.intensity;
}

glm::fvec3 lensFlarePixel(const glm::fvec3& scene, std::span<const ScreenFlare> flares,
		const glm::fvec2& uv, std::uint32_t width, std::uint32_t height,
		const LensFlareLookSettings& settings)
{
	return scene + lensFlareLayer(flares, uv, width, height, settings);
}

LensFlarePass::LensFlarePass() = default;
LensFlarePass::~LensFlarePass() = default;
LensFlarePass::LensFlarePass(LensFlarePass&&) noexcept = default;
LensFlarePass& LensFlarePass::operator=(LensFlarePass&&) noexcept = default;

LensFlarePass LensFlarePass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, const LensFlareLookSettings& settings,
		ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("LensFlarePass: the target extent is zero");
	LensFlarePass pass;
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
	layout->binding.storageBuffers = layout->storageBuffers.data();
	layout->binding.storageBufferCount =
		static_cast<std::uint32_t>(layout->storageBuffers.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	const EmbeddedShader& compute = embeddedShader("lens_flare.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteLensFlare", &layout->shader,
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
	pass.uniformData_->layer = glm::fvec4(settings.intensity,
		float(std::min<std::uint32_t>(settings.ghostCount,
			LensFlareLookSettings::MaximumGhosts)),
		settings.ghostSpacing, settings.ghostSizeScale);
	pass.uniformData_->ring = glm::fvec4(settings.haloRadius, settings.haloThickness,
		settings.haloWeight, 0.0f);
	pass.uniformData_->ray = glm::fvec4(settings.streakLength, settings.streakWidth,
		settings.streakWeight, 0.0f);
	pass.uniformData_->texelSize = glm::fvec4(1.0f / float(width), 1.0f / float(height),
		float(width) / float(height), conventions.yDown() ? 0.0f : 1.0f);
	pass.uniformData_->noise = glm::fvec4(std::max(settings.streakNoiseFrequency, 0.0f),
		std::clamp(settings.streakNoiseStrength, 0.0f, 1.0f),
		std::clamp(settings.ghostChromaticAberration, 0.0f, 0.5f),
		float(settings.streakNoiseSeed & 0x00FFFFFFu));
	pass.flareData_.assign(LensFlareLookSettings::MaximumFlares, FlareRecord {});
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	pass.flares_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(FlareRecord) * LensFlareLookSettings::MaximumFlares),
		Kld::BUFFER_USAGE_STORAGE);
	return pass;
}

void LensFlarePass::setFlares(std::span<const ScreenFlare> flares)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("LensFlarePass: the pass is invalid");
	}
	std::fill(flareData_.begin(), flareData_.end(), FlareRecord {});
	flareCount_ = 0;
	for (const ScreenFlare& flare : flares) {
		if (flareCount_ >= LensFlareLookSettings::MaximumFlares) {
			break;
		}
		if (!flare.visible || flare.visibility <= 0.0f) {
			continue;
		}
		FlareRecord& record = flareData_[flareCount_];
		record.positionSize = glm::fvec4(flare.ndc.x, flare.ndc.y, flare.sizePixels, 0.0f);
		const glm::fvec3 colour = flare.colour * flare.visibility;
		record.colourVisibility = glm::fvec4(colour, flare.visibility);
		++flareCount_;
	}
	flares_.update(0, static_cast<std::uint32_t>(sizeof(FlareRecord) * flareData_.size()),
		flareData_.data());
	// The shader's outer loop bound is the packed count, so the uniform has to follow the list.
	uniformData_->ring.w = float(flareCount_);
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
}

void LensFlarePass::record(Kld::HandleId sceneColor)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("LensFlarePass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, flares_.id(), 0,
			static_cast<std::uint32_t>(sizeof(FlareRecord) * flareData_.size()),
			Kld::StorageAccess::ReadOnly } } });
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
