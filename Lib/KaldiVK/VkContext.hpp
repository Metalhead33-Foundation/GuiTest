#ifndef KALDIVKCONTEXT_HPP
#define KALDIVKCONTEXT_HPP
/**
 * @file VkContext.hpp
 * @brief The Vulkan equivalent of the GL context layer.
 *
 * Where the GL backends need a `Context` (EGL/GLX/WGL) that owns a drawable,
 * Vulkan needs a whole chain of objects before a single command can be recorded:
 * `VkInstance` -> `VkSurfaceKHR` -> `VkPhysicalDevice` -> `VkDevice` -> queues.
 * `Vk::Context` owns exactly that chain and nothing more; swapchain images and
 * command recording belong to the backend implementation.
 *
 * The platform half (`VkPlatform.hpp`) turns `Kld::SystemWindowInfo` into a
 * surface, so a Vulkan window arrives through the same struct the GL backends read -
 * one window description for every backend, and no second switch over systems.
 *
 * @section kaldivk_context_device_selection Device selection
 *
 * Standard practice is "pick the best device", which is what happens when
 * `ContextConfig::preferredDeviceName` and `ContextConfig::preferredDeviceIndex`
 * are left at their defaults: discrete GPUs win over integrated ones, and a device
 * without a graphics queue or without `VK_KHR_swapchain` is skipped entirely.
 * A configuration file can override either field.
 */
