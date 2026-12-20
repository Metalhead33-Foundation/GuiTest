#include <Lotte/GFX/LteDepthHierarchy.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {
namespace {

/// @brief Heap layout block: the create op keeps pointers into it until submission.
struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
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

} // namespace

struct DepthHierarchyPass::Uniforms {
	/// @brief x destination width, y destination height, z source mip level, w 1 to reduce.
	glm::uvec4 levelInfo { 0u, 0u, 0u, 0u };
	/// @brief x source width, y source height, z/w reserved.
	glm::uvec4 sourceInfo { 0u, 0u, 0u, 0u };
};

DepthHierarchyPass::DepthHierarchyPass() = default;
DepthHierarchyPass::~DepthHierarchyPass() = default;
DepthHierarchyPass::DepthHierarchyPass(DepthHierarchyPass&&) noexcept = default;
DepthHierarchyPass& DepthHierarchyPass::operator=(DepthHierarchyPass&&) noexcept = default;

DepthHierarchyPass DepthHierarchyPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height)
{
	static_assert(sizeof(Uniforms) == 32,
		"the hierarchy block must stay two 16-byte rows");
	if (width == 0 || height == 0) {
		throw std::invalid_argument("DepthHierarchyPass: the depth extent is zero");
	}
	DepthHierarchyPass pass;
	pass.factory_ = &factory;
	pass.width_ = width;
	pass.height_ = height;
	// The level layout `HierarchicalDepthBuffer::reset` allocates: halve each axis until both are
	// 1, so level n's size is the CPU pyramid's `width(n)`.
	std::uint32_t levels = 1u;
	for (std::uint32_t w = width, h = height; w > 1u || h > 1u;) {
		w = std::max(1u, w / 2u);
		h = std::max(1u, h / 2u);
		++levels;
	}
	pass.levelCount_ = levels;

	auto layout = std::make_shared<Layout>();
	layout->shader = embeddedShader("depth_hierarchy.comp").descriptor();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 1u;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1u;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = 1u;
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteDepthHierarchy", &layout->shader,
		&layout->binding);

	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	pass.hierarchy_ = factory.createImage2D(Kld::TextureFormat::R32F, width, height,
		static_cast<std::uint8_t>(levels), Kld::IMAGE_USAGE_STORAGE | Kld::IMAGE_USAGE_SAMPLED);
	return pass;
}

std::uint16_t DepthHierarchyPass::levelWidth(std::uint32_t level) const noexcept
{
	std::uint32_t w = width_;
	std::uint32_t h = height_;
	for (std::uint32_t index = 0u; index < level && (w > 1u || h > 1u); ++index) {
		w = std::max(1u, w / 2u);
		h = std::max(1u, h / 2u);
	}
	return static_cast<std::uint16_t>(w);
}

std::uint16_t DepthHierarchyPass::levelHeight(std::uint32_t level) const noexcept
{
	std::uint32_t w = width_;
	std::uint32_t h = height_;
	for (std::uint32_t index = 0u; index < level && (w > 1u || h > 1u); ++index) {
		w = std::max(1u, w / 2u);
		h = std::max(1u, h / 2u);
	}
	return static_cast<std::uint16_t>(h);
}

void DepthHierarchyPass::record(Kld::HandleId sceneDepth)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("DepthHierarchyPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	for (std::uint32_t level = 0u; level < levelCount_; ++level) {
		const std::uint16_t levelW = levelWidth(level);
		const std::uint16_t levelH = levelHeight(level);
		// Level 0 copies the scene depth (source mip 0 of the bound depth texture); a level above
		// reduces the hierarchy's own previous level, read through `Load` at `levelInfo.z`.
		uniformData_->levelInfo = glm::uvec4(levelW, levelH, level == 0u ? 0u : level - 1u,
			level == 0u ? 0u : 1u);
		uniformData_->sourceInfo = level == 0u
			? glm::uvec4(width_, height_, 0u, 0u)
			: glm::uvec4(levelWidth(level - 1u), levelHeight(level - 1u), 0u, 0u);
		uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { pipeline_.id() } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, level == 0u ? sceneDepth : hierarchy_.id(),
				Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
				static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
		hierarchy_.bindStorage(0, static_cast<std::uint8_t>(level), 0u,
			Kld::StorageAccess::WriteOnly);
		const std::uint32_t groupsX = (static_cast<std::uint32_t>(levelW) + 7u) / 8u;
		const std::uint32_t groupsY = (static_cast<std::uint32_t>(levelH) + 7u) / 8u;
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groupsX, groupsY, 1u } } });
		// Publishes this level to the next dispatch (which reads it as a sampled texture) and,
		// after the last level, to the reflection pass that consumes the chain.
		recordImageBarrier(commands, hierarchy_.id(), Kld::ResourceState::ShaderWrite,
			Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	}
}

} // namespace Gfx
} // namespace Lotte

