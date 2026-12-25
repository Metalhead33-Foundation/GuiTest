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

namespace {

float sampleCellTransmittance(const FroxelVolume& volume, const glm::fvec2& uv, std::uint32_t z) noexcept
{
	if (volume.width == 0 || volume.height == 0 || volume.depth == 0
	    || volume.transmittance.size() < std::size_t(volume.width) * volume.height * volume.depth) {
		return 1.0f;
	}
	const glm::fvec2 coordinate = glm::clamp(uv, glm::fvec2(0.0f), glm::fvec2(1.0f))
		* glm::fvec2(float(volume.width), float(volume.height)) - glm::fvec2(0.5f);
	const glm::ivec2 lower = glm::ivec2(glm::floor(coordinate));
	const glm::ivec2 upper = glm::min(lower + 1, glm::ivec2(int(volume.width) - 1,
		int(volume.height) - 1));
	const glm::fvec2 fraction = coordinate - glm::fvec2(lower);
	const auto at = [&](int x, int y) {
		const int cx = std::clamp(x, 0, int(volume.width) - 1);
		const int cy = std::clamp(y, 0, int(volume.height) - 1);
		const std::size_t index = (std::size_t(z) * volume.height + std::size_t(cy))
			* volume.width + std::size_t(cx);
		return volume.transmittance[index];
	};
	const float x0 = glm::mix(at(lower.x, lower.y), at(upper.x, lower.y), fraction.x);
	const float x1 = glm::mix(at(lower.x, upper.y), at(upper.x, upper.y), fraction.x);
	return glm::mix(x0, x1, fraction.y);
}

glm::fvec3 sampleCellInscatter(const FroxelVolume& volume, const glm::fvec2& uv, std::uint32_t z) noexcept
{
	if (volume.width == 0 || volume.height == 0 || volume.depth == 0
	    || volume.inscatter.size() < std::size_t(volume.width) * volume.height * volume.depth) {
		return glm::fvec3(0.0f);
	}
	const glm::fvec2 coordinate = glm::clamp(uv, glm::fvec2(0.0f), glm::fvec2(1.0f))
		* glm::fvec2(float(volume.width), float(volume.height)) - glm::fvec2(0.5f);
	const glm::ivec2 lower = glm::ivec2(glm::floor(coordinate));
	const glm::ivec2 upper = glm::min(lower + 1, glm::ivec2(int(volume.width) - 1,
		int(volume.height) - 1));
	const glm::fvec2 fraction = coordinate - glm::fvec2(lower);
	const auto at = [&](int x, int y) {
		const int cx = std::clamp(x, 0, int(volume.width) - 1);
		const int cy = std::clamp(y, 0, int(volume.height) - 1);
		const std::size_t index = (std::size_t(z) * volume.height + std::size_t(cy))
			* volume.width + std::size_t(cx);
		return volume.inscatter[index];
	};
	const glm::fvec3 x0 = glm::mix(at(lower.x, lower.y), at(upper.x, lower.y), fraction.x);
	const glm::fvec3 x1 = glm::mix(at(lower.x, upper.y), at(upper.x, upper.y), fraction.x);
	return glm::mix(x0, x1, fraction.y);
}

} // namespace

FroxelVolume buildFroxelVolume(std::uint32_t width, std::uint32_t height, std::uint32_t depth,
		const FogSettings& settings)
{
	FroxelVolume volume;
	if (width == 0 || height == 0 || depth == 0)
		return volume;
	volume.width = width;
	volume.height = height;
	volume.depth = depth;
	volume.slices = settings.slices;
	volume.nearPlane = settings.nearPlane;
	volume.farPlane = settings.farPlane;
	const std::size_t count = std::size_t(width) * height * depth;
	volume.transmittance.resize(count, 1.0f);
	volume.inscatter.resize(count, glm::fvec3(0.0f));
	// The logarithmic slices are the cluster grid's: the boundary of slice k is
	// `clusterSliceViewDepth` on the same planes, and the slab's thickness is the gap to the next.
	ClusterGrid sliceGrid;
	sliceGrid.z = depth;
	sliceGrid.slices = settings.slices;
	sliceGrid.nearPlane = settings.nearPlane;
	sliceGrid.farPlane = settings.farPlane;
	const bool logarithmic = settings.slices == ClusterSliceDistribution::Logarithmic
		&& settings.nearPlane > 0.0f && settings.farPlane > settings.nearPlane;
	const float linearThickness = std::max(settings.maxDistance, 0.0f) / float(depth);
	const std::size_t planeSize = std::size_t(width) * height;
	for (std::uint32_t slice = 0; slice < depth; ++slice) {
		const float cellThickness = logarithmic
			? clusterSliceViewDepth(sliceGrid, float(slice + 1u))
				- clusterSliceViewDepth(sliceGrid, float(slice))
			: linearThickness;
		const float transmittance = fogTransmittance(settings.density, cellThickness);
		const glm::fvec3 inscatter = settings.scattering * settings.lightColour
			* (1.0f - transmittance);
		const std::size_t base = std::size_t(slice) * planeSize;
		for (std::size_t index = base; index < base + planeSize; ++index) {
			volume.transmittance[index] = transmittance;
			volume.inscatter[index] = inscatter;
		}
	}
	return volume;
}

