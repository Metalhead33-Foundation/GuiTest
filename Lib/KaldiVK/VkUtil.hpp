#ifndef KALDIVKUTIL_HPP
#define KALDIVKUTIL_HPP
/**
 * @file VkUtil.hpp
 * @brief Vulkan equivalents of `KaldiGLCommon/GlUtil.hpp`.
 *
 * The GL backends have `GlUtil` to translate Euphemy image formats and Kaldi
 * metadata into driver state. The Vulkan backend needs exactly the same
 * translations, only to `VkFormat`, `VkVertexInputAttributeDescription`,
 * `VkImageLayout`, ... This header is that counterpart.
 *
 * Everything here is a pure translation function: no device, no allocation, no
 * command buffer. That keeps the header usable from unit tests and from the
 * backend's own recording code.
 *
 * `VK_FORMAT_UNDEFINED` is the "cannot express this" answer. Vulkan - unlike
 * OpenGL - genuinely cannot express ARGB memory order, three-channel 8/16-bit
 * SNORM, or the packed `RGB444` layouts; those need a CPU-side conversion in
 * Euphemy before they reach the backend.
 */
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include "VkPlatform.hpp"
#include <cstdint>
#include <span>
#include <vector>

namespace Vk {

// ─────────────────────────────────────────────────────────────────────────────
// Formats
// ─────────────────────────────────────────────────────────────────────────────

/** @brief Translates a Euphemy image format to its Vulkan equivalent. */
VkFormat translateToVkFormat(Euph::Media::Image::Format format) noexcept;

/** @brief Translates a portable Kaldi vertex attribute format to Vulkan. */
VkFormat translateToVkFormat(Kld::PrimitiveType type) noexcept;

/** @brief Byte size of one vertex attribute element, or @c 0 when unknown. */
uint32_t vertexFormatByteSize(Kld::PrimitiveType type) noexcept;

/** @brief True when the Euphemy format describes a depth or depth/stencil format. */
bool isDepthFormat(Euph::Media::Image::Format format) noexcept;

/** @brief True when the Euphemy format is a block-compressed (BC1-BC3) format. */
bool isCompressedFormat(Euph::Media::Image::Format format) noexcept;

/** @brief True when the format has a stencil aspect. */
bool hasStencilComponent(Euph::Media::Image::Format format) noexcept;

/** @brief Aspect mask matching the image format. */
VkImageAspectFlags toVkAspectMask(Euph::Media::Image::Format format) noexcept;

/**
 * @brief Chooses the surface format a swapchain presents with.
 * @param formats The formats a surface reports, as `vkGetPhysicalDeviceSurfaceFormatsKHR` fills them.
 * @param tenBit True when a 10-bit presentation was requested (`ContextConfig::tenBitOutput`).
 * @return The index of the chosen entry, or `-1` when no entry qualifies.
 *
 * Only `VK_COLOR_SPACE_SRGB_NONLINEAR_KHR` entries qualify: the compositor then interprets the
 * stored values as sRGB-encoded, the colour model the output transform writes. Within that,
 * @p tenBit prefers `VK_FORMAT_A2B10G10R10_UNORM_PACK32` and falls back to the 8-bit RGBA/BGRA
 * pair when the surface does not offer it; the default prefers the 8-bit pair. The capability
 * probe (`VkCapabilities`) and the swapchain creation (`VkExecutorFrames`) both call this, so the
 * format a caller is told about is the format it gets.
 */
int chooseSurfaceFormat(std::span<const VkSurfaceFormatKHR> formats, bool tenBit) noexcept;

// ─────────────────────────────────────────────────────────────────────────────
// Vertex input
// ─────────────────────────────────────────────────────────────────────────────

/**
 * @brief Describes the per-vertex stream (binding 0).
 *
 * `Kld::VertexDescriptor` models a per-vertex stream with `stride` and an optional per-instance
 * stream (binding 1, `VK_VERTEX_INPUT_RATE_INSTANCE`) with `instanceStride`. This helper returns
 * the binding-0 description only; @ref toVkVertexBindings returns the full set a pipeline needs.
 */
VkVertexInputBindingDescription toVkVertexBinding(const Kld::VertexDescriptor& descriptor) noexcept;

/**
 * @brief Builds the vertex binding descriptions a pipeline declares.
 *
 * Binding 0 is the per-vertex stream with `VK_VERTEX_INPUT_RATE_VERTEX` and
 * `Kld::VertexDescriptor::stride`. When any attribute carries
 * `step == Kld::VertexStepMode::Instance`, a second binding (1) is added with
 * `VK_VERTEX_INPUT_RATE_INSTANCE` and `Kld::VertexDescriptor::instanceStride` - Vulkan bakes the
 * input rate and stride into the pipeline, which is why the descriptor carries both strides.
 */
std::vector<VkVertexInputBindingDescription> toVkVertexBindings(const Kld::VertexDescriptor& descriptor);

/**
 * @brief Builds vertex attribute descriptions from a Kaldi vertex descriptor.
 *
 * The attribute `location` is the index inside `Kld::VertexDescriptor::descriptors`,
 * so the vertex shader's `layout(location = N)` must match that order. An attribute with
 * `step == Kld::VertexStepMode::Instance` reads binding 1, every other attribute reads binding 0.
 */
std::vector<VkVertexInputAttributeDescription> toVkVertexAttributes(const Kld::VertexDescriptor& descriptor);

// ─────────────────────────────────────────────────────────────────────────────
// Images and samplers
// ─────────────────────────────────────────────────────────────────────────────

/** @brief Base image type of a Kaldi texture binding kind. */
VkImageType toVkImageType(Kld::TextureBindingType type) noexcept;

/** @brief View type of a Kaldi texture binding kind. */
VkImageViewType toVkImageViewType(Kld::TextureBindingType type) noexcept;

/** @brief Translates Kaldi's `ImageUsage` bitmask into `VkImageUsageFlags`. */
VkImageUsageFlags toVkImageUsage(uint32_t imageUsage) noexcept;

/** @brief Magnification/minification filter for a Kaldi filtering mode. */
VkFilter toVkFilter(Kld::SamplerFiltering filtering) noexcept;

/** @brief Mipmap filter for a Kaldi filtering mode. */
VkSamplerMipmapMode toVkMipmapMode(Kld::SamplerFiltering filtering) noexcept;

/** @brief Address mode for a Kaldi wrapping mode. */
VkSamplerAddressMode toVkAddressMode(Kld::SamplerWrapping wrapping) noexcept;

// ─────────────────────────────────────────────────────────────────────────────
// Synchronisation
// ─────────────────────────────────────────────────────────────────────────────

/** @brief Image layout that matches a Kaldi coarse resource state. */
VkImageLayout toVkImageLayout(Kld::ResourceState state) noexcept;

/** @brief Access mask that matches a Kaldi coarse resource state. */
VkAccessFlags toVkAccessFlags(Kld::ResourceState state) noexcept;

/** @brief Translates Kaldi's `PipelineStageFlags` bitmask into `VkPipelineStageFlags`. */
VkPipelineStageFlags toVkPipelineStageFlags(uint32_t stageMask) noexcept;

/** @brief Translates Kaldi's `AccessFlags` bitmask into `VkAccessFlags`. */
VkAccessFlags toVkAccessFlags(uint32_t accessMask) noexcept;

/**
 * @brief Orders earlier transfer writes before every later command.
 *
 * A copy command's writes are made available in the transfer stage only; a vertex
 * fetch, shader read or attachment read that follows in the same command buffer
 * is not ordered against them without this barrier. Every staged upload ends with
 * it, so a resource is readable as soon as the command that filled it is recorded.
 */
void transferBarrier(VkCommandBuffer commandBuffer) noexcept;

}

#endif // KALDIVKUTIL_HPP
