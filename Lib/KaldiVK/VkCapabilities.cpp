/**
 * @file VkCapabilities.cpp
 * @brief Implements VkCapabilities.hpp.
 *
 * Everything here runs against a `VkPhysicalDevice` that the context already
 * selected, so no instance or device creation happens in this unit.
 */
#include "VkCapabilities.hpp"
#include "VkUtil.hpp"
#include <vector>

namespace Vk {

namespace {

/** @brief True when the graphics queue family can run compute commands. */
bool supportsComputeOnQueue(VkPhysicalDevice device, uint32_t family) noexcept
{
	if (vkGetPhysicalDeviceQueueFamilyProperties == nullptr) {
		return false;
	}
	uint32_t count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
	if (count == 0 || family >= count) {
		return false;
	}
	std::vector<VkQueueFamilyProperties> families(count);
	vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
	return (families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
}

/**
 * @brief True when BC1/BC3 sampled images can be uploaded and sampled.
 *
 * `VkUtil` maps the Euphemy DXT formats onto the BC1/BC3 block-compressed
 * formats, so those two decide the Kaldi texture-compression capability. Block
 * compression is optional in Vulkan, unlike in OpenGL where S3TC is ubiquitous.
 */
bool supportsBcFormats(VkPhysicalDevice device) noexcept
{
	if (vkGetPhysicalDeviceFormatProperties == nullptr) {
		return false;
	}
	constexpr VkFormatFeatureFlags required =
		VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
	const auto supports = [device](VkFormat format) {
		VkFormatProperties properties{};
		vkGetPhysicalDeviceFormatProperties(device, format, &properties);
		return (properties.optimalTilingFeatures & required) == required;
	};
	return supports(VK_FORMAT_BC1_RGB_UNORM_BLOCK) && supports(VK_FORMAT_BC3_UNORM_BLOCK);
}

} // namespace

uint32_t highestSampleCount(VkSampleCountFlags samples) noexcept
{
	static constexpr VkSampleCountFlagBits candidates[] = {
		VK_SAMPLE_COUNT_64_BIT,
		VK_SAMPLE_COUNT_32_BIT,
		VK_SAMPLE_COUNT_16_BIT,
		VK_SAMPLE_COUNT_8_BIT,
		VK_SAMPLE_COUNT_4_BIT,
		VK_SAMPLE_COUNT_2_BIT
	};
	for (const VkSampleCountFlagBits candidate : candidates) {
		if ((samples & static_cast<VkSampleCountFlags>(candidate)) != 0) {
			return static_cast<uint32_t>(candidate);
		}
	}
	// VK_SAMPLE_COUNT_1_BIT is mandatory for every format.
	return 1;
}

Kld::HalCapabilities probeCapabilities(const Context& context)
{
	Kld::HalCapabilities capabilities = Kld::halCapabilitiesNone();
	if (!context.isValid()) {
		return capabilities;
	}

	const VkPhysicalDeviceProperties& properties = context.properties();
	const VkPhysicalDeviceLimits& limits = properties.limits;

	capabilities.maxTexture1DSize = limits.maxImageDimension1D;
	capabilities.maxTexture2DSize = limits.maxImageDimension2D;
	capabilities.maxTexture3DSize = limits.maxImageDimension3D;
	capabilities.maxTextureArrayLayers = limits.maxImageArrayLayers;
	capabilities.maxCubeMapSize = limits.maxImageDimensionCube;
	capabilities.maxSamples = highestSampleCount(limits.framebufferColorSampleCounts);
	capabilities.maxColorAttachments = limits.maxColorAttachments;
	capabilities.maxVertexAttributes = limits.maxVertexInputAttributes;
	capabilities.maxVertexBuffers = limits.maxVertexInputBindings;
	capabilities.maxSampledTextureBindings = limits.maxPerStageDescriptorSampledImages;
	capabilities.maxSamplerBindings = limits.maxPerStageDescriptorSamplers;
	capabilities.maxUniformBufferBindings = limits.maxPerStageDescriptorUniformBuffers;
	capabilities.maxStorageBufferBindings = limits.maxPerStageDescriptorStorageBuffers;
	capabilities.maxStorageImageBindings = limits.maxPerStageDescriptorStorageImages;
	capabilities.maxFramesInFlight = Kld::kDefaultMaxFramesInFlight;

	capabilities.supportsCompute =
		supportsComputeOnQueue(context.physicalDevice(), context.graphicsQueueFamily());
	// vkCmdDrawIndirect/vkCmdDispatchIndirect are core Vulkan 1.0. A drawCount
	// above one additionally needs VkPhysicalDeviceFeatures::multiDrawIndirect,
	// which is a command-level validation later, not a different command class.
	capabilities.supportsIndirectDraw = true;
	// Occlusion and timestamp queries are core Vulkan 1.0.
	capabilities.supportsQueries = true;
	// Command-buffer labels use VK_EXT_debug_utils when the context enabled it.
	capabilities.supportsDebugLabels = context.debugUtilsEnabled();
	capabilities.supportsReadback = true;
	capabilities.supportsStorageResources =
		capabilities.maxStorageBufferBindings > 0 && capabilities.maxStorageImageBindings > 0;
	capabilities.supportsMultisampleResolve = capabilities.maxSamples > 1;
	capabilities.supportsTextureCompression = supportsBcFormats(context.physicalDevice());
	// Per family: `textureCompressionBC`/`ETC2`/`ASTC_LDR` are exactly the three the API defines,
	// and each says the formats are sampleable rather than merely recognised.
	{
		VkPhysicalDeviceFeatures families {};
		if (vkGetPhysicalDeviceFeatures != nullptr) {
			vkGetPhysicalDeviceFeatures(context.physicalDevice(), &families);
		}
		uint32_t compressed = Kld::CompressedNone;
		if (families.textureCompressionBC) {
			compressed |= static_cast<uint32_t>(Kld::CompressedBC);
		}
		if (families.textureCompressionETC2) {
			compressed |= static_cast<uint32_t>(Kld::CompressedETC);
		}
		if (families.textureCompressionASTC_LDR) {
			compressed |= static_cast<uint32_t>(Kld::CompressedASTC);
		}
		capabilities.compressedFormats = compressed;
		// Tessellation is an optional Vulkan 1.0 feature, so the flag is the feature bit itself:
		// a device that does not enable it rejects a patch-list pipeline at creation.
		capabilities.supportsTessellation = families.tessellationShader != VK_FALSE;
	}
	// Explicit swapchain objects are implemented on top of the context surface.
	capabilities.supportsExplicitSwapchains = true;
	// Vulkan's clip space has y growing downwards: NDC -1 is the top of the
	// framebuffer, unlike OpenGL/Direct3D. Renderers need this to orient their
	// projections (HAL 1.2).
	capabilities.clipSpaceYAxis = Kld::ClipSpaceYAxis::Down;
	// Ten-bit output (HAL 1.4): the storage-image half asks the format's features directly, the
	// presentation half asks the surface and picks through the same `chooseSurfaceFormat` the
	// swapchain creation uses, so what is reported here is what the swapchain gets.
	capabilities.supportsTenBitStorageImage = false;
	capabilities.presentationFormat = Kld::TextureFormat::INVALID;
	if (vkGetPhysicalDeviceFormatProperties != nullptr) {
		VkFormatProperties properties {};
		vkGetPhysicalDeviceFormatProperties(context.physicalDevice(),
			VK_FORMAT_A2B10G10R10_UNORM_PACK32, &properties);
		const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT
			| VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
		capabilities.supportsTenBitStorageImage =
			(properties.optimalTilingFeatures & needed) == needed;
	}
	if (vkGetPhysicalDeviceSurfaceFormatsKHR != nullptr && context.surface() != VK_NULL_HANDLE) {
		std::uint32_t formatCount = 0;
		if (vkGetPhysicalDeviceSurfaceFormatsKHR(context.physicalDevice(), context.surface(),
				&formatCount, nullptr) == VK_SUCCESS && formatCount > 0) {
			std::vector<VkSurfaceFormatKHR> formats(formatCount);
			if (vkGetPhysicalDeviceSurfaceFormatsKHR(context.physicalDevice(), context.surface(),
					&formatCount, formats.data()) == VK_SUCCESS) {
				const int chosen = chooseSurfaceFormat(formats, context.config().tenBitOutput);
				if (chosen >= 0) {
					capabilities.presentationFormat =
						formats[static_cast<std::size_t>(chosen)].format
								== VK_FORMAT_A2B10G10R10_UNORM_PACK32
							? Kld::TextureFormat::RGB10A2U
							: (formats[static_cast<std::size_t>(chosen)].format
									   == VK_FORMAT_B8G8R8A8_UNORM
								   ? Kld::TextureFormat::BGRA8U
								   : Kld::TextureFormat::RGBA8U);
				}
			}
		}
	}
	if (vkGetPhysicalDeviceSurfacePresentModesKHR != nullptr && context.surface() != VK_NULL_HANDLE) {
		std::uint32_t modeCount = 0;
		if (vkGetPhysicalDeviceSurfacePresentModesKHR(context.physicalDevice(), context.surface(),
				&modeCount, nullptr) == VK_SUCCESS && modeCount > 0) {
			std::vector<VkPresentModeKHR> modes(modeCount);
			if (vkGetPhysicalDeviceSurfacePresentModesKHR(context.physicalDevice(), context.surface(),
					&modeCount, modes.data()) == VK_SUCCESS) {
				uint32_t mask = Kld::PresentModeFlagNone;
				for (std::uint32_t i = 0; i < modeCount; ++i) {
					if (modes[i] == VK_PRESENT_MODE_FIFO_KHR) {
						mask |= Kld::PresentModeFlagFifo;
					} else if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) {
						mask |= Kld::PresentModeFlagImmediate;
					} else if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
						mask |= Kld::PresentModeFlagMailbox;
					}
				}
				capabilities.supportedPresentModes = mask != 0 ? mask : Kld::PresentModeFlagFifo;
			}
		}
	}
	if (capabilities.supportedPresentModes == 0) {
		capabilities.supportedPresentModes = Kld::PresentModeFlagFifo;
	}
	// Vulkan reports nanoseconds per timestamp tick directly in device limits.
	capabilities.timestampPeriodNs =
		(limits.timestampPeriod > 0.0f) ? limits.timestampPeriod : 0.0f;
	capabilities.maxInputAttachments = limits.maxPerStageDescriptorInputAttachments;
	capabilities.supportsInputAttachments = capabilities.maxInputAttachments > 0;
	capabilities.supportsAsyncTransferQueue = context.hasDedicatedTransferQueue();
	capabilities.version = Kld::KaldiHalVersion1_6;

	return capabilities;
}

}