glm::fvec3 integrateFroxelVolume(const glm::fvec3& sceneColor, const glm::fvec3& viewDirection,
		float distance, const glm::fvec2& volumeUv, const FroxelVolume& volume,
		const FogSettings& settings) noexcept
{
	if (volume.width == 0 || volume.height == 0 || volume.depth == 0)
		return sceneColor;
	const float maxDistance = std::max(settings.maxDistance, 0.0f);
	const float clampedDistance = maxDistance > 1e-6f
		? glm::clamp(distance, 0.0f, maxDistance) : 0.0f;
	if (clampedDistance <= 0.0f || maxDistance <= 1e-6f)
		return sceneColor;
	// The slice coordinate follows the distribution the volume was built with: linear over
	// `maxDistance`, or the grid's `n (f/n)^(k/z)` ladder over its planes. Under the logarithmic
	// distribution a ray shorter than the near plane integrates no slices (coordinate 0) - the
	// same rule the composite shader applies.
	float sliceCoordinate = clampedDistance / maxDistance * float(volume.depth);
	if (volume.slices == ClusterSliceDistribution::Logarithmic && volume.nearPlane > 0.0f
		&& volume.farPlane > volume.nearPlane) {
		const float logRatio = std::log(volume.farPlane / volume.nearPlane);
		if (logRatio > 1e-6f) {
			const float clamped = std::clamp(clampedDistance, volume.nearPlane, volume.farPlane);
			sliceCoordinate =
				float(volume.depth) * std::log(clamped / volume.nearPlane) / logRatio;
		}
	}
	float totalTransmittance = 1.0f;
	glm::fvec3 totalInscatter(0.0f);
	for (std::uint32_t z = 0; z < volume.depth; ++z) {
		const float weight = glm::clamp(sliceCoordinate - float(z), 0.0f, 1.0f);
		if (weight <= 0.0f)
			break;
		const float cellTransmittance = std::max(sampleCellTransmittance(volume, volumeUv, z), 1e-6f);
		const glm::fvec3 cellInscatter = sampleCellInscatter(volume, volumeUv, z);
		float stepTransmittance = cellTransmittance;
		glm::fvec3 stepInscatter = cellInscatter;
		if (weight < 0.9999f) {
			stepTransmittance = std::pow(cellTransmittance, weight);
			const float denominator = 1.0f - cellTransmittance;
			stepInscatter = denominator > 1e-6f
				? cellInscatter * (1.0f - stepTransmittance) / denominator
				: cellInscatter * weight;
		}
		totalInscatter += totalTransmittance * stepInscatter;
		totalTransmittance *= stepTransmittance;
	}
	const glm::fvec3 view = glm::length(viewDirection) > 1e-6f
		? glm::normalize(viewDirection) : glm::fvec3(0.0f, 0.0f, -1.0f);
	const glm::fvec3 light = glm::length(settings.lightDirection) > 1e-6f
		? glm::normalize(settings.lightDirection) : glm::fvec3(0.0f, -1.0f, 0.0f);
	const float phase = henyeyGreenstein(glm::dot(view, light), settings.anisotropy);
	return sceneColor * totalTransmittance + totalInscatter * phase;
}

FroxelFogPass::FroxelFogPass() = default;
FroxelFogPass::~FroxelFogPass() = default;
FroxelFogPass::FroxelFogPass(FroxelFogPass&&) noexcept = default;
FroxelFogPass& FroxelFogPass::operator=(FroxelFogPass&&) noexcept = default;

