#include <Lotte/GFX/LteFroxelFog.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

constexpr float kPi = 3.141592653589793f;

} // namespace

float henyeyGreenstein(float cosTheta, float anisotropy) noexcept
{
	const float g = std::clamp(anisotropy, -0.99f, 0.99f);
	const float denominator = 1.0f + g * g - 2.0f * g * cosTheta;
	return (1.0f - g * g)
		/ (4.0f * kPi * std::max(denominator, 1e-5f) * std::sqrt(std::max(denominator, 1e-5f)));
}

float fogTransmittance(float density, float distance) noexcept
{
	return std::exp(-std::max(density, 0.0f) * std::max(distance, 0.0f));
}

glm::fvec3 integrateFogSegment(const glm::fvec3& sceneColor, const glm::fvec3& viewDirection,
		float distance, const FogSettings& settings) noexcept
{
	const float transmittance = fogTransmittance(settings.density, distance);
	const glm::fvec3 direction = glm::normalize(viewDirection);
	const glm::fvec3 light = glm::normalize(settings.lightDirection);
	const float phase = henyeyGreenstein(glm::dot(direction, light), settings.anisotropy);
	const glm::fvec3 inscatter =
		settings.scattering * settings.lightColour * phase * (1.0f - transmittance);
	return sceneColor * transmittance + inscatter;
}

float FroxelVolume::sampleTransmittance(glm::fvec3 uvz) const noexcept
{
	if (width == 0 || height == 0 || depth == 0 || transmittance.empty())
		return 1.0f;
	const glm::fvec3 coordinate = glm::clamp(uvz, glm::fvec3(0.0f), glm::fvec3(1.0f))
		* glm::fvec3(float(width - 1), float(height - 1), float(depth - 1));
	const glm::ivec3 lower = glm::ivec3(glm::floor(coordinate));
	const glm::ivec3 upper = glm::min(lower + 1, glm::ivec3(int(width - 1), int(height - 1),
		int(depth - 1)));
	const glm::fvec3 fraction = coordinate - glm::fvec3(lower);
	const auto at = [this](int x, int y, int z) {
		const std::size_t index = (std::size_t(z) * height + std::size_t(y)) * width
			+ std::size_t(x);
		return index < transmittance.size() ? transmittance[index] : 1.0f;
	};
	const float x00 = glm::mix(at(lower.x, lower.y, lower.z), at(upper.x, lower.y, lower.z), fraction.x);
	const float x10 = glm::mix(at(lower.x, upper.y, lower.z), at(upper.x, upper.y, lower.z), fraction.x);
	const float x01 = glm::mix(at(lower.x, lower.y, upper.z), at(upper.x, lower.y, upper.z), fraction.x);
	const float x11 = glm::mix(at(lower.x, upper.y, upper.z), at(upper.x, upper.y, upper.z), fraction.x);
	const float y0 = glm::mix(x00, x10, fraction.y);
	const float y1 = glm::mix(x01, x11, fraction.y);
	return glm::mix(y0, y1, fraction.z);
}

glm::fvec3 FroxelVolume::sampleInscatter(glm::fvec3 uvz) const noexcept
{
	if (width == 0 || height == 0 || depth == 0 || inscatter.empty())
		return glm::fvec3(0.0f);
	const glm::fvec3 coordinate = glm::clamp(uvz, glm::fvec3(0.0f), glm::fvec3(1.0f))
		* glm::fvec3(float(width - 1), float(height - 1), float(depth - 1));
	const glm::ivec3 lower = glm::ivec3(glm::floor(coordinate));
	const glm::ivec3 upper = glm::min(lower + 1, glm::ivec3(int(width - 1), int(height - 1),
		int(depth - 1)));
	const glm::fvec3 fraction = coordinate - glm::fvec3(lower);
	const auto at = [this](int x, int y, int z) {
		const std::size_t index = (std::size_t(z) * height + std::size_t(y)) * width
			+ std::size_t(x);
		return index < inscatter.size() ? inscatter[index] : glm::fvec3(0.0f);
	};
	const glm::fvec3 x00 = glm::mix(at(lower.x, lower.y, lower.z), at(upper.x, lower.y, lower.z), fraction.x);
	const glm::fvec3 x10 = glm::mix(at(lower.x, upper.y, lower.z), at(upper.x, upper.y, lower.z), fraction.x);
	const glm::fvec3 x01 = glm::mix(at(lower.x, lower.y, upper.z), at(upper.x, lower.y, upper.z), fraction.x);
	const glm::fvec3 x11 = glm::mix(at(lower.x, upper.y, upper.z), at(upper.x, upper.y, upper.z), fraction.x);
	const glm::fvec3 y0 = glm::mix(x00, x10, fraction.y);
	const glm::fvec3 y1 = glm::mix(x01, x11, fraction.y);
	return glm::mix(y0, y1, fraction.z);
}