#include "VkPlatform.hpp"
#include <Kaldi/KaldiOperation.hpp>
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace Vk {

/** @brief Everything the caller may tune when the instance and device are created. */
struct ContextConfig {
	/** @brief `VkApplicationInfo::pApplicationName`. */
	std::string_view applicationName = "Kaldi";
	/** @brief `VkApplicationInfo::pEngineName`. */
	std::string_view engineName = "Kaldi";
	/** @brief Application version reported to the driver. */
	uint32_t applicationVersion = 0;
	/** @brief Engine version reported to the driver. */
	uint32_t engineVersion = 0;
	/** @brief Instance API version requested from the loader. */
	uint32_t apiVersion = VK_API_VERSION_1_0;
	/** @brief Enable `VK_LAYER_KHRONOS_validation` when it is installed. */
	bool enableValidation = false;
	/** @brief Only accept a device that offers `VK_KHR_swapchain`. */
	bool requireSwapchain = true;
	/** @brief Substring of the preferred device name; empty means "automatic". */
	std::string_view preferredDeviceName;
	/** @brief Index into `vkEnumeratePhysicalDevices`; -1 means "automatic". */
	int32_t preferredDeviceIndex = -1;
	/** @brief Give discrete GPUs a bonus during automatic selection. */
	bool preferDiscreteGpu = true;
	/**
	 * @brief Prefer a 10-bit swapchain (`VK_FORMAT_A2B10G10R10_UNORM_PACK32`) when the surface offers one.
	 *
	 * Off by default. `probeCapabilities` and `createSwapchainObjects` both select the format through
	 * `Vk::chooseSurfaceFormat` with this flag, so `HalCapabilities::presentationFormat` names the
	 * format the swapchain actually gets - `RGB10A2U` when requested and offered, the 8-bit
	 * RGBA/BGRA pair otherwise.
	 */
	bool tenBitOutput = false;
	/** @brief Requested presentation pacing policy for the default swapchain. */
	Kld::PresentMode presentMode = Kld::PresentMode::Fifo;
	/** @brief Optional cap on frames in flight (`0` uses the executor default of 3). */
	std::uint32_t maxFramesInFlight = 0;
};

/**
 * @brief Owns the instance, surface, physical/logical device and its queues.
 *
 * @note Not copyable and not movable: the destructor has to run in a defined
 * order (`vkDeviceWaitIdle` before destroying handles) and a moved-from Vulkan
 * context would be indistinguishable from a valid one.
 */
class Context final {
public:
	/**
	 * @brief Creates the whole instance/device chain for @p window.
	 * @param window Native window handles, filled by the host that owns the window.
	 * @param config Instance/device tuning and device-selection hints.
	 * @throws std::invalid_argument When @p window has no possible surface.
	 * @throws std::runtime_error On any Vulkan failure; the message names the call
	 *         and carries `resultName()`.
	 */
	Context(const Kld::SystemWindowInfo& window, const ContextConfig& config = ContextConfig());

	/** @brief Waits for idle and destroys the device, surface and instance. */
	~Context();

	Context(const Context&) = delete;
	Context& operator=(const Context&) = delete;
	Context(Context&&) = delete;
	Context& operator=(Context&&) = delete;

	/** @brief The instance. */
	VkInstance instance() const noexcept { return instance_; }
	/** @brief The window surface. */
	VkSurfaceKHR surface() const noexcept { return surface_; }
	/** @brief The chosen physical device. */
	VkPhysicalDevice physicalDevice() const noexcept { return physicalDevice_; }
	/** @brief The logical device. */
	VkDevice device() const noexcept { return device_; }
	/** @brief Queue used for rendering and transfers. */
	VkQueue graphicsQueue() const noexcept { return graphicsQueue_; }
	/** @brief Queue used for presentation (may equal graphicsQueue()). */
	VkQueue presentQueue() const noexcept { return presentQueue_; }
	/** @brief Queue used for staged transfers (dedicated family when available). */
	VkQueue transferQueue() const noexcept { return transferQueue_; }
	/** @brief Queue family index of graphicsQueue(). */
	uint32_t graphicsQueueFamily() const noexcept { return graphicsQueueFamily_; }
	/** @brief Queue family index of presentQueue(). */
	uint32_t presentQueueFamily() const noexcept { return presentQueueFamily_; }
	/** @brief Queue family index of transferQueue(). */
	uint32_t transferQueueFamily() const noexcept { return transferQueueFamily_; }
	/** @brief True when a dedicated transfer-only queue family was selected. */
	bool hasDedicatedTransferQueue() const noexcept { return dedicatedTransferQueue_; }
	/** @brief `VkPhysicalDeviceProperties` of the chosen device. */
	const VkPhysicalDeviceProperties& properties() const noexcept { return properties_; }
	/**
	 * @brief The features the logical device was created with.
	 *
	 * The context enables every optional feature the physical device supports
	 * (robust buffer access, the sparse-residency family, shader resource
	 * residency and inherited queries excepted), because the executor translates
	 * portable state - anisotropic filtering, wide lines, depth clamp, independent
	 * blend, BC compression - into Vulkan structures that are only valid when the
	 * matching feature is enabled. Backends must still check this snapshot before
	 * relying on one of those options.
	 */
	const VkPhysicalDeviceFeatures& enabledFeatures() const noexcept { return features_; }

	/**
	 * @brief True when the device was created with @p name enabled.
	 *
	 * The executor asks this before translating an optional command: a Vulkan entry point is only
	 * callable when the extension that defines it was enabled at device creation, so a loader
	 * symbol is not the same thing as permission to call it.
	 *
	 * @param name Extension name, e.g. `VK_EXT_MESH_SHADER_EXTENSION_NAME`.
	 */
	bool hasDeviceExtension(std::string_view name) const noexcept
	{
		return std::find(deviceExtensions_.begin(), deviceExtensions_.end(), name)
			!= deviceExtensions_.end();
	}

	/** @brief The transform-feedback features the device was created with. */
	const VkPhysicalDeviceTransformFeedbackFeaturesEXT& transformFeedbackFeatures() const noexcept
	{
		return transformFeedbackFeatures_;
	}
	/** @brief The mesh-shader features the device was created with. */
	const VkPhysicalDeviceMeshShaderFeaturesEXT& meshShaderFeatures() const noexcept
	{
		return meshShaderFeatures_;
	}
	/** @brief The fragment-shader-interlock features the device was created with. */
	const VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT&
	fragmentShaderInterlockFeatures() const noexcept
	{
		return fragmentShaderInterlockFeatures_;
	}
	/** @brief The fragment-shading-rate features the device was created with. */
	const VkPhysicalDeviceFragmentShadingRateFeaturesKHR&
	fragmentShadingRateFeatures() const noexcept
	{
		return fragmentShadingRateFeatures_;
	}
	/** @brief The configuration the context was created with. */
	const ContextConfig& config() const noexcept { return config_; }
	/** @brief `VkPhysicalDeviceProperties::deviceName`. */
	std::string_view deviceName() const noexcept { return std::string_view(properties_.deviceName); }
	/**
	 * @brief True when `VK_EXT_debug_utils` is enabled on the instance.
	 *
	 * The extension is optional: it is enabled when the loader offers it, and the
	 * command-buffer label entry points are then resolved through
	 * `vkGetDeviceProcAddr`. `HalCapabilities::supportsDebugLabels` mirrors this
	 * flag, so a backend never claims labels it cannot emit.
	 */
	bool debugUtilsEnabled() const noexcept { return debugUtils_; }
	/** @brief True when the instance, device and surface are all valid. */
	bool isValid() const noexcept
	{
		return instance_ != VK_NULL_HANDLE && device_ != VK_NULL_HANDLE && surface_ != VK_NULL_HANDLE;
	}

private:
	/** @brief Destroys the chain in reverse creation order; safe on partial construction. */
	void destroy() noexcept;

	ContextConfig config_;
	VkInstance instance_ = VK_NULL_HANDLE;
	VkSurfaceKHR surface_ = VK_NULL_HANDLE;
	VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
	VkDevice device_ = VK_NULL_HANDLE;
	VkQueue graphicsQueue_ = VK_NULL_HANDLE;
	VkQueue presentQueue_ = VK_NULL_HANDLE;
	VkQueue transferQueue_ = VK_NULL_HANDLE;
	uint32_t graphicsQueueFamily_ = 0;
	uint32_t presentQueueFamily_ = 0;
	uint32_t transferQueueFamily_ = 0;
	bool dedicatedTransferQueue_ = false;
	VkPhysicalDeviceProperties properties_{};
	VkPhysicalDeviceFeatures features_{};
	/** @brief True when `VK_EXT_debug_utils` was enabled on the instance. */
	bool debugUtils_ = false;
	/** @brief Device extensions the logical device was created with. */
	std::vector<std::string> deviceExtensions_;
	/** @brief Enabled `VK_EXT_transform_feedback` features. */
	VkPhysicalDeviceTransformFeedbackFeaturesEXT transformFeedbackFeatures_ {};
	/** @brief Enabled `VK_EXT_mesh_shader` features. */
	VkPhysicalDeviceMeshShaderFeaturesEXT meshShaderFeatures_ {};
	/** @brief Enabled `VK_EXT_fragment_shader_interlock` features. */
	VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT fragmentShaderInterlockFeatures_ {};
	/** @brief Enabled `VK_KHR_fragment_shading_rate` features. */
	VkPhysicalDeviceFragmentShadingRateFeaturesKHR fragmentShadingRateFeatures_ {};
};

}

#endif // KALDIVKCONTEXT_HPP
