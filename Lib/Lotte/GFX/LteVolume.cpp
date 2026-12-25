#include <Lotte/GFX/LteVolume.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteFroxelFog.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

VolumeSegment volumeSegment(const glm::fvec3& cameraPosition, const glm::fvec3& worldPosition,
		const VolumeSettings& settings) noexcept
{
	VolumeSegment segment;
	if (!settings.valid())
		return segment;
	const glm::fvec3 toPoint = worldPosition - cameraPosition;
	const float fragmentDistance = glm::length(toPoint);
	if (!(fragmentDistance > 1e-5f))
		return segment;
	Elv::Util::Aabb box;
	box.minimum = settings.boundsMin;
	box.maximum = settings.boundsMax;
	const Elv::Util::Ray ray { cameraPosition, toPoint / fragmentDistance };
	float enter = 0.0f;
	float exit = 0.0f;
	if (!Elv::Util::intersects(ray, box, &enter, &exit))
		return segment;
	// The ray is the camera-to-fragment segment: it starts at the camera and ends at the
	// fragment, so the slab is clamped on both ends before the length is taken.
	segment.near = std::max(enter, 0.0f);
	segment.far = std::min(exit, fragmentDistance);
	segment.hit = segment.far > segment.near;
	return segment;
}

glm::fvec3 integrateVolume(const glm::fvec3& sceneColor, const glm::fvec3& cameraPosition,
		const glm::fvec3& worldPosition, const VolumeSettings& settings) noexcept
{
	const VolumeSegment segment = volumeSegment(cameraPosition, worldPosition, settings);
	if (!segment.hit)
		return sceneColor;
	const float length = segment.far - segment.near;
	const float transmittance = fogTransmittance(std::max(settings.density, 0.0f), length);
	return sceneColor * transmittance + settings.emission * (1.0f - transmittance);
}

VolumePass::VolumePass() = default;
VolumePass::~VolumePass() = default;
VolumePass::VolumePass(VolumePass&&) noexcept = default;
VolumePass& VolumePass::operator=(VolumePass&&) noexcept = default;

VolumePass VolumePass::create(ResourceFactory& factory, ClipSpaceConventions conventions)
{
	VolumePass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
	struct LayoutBlock {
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
			Kld::UniformBufferBindingLayout { 0, 144, Kld::ShaderStage::Compute },
		} };
		std::array<Kld::StorageImageBindingLayout, 1> images { {
			Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
				Kld::ShaderStage::Compute, 1 },
		} };
		Kld::PipelineBindingLayout binding {};
	};
	auto layout = std::make_shared<LayoutBlock>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 2;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = 1;
	layout->shader = embeddedShader("volume.comp").descriptor();
	// The create op keeps this pointer, so the layout block is pinned until submission.
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteVolumeComposite", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void VolumePass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		Kld::HandleId destination, const VolumeSettings& settings,
		const glm::mat4& inverseViewProjection, const glm::vec3& cameraPosition,
		std::uint16_t width, std::uint16_t height)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("VolumePass: the pass is invalid");
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->cameraPosition = glm::fvec4(cameraPosition, 0.0f);
	uniformData_->volumeMin = glm::fvec4(settings.boundsMin, std::max(settings.density, 0.0f));
	uniformData_->volumeMax = glm::fvec4(settings.boundsMax, 0.0f);
	uniformData_->emission = glm::fvec4(settings.emission, 0.0f);
	uniformData_->texelSize = glm::fvec4(width > 0 ? 1.0f / float(width) : 0.0f,
		height > 0 ? 1.0f / float(height) : 0.0f,
		conventions_.yDown() ? 0.0f : 1.0f, 0.0f);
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