FroxelFogPass FroxelFogPass::create(ResourceFactory& factory, ClipSpaceConventions conventions,
		ClusterGrid grid)
{
	if (grid.x == 0 || grid.y == 0 || grid.z == 0 || grid.x > 0xFFFFu || grid.y > 0xFFFFu
	    || grid.z > 0xFFFFu) {
		throw std::invalid_argument("FroxelFogPass: the cluster grid is invalid");
	}
	FroxelFogPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
	pass.grid_ = grid;
	struct FillLayout {
		Kld::ShaderBinaryDescriptor shader {};
		std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
			Kld::UniformBufferBindingLayout { 0, 192, Kld::ShaderStage::Compute },
		} };
		std::array<Kld::StorageImageBindingLayout, 1> images { {
			Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
				Kld::ShaderStage::Compute, 1 },
		} };
		Kld::PipelineBindingLayout binding {};
	};
	struct CompositeLayout {
		Kld::ShaderBinaryDescriptor shader {};
		std::array<Kld::SampledTextureBindingLayout, 3> textures { {
			Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
				Kld::ShaderStage::Compute },
			Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
				Kld::ShaderStage::Compute },
			Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture3D, 1,
				Kld::ShaderStage::Compute },
		} };
		std::array<Kld::SamplerBindingLayout, 1> samplers { {
			Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
		} };
		std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
			Kld::UniformBufferBindingLayout { 0, 192, Kld::ShaderStage::Compute },
		} };
		std::array<Kld::StorageImageBindingLayout, 1> images { {
			Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
				Kld::ShaderStage::Compute, 1 },
		} };
		Kld::PipelineBindingLayout binding {};
	};
	auto fill = std::make_shared<FillLayout>();
	fill->binding.uniformBuffers = fill->uniforms.data();
	fill->binding.uniformBufferCount = 1;
	fill->binding.storageImages = fill->images.data();
	fill->binding.storageImageCount = 1;
	fill->shader = embeddedShader("fog.fill").descriptor();
	factory.retain(fill);
	pass.fillPipeline_ = factory.createComputePipeline("LotteFroxelFogFill", &fill->shader,
		&fill->binding);

	auto composite = std::make_shared<CompositeLayout>();
	composite->binding.sampledTextures = composite->textures.data();
	composite->binding.sampledTextureCount = 3;
	composite->binding.samplers = composite->samplers.data();
	composite->binding.samplerCount = 1;
	composite->binding.uniformBuffers = composite->uniforms.data();
	composite->binding.uniformBufferCount = 1;
	composite->binding.storageImages = composite->images.data();
	composite->binding.storageImageCount = 1;
	composite->shader = embeddedShader("fog.comp").descriptor();
	factory.retain(composite);
	pass.pipeline_ = factory.createComputePipeline("LotteFroxelFog", &composite->shader,
		&composite->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);

	StorageTexture3DDescription volumeDescription;
	volumeDescription.width = static_cast<std::uint16_t>(grid.x);
	volumeDescription.height = static_cast<std::uint16_t>(grid.y);
	volumeDescription.depth = static_cast<std::uint16_t>(grid.z);
	volumeDescription.format = Kld::TextureFormat::RGBA16F;
	pass.volume_ = StorageTexture3D::create(factory, volumeDescription);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->froxelGrid = glm::uvec4(grid.x, grid.y, grid.z, 0u);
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
	const glm::fvec3 light = glm::length(settings.lightDirection) > 1e-6f
		? glm::normalize(settings.lightDirection) : glm::fvec3(0.0f, -1.0f, 0.0f);
	uniformData_->lightDirection = glm::fvec4(light, 0.0f);
	uniformData_->lightColour = glm::fvec4(settings.lightColour, 0.0f);
	uniformData_->texelSize = glm::fvec4(width > 0 ? 1.0f / float(width) : 0.0f,
		height > 0 ? 1.0f / float(height) : 0.0f,
		conventions_.yDown() ? 0.0f : 1.0f, 0.0f);
	uniformData_->froxelGrid = glm::uvec4(grid_.x, grid_.y, grid_.z, 0u);
	uniformData_->sliceDepth = glm::fvec4(settings.nearPlane, settings.farPlane,
		settings.slices == ClusterSliceDistribution::Logarithmic ? 1.0f : 0.0f, 0.0f);
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	CommandBuffer& commands = factory_->commands();

	// 1. Fill the cluster-grid 3D storage texture; one invocation per froxel cell.
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { fillPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	volume_.bindStorage(0, Kld::StorageAccess::WriteOnly);
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { (grid_.x + 7u) / 8u, (grid_.y + 7u) / 8u,
			(grid_.z + 3u) / 4u } } });
	recordImageBarrier(commands, volume_.imageHandle(), Kld::ResourceState::ShaderWrite,
		Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);

	// 2. Composite the bounded view ray through the filled volume.
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, volume_.imageHandle(), Kld::TextureBindingType::Texture3D } } });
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