FroxelVolume buildFroxelVolume(std::uint32_t width, std::uint32_t height, std::uint32_t depth,
		const FogSettings& settings)
{
	FroxelVolume volume;
	if (width == 0 || height == 0 || depth == 0)
		return volume;
	volume.width = width;
	volume.height = height;
	volume.depth = depth;
	const std::size_t count = std::size_t(width) * height * depth;
	volume.transmittance.resize(count, 1.0f);
	volume.inscatter.resize(count, glm::fvec3(0.0f));
	const float phase = henyeyGreenstein(0.0f, settings.anisotropy);
	for (std::uint32_t z = 0; z < depth; ++z) {
		const float distance = std::max(settings.maxDistance, 0.0f)
			* (float(z) + 0.5f) / float(depth);
		const float transmittance = fogTransmittance(settings.density, distance);
		const glm::fvec3 inscatter =
			settings.scattering * settings.lightColour * phase * (1.0f - transmittance);
		for (std::uint32_t y = 0; y < height; ++y) {
			for (std::uint32_t x = 0; x < width; ++x) {
				const std::size_t index = (std::size_t(z) * height + y) * width + x;
				volume.transmittance[index] = transmittance;
				volume.inscatter[index] = inscatter;
			}
		}
	}
	return volume;
}

FroxelFogPass::FroxelFogPass() = default;
FroxelFogPass::~FroxelFogPass() = default;
FroxelFogPass::FroxelFogPass(FroxelFogPass&&) noexcept = default;
FroxelFogPass& FroxelFogPass::operator=(FroxelFogPass&&) noexcept = default;

FroxelFogPass FroxelFogPass::create(ResourceFactory& factory, ClipSpaceConventions conventions)
{
	FroxelFogPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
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
		Kld::UniformBufferBindingLayout { 0, 160, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};
	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 2;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = 1;
	const EmbeddedShader& compute = embeddedShader("fog.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteFroxelFog", &layout->shader,
		&layout->binding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void FroxelFogPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		const glm::mat4& inverseViewProjection, const glm::vec3& cameraPosition,
		const FogSettings& settings, std::uint16_t width, std::uint16_t height,
		Kld::HandleId destination)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("FroxelFogPass: the pass is invalid");
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->cameraPosition = glm::fvec4(cameraPosition, 0.0f);
	uniformData_->parameters = glm::fvec4(std::max(settings.density, 0.0f),
		std::clamp(settings.anisotropy, -0.99f, 0.99f), std::max(settings.maxDistance, 0.0f), 0.0f);
	uniformData_->scattering = glm::fvec4(settings.scattering, 0.0f);
	const glm::fvec3 light = glm::normalize(settings.lightDirection);
	uniformData_->lightDirection = glm::fvec4(light, 0.0f);
	uniformData_->lightColour = glm::fvec4(settings.lightColour, 0.0f);
	uniformData_->texelSize = glm::fvec4(width > 0 ? 1.0f / float(width) : 0.0f,
		height > 0 ? 1.0f / float(height) : 0.0f,
		conventions_.yDown() ? 0.0f : 1.0f, 0.0f);
	// The buffer is created in `create`; every frame only rewrites its contents (creating a new
	// buffer per frame would leak one uniform buffer per frame).
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, destination, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(width) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(height) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, destination, Kld::ResourceState::ShaderWrite,
		Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

} // namespace Gfx
} // namespace Lotte
