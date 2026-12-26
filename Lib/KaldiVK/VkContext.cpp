/**
 * @file VkContext.cpp
 * @brief Implements VkContext.hpp.
 *
 * glad is bootstrapped in three steps, because each step only knows about the
 * entry points of the level below it: global (`vkCreateInstance`), instance
 * (`vkEnumeratePhysicalDevices`, `vkCreateDevice`), then device level.
 */
#include "VkContext.hpp"
#include <Elvavena/Util/Core/ElvDynamicLib.hpp>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace Vk {

namespace {

/** @brief Builds the exception message for a failed Vulkan call. */
[[noreturn]] void throwVkFailure(const char* step, VkResult result)
{
	std::string message = "VkContext: ";
	message += step;
	message += " failed (";
	message += resultName(result);
	message += ")";
	throw std::runtime_error(message);
}

/**
 * @brief Loads the global Vulkan entry points through glad, and pins the loader.
 *
 * The Vulkan loader implements the WSI, and a WSI backend registers per-display teardown hooks
 * through the windowing library (`XESetCloseDisplay` on X11). Unmapping it while a display is
 * still alive makes `XCloseDisplay` call into freed code, so it is pinned to the process. See
 * `Elv::Util::retainLoadedModule`.
 */
void loadGlobalFunctions()
{
	if (gladLoaderLoadVulkan(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE) == 0) {
		throw std::runtime_error("VkContext: the Vulkan loader could not be loaded");
	}
	static constexpr const char* kLoaderModules[] = { "libvulkan.so.1", "libvulkan.so" };
	for (const char* module : kLoaderModules) {
		if (Elv::Util::retainLoadedModule(module)) {
			break;
		}
	}
}

/** @brief True when the instance extension @p name is offered by the loader. */
bool instanceExtensionAvailable(const char* name)
{
	uint32_t count = 0;
	if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS || count == 0) {
		return false;
	}
	std::vector<VkExtensionProperties> available(count);
	if (vkEnumerateInstanceExtensionProperties(nullptr, &count, available.data()) != VK_SUCCESS) {
		return false;
	}
	return std::any_of(available.begin(), available.end(), [name](const VkExtensionProperties& extension) {
		return std::strcmp(extension.extensionName, name) == 0;
	});
}

/** @brief True when the instance layer @p name is installed. */
bool instanceLayerAvailable(const char* name)
{
	uint32_t count = 0;
	if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS || count == 0) {
		return false;
	}
	std::vector<VkLayerProperties> available(count);
	if (vkEnumerateInstanceLayerProperties(&count, available.data()) != VK_SUCCESS) {
		return false;
	}
	return std::any_of(available.begin(), available.end(), [name](const VkLayerProperties& layer) {
		return std::strcmp(layer.layerName, name) == 0;
	});
}

/** @brief True when the physical device offers the extension @p name. */
bool deviceExtensionAvailable(VkPhysicalDevice device, const char* name)
{
	uint32_t count = 0;
	if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS || count == 0) {
		return false;
	}
	std::vector<VkExtensionProperties> available(count);
	if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, available.data()) != VK_SUCCESS) {
		return false;
	}
	return std::any_of(available.begin(), available.end(), [name](const VkExtensionProperties& extension) {
		return std::strcmp(extension.extensionName, name) == 0;
	});
}

/** @brief Queue family indices that the context needs. */
struct QueueSelection {
	uint32_t graphics = 0;
	uint32_t present = 0;
	uint32_t transfer = 0;
	bool dedicatedTransfer = false;
	bool valid = false;
};

/** @brief Finds graphics, present and optional dedicated transfer queue families on @p device. */
QueueSelection selectQueues(VkPhysicalDevice device, VkSurfaceKHR surface)
{
	uint32_t familyCount = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, nullptr);
	if (familyCount == 0) {
		return {};
	}
	std::vector<VkQueueFamilyProperties> families(familyCount);
	vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families.data());

	QueueSelection selection;
	bool haveGraphics = false;
	for (uint32_t index = 0; index < familyCount; ++index) {
		if ((families[index].queueFlags & VK_QUEUE_TRANSFER_BIT) != 0
			&& (families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0
			&& !selection.dedicatedTransfer) {
			selection.transfer = index;
			selection.dedicatedTransfer = true;
		}
		if ((families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
			continue;
		}
		VkBool32 supportsPresent = VK_FALSE;
		if (vkGetPhysicalDeviceSurfaceSupportKHR(device, index, surface, &supportsPresent) != VK_SUCCESS) {
			continue;
		}
		if (!haveGraphics) {
			selection.graphics = index;
			haveGraphics = true;
		}
		if (supportsPresent == VK_TRUE) {
			selection.present = index;
			selection.valid = true;
			// Keep scanning if we haven't checked for a dedicated transfer family yet.
			if (selection.graphics == index && selection.dedicatedTransfer) {
				return selection;
			}
		}
	}
	if (!selection.dedicatedTransfer) {
		selection.transfer = selection.graphics;
	}
	if (!selection.valid && haveGraphics) {
		// Graphics works, presentation does not: the surface is not usable.
		return {};
	}
	return selection;
}

/** @brief Scores a candidate device; higher is better, 0 means unusable. */
int scoreDevice(const VkPhysicalDeviceProperties& properties, int32_t index, const ContextConfig& config)
{
	if (config.preferredDeviceIndex >= 0) {
		return config.preferredDeviceIndex == index ? 100000 : 0;
	}
	if (!config.preferredDeviceName.empty()) {
		const bool matches = std::string_view(properties.deviceName).find(config.preferredDeviceName) != std::string_view::npos;
		return matches ? 100000 : 0;
	}
	int score = 1;
	switch (properties.deviceType) {
		case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: score += config.preferDiscreteGpu ? 100 : 10; break;
		case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score += 50; break;
		case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: score += 40; break;
		case VK_PHYSICAL_DEVICE_TYPE_CPU: score += 1; break;
		default: score += 5; break;
	}
	return score;
}

} // namespace

Context::Context(const Kld::SystemWindowInfo& window, const ContextConfig& config)
	: config_(config)
{
	try {
		loadGlobalFunctions();

		// ── Instance ──────────────────────────────────────────────────────────
		std::vector<const char*> extensions = requiredInstanceExtensions(window.system);
		for (const char* required : extensions) {
			if (!instanceExtensionAvailable(required)) {
				throw std::runtime_error(std::string("VkContext: the Vulkan loader does not offer ") + required);
			}
		}
		// Optional: command-buffer debug labels. Enabling it is what makes
		// HalCapabilities::supportsDebugLabels truthful, so try before falling
		// back to silently dropped labels.
		if (instanceExtensionAvailable(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
			extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
			debugUtils_ = true;
		}
		// Optional: the property/feature query extension the device extensions below are built on
		// (`VK_EXT_transform_feedback`, `VK_EXT_conservative_rasterization`,
		// `VK_KHR_fragment_shading_rate`, `VK_EXT_fragment_shader_interlock` all require it on the
		// *instance*, and this backend reads their feature structs through
		// `vkGetPhysicalDeviceFeatures2KHR`). Without it those device extensions cannot be enabled.
		const bool instanceProperties2 =
			instanceExtensionAvailable(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
		if (instanceProperties2) {
			extensions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
		}

		std::vector<const char*> layers;
		if (config_.enableValidation && instanceLayerAvailable("VK_LAYER_KHRONOS_validation")) {
			layers.push_back("VK_LAYER_KHRONOS_validation");
		}

		const std::string applicationName(config_.applicationName);
		const std::string engineName(config_.engineName);
		VkApplicationInfo applicationInfo{};
		applicationInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		applicationInfo.pApplicationName = applicationName.c_str();
		applicationInfo.applicationVersion = config_.applicationVersion;
		applicationInfo.pEngineName = engineName.c_str();
		applicationInfo.engineVersion = config_.engineVersion;
		applicationInfo.apiVersion = config_.apiVersion;

		VkInstanceCreateInfo instanceInfo{};
		instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		instanceInfo.pApplicationInfo = &applicationInfo;
		instanceInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
		instanceInfo.ppEnabledExtensionNames = extensions.data();
		instanceInfo.enabledLayerCount = static_cast<uint32_t>(layers.size());
		instanceInfo.ppEnabledLayerNames = layers.data();

		VkResult result = vkCreateInstance(&instanceInfo, nullptr, &instance_);
		if (result != VK_SUCCESS) {
			throwVkFailure("vkCreateInstance", result);
		}
		if (gladLoaderLoadVulkan(instance_, VK_NULL_HANDLE, VK_NULL_HANDLE) == 0) {
			throw std::runtime_error("VkContext: the instance entry points could not be loaded");
		}

		surface_ = createSurface(instance_, window);

		// ── Physical device ───────────────────────────────────────────────────
		uint32_t deviceCount = 0;
		result = vkEnumeratePhysicalDevices(instance_, &deviceCount, nullptr);
		if (result != VK_SUCCESS) {
			throwVkFailure("vkEnumeratePhysicalDevices", result);
		}
		if (deviceCount == 0) {
			throw std::runtime_error("VkContext: no Vulkan-capable physical device was found");
		}
		std::vector<VkPhysicalDevice> devices(deviceCount);
		result = vkEnumeratePhysicalDevices(instance_, &deviceCount, devices.data());
		if (result != VK_SUCCESS) {
			throwVkFailure("vkEnumeratePhysicalDevices", result);
		}

		int bestScore = 0;
		QueueSelection bestQueues;
		for (int32_t index = 0; index < static_cast<int32_t>(deviceCount); ++index) {
			const VkPhysicalDevice candidate = devices[static_cast<std::size_t>(index)];
			if (config_.requireSwapchain && !deviceExtensionAvailable(candidate, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
				continue;
			}
			const QueueSelection queues = selectQueues(candidate, surface_);
			if (!queues.valid) {
				continue;
			}
			VkPhysicalDeviceProperties properties{};
			vkGetPhysicalDeviceProperties(candidate, &properties);
			const int score = scoreDevice(properties, index, config_);
			if (score > bestScore) {
				bestScore = score;
				physicalDevice_ = candidate;
				bestQueues = queues;
				properties_ = properties;
			}
		}
		if (physicalDevice_ == VK_NULL_HANDLE) {
			throw std::runtime_error("VkContext: no physical device can present to this window");
		}
		graphicsQueueFamily_ = bestQueues.graphics;
		presentQueueFamily_ = bestQueues.present;
		transferQueueFamily_ = bestQueues.transfer;
		dedicatedTransferQueue_ = bestQueues.dedicatedTransfer;

		// ── Logical device ────────────────────────────────────────────────────
		const float priority = 1.0f;
		std::vector<VkDeviceQueueCreateInfo> queueInfos;
		VkDeviceQueueCreateInfo graphicsQueueInfo{};
		graphicsQueueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		graphicsQueueInfo.queueFamilyIndex = graphicsQueueFamily_;
		graphicsQueueInfo.queueCount = 1;
		graphicsQueueInfo.pQueuePriorities = &priority;
		queueInfos.push_back(graphicsQueueInfo);
		if (presentQueueFamily_ != graphicsQueueFamily_) {
			VkDeviceQueueCreateInfo presentQueueInfo = graphicsQueueInfo;
			presentQueueInfo.queueFamilyIndex = presentQueueFamily_;
			queueInfos.push_back(presentQueueInfo);
		}
		if (transferQueueFamily_ != graphicsQueueFamily_
			&& transferQueueFamily_ != presentQueueFamily_) {
			VkDeviceQueueCreateInfo transferQueueInfo = graphicsQueueInfo;
			transferQueueInfo.queueFamilyIndex = transferQueueFamily_;
			queueInfos.push_back(transferQueueInfo);
		}

		std::vector<const char*> deviceExtensions;
		if (deviceExtensionAvailable(physicalDevice_, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
			deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
			deviceExtensions_.emplace_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
		}
		// Optional extensions: enabled when the device offers them, because the executor uses the
		// entry points they define. Anything the device does *not* offer stays absent from
		// `deviceExtensions_`, which is what makes the matching command report
		// `HalStatusCode::UnsupportedBaseline` instead of calling a null function pointer.
		//
		// Vulkan requires a device extension's own prerequisites to be enabled beside it:
		// the four below are built on `VK_KHR_get_physical_device_properties2` (the *instance*
		// extension enabled above) and `VK_EXT_mesh_shader` on `VK_KHR_spirv_1_4`. Enabling one
		// without them is a validation error and leaves the extension without its guaranteed
		// entry points.
		const auto enableDeviceExtension = [&deviceExtensions, this](const char* name) {
			if (hasDeviceExtension(name)) {
				return;
			}
			deviceExtensions.push_back(name);
			deviceExtensions_.emplace_back(name);
		};
		static constexpr const char* kOptionalDeviceExtensions[] = {
			VK_KHR_STORAGE_BUFFER_STORAGE_CLASS_EXTENSION_NAME
		};
		for (const char* name : kOptionalDeviceExtensions) {
			// The shader modules declare `SPV_KHR_storage_buffer_storage_class` (dxc emits it for
			// the Vulkan 1.0 target), so a device that offers the extension must enable it or
			// `vkCreateShaderModule` is allowed to reject the module.
			if (deviceExtensionAvailable(physicalDevice_, name)) {
				enableDeviceExtension(name);
			}
		}
		if (instanceProperties2) {
			static constexpr const char* kPropertyDependentExtensions[] = {
				VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME,
				VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME,
				VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME
			};
			for (const char* name : kPropertyDependentExtensions) {
				if (deviceExtensionAvailable(physicalDevice_, name)) {
					enableDeviceExtension(name);
				}
			}
			// `VK_KHR_fragment_shading_rate` also requires `VK_KHR_create_renderpass2` beside it,
			// which in turn requires `VK_KHR_multiview` and `VK_KHR_maintenance2` - all four are
			// enabled together or not at all. glad's `vulkan.h` snapshot predates them (only
			// their *names* are needed here, no entry point of any is called), so the strings are
			// spelled out.
			static constexpr const char* kShadingRateExtensions[] = {
				"VK_KHR_maintenance2",
				"VK_KHR_multiview",
				"VK_KHR_create_renderpass2",
				VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME
			};
			bool shadingRateAvailable = true;
			for (const char* name : kShadingRateExtensions) {
				shadingRateAvailable = shadingRateAvailable
					&& deviceExtensionAvailable(physicalDevice_, name);
			}
			if (shadingRateAvailable) {
				for (const char* name : kShadingRateExtensions) {
					enableDeviceExtension(name);
				}
			}
			// Depth/stencil resolve is the Vulkan counterpart of the portable
			// `OpResolveImage2D` depth path. It is a Vulkan 1.2 feature (extension on 1.0/1.1),
			// so it is enabled only when the complete prerequisite set is advertised; callers
			// that need it check `hasDeviceExtension("VK_KHR_depth_stencil_resolve")` and get
			// `UnsupportedBaseline` on older devices.
			static constexpr const char* kDepthResolveExtensions[] = {
				"VK_KHR_maintenance2",
				"VK_KHR_multiview",
				"VK_KHR_create_renderpass2",
				"VK_KHR_depth_stencil_resolve"
			};
			bool depthResolveAvailable = true;
			for (const char* name : kDepthResolveExtensions) {
				depthResolveAvailable = depthResolveAvailable
					&& deviceExtensionAvailable(physicalDevice_, name);
			}
			if (depthResolveAvailable) {
				for (const char* name : kDepthResolveExtensions) {
					enableDeviceExtension(name);
				}
			}
			// `VK_EXT_mesh_shader` is deliberately *not* enabled: it requires `VK_KHR_spirv_1_4`,
			// which requires a Vulkan 1.1 device, and this context is a Vulkan 1.0 profile
			// (`ContextConfig::apiVersion`, glad and VMA all pin 1.0). `meshShaderAvailable()`
			// therefore stays false and `OpCreatePipeline` refuses the mesh/amplification stages
			// with `UnsupportedBaseline` instead of enabling an extension it cannot legally use.
		}

		// Enable every optional feature the device offers. Vulkan validates
		// structures (depth clamp, wide lines, anisotropic samplers, BC formats,
		// independent blend, ...) against the enabled set, and the portable HAL has
		// no per-feature negotiation step, so requesting the whole supported set is
		// both correct and the only way to keep those translations valid.
		VkPhysicalDeviceFeatures supported{};
		vkGetPhysicalDeviceFeatures(physicalDevice_, &supported);
		supported.robustBufferAccess = VK_FALSE;
		supported.sparseBinding = VK_FALSE;
		supported.sparseResidencyBuffer = VK_FALSE;
		supported.sparseResidencyImage2D = VK_FALSE;
		supported.sparseResidencyImage3D = VK_FALSE;
		supported.sparseResidency2Samples = VK_FALSE;
		supported.sparseResidency4Samples = VK_FALSE;
		supported.sparseResidency8Samples = VK_FALSE;
		supported.sparseResidency16Samples = VK_FALSE;
		supported.sparseResidencyAliased = VK_FALSE;
		supported.shaderResourceResidency = VK_FALSE;
		supported.variableMultisampleRate = VK_FALSE;
		supported.inheritedQueries = VK_FALSE;
		features_ = supported;

		// The extension features go through a `pNext` chain: Vulkan 1.0's `pEnabledFeatures`
		// only carries the core feature struct, and asking for an extension feature the device does
		// not have fails device creation - so each one is queried first and enabled only when the
		// matching extension was enabled and the device reports it.
		VkPhysicalDeviceTransformFeedbackFeaturesEXT supportedTransformFeedback {};
		supportedTransformFeedback.sType =
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT;
		VkPhysicalDeviceMeshShaderFeaturesEXT supportedMeshShader {};
		supportedMeshShader.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
		VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT supportedInterlock {};
		supportedInterlock.sType =
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT;
		VkPhysicalDeviceFragmentShadingRateFeaturesKHR supportedShadingRate {};
		supportedShadingRate.sType =
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
		supportedTransformFeedback.pNext = &supportedMeshShader;
		supportedMeshShader.pNext = &supportedInterlock;
		supportedInterlock.pNext = &supportedShadingRate;
		supportedShadingRate.pNext = nullptr;
		// `VK_KHR_get_physical_device_properties2` supplies the only feature-2 query this Vulkan
		// 1.0 loader has; without it (or without the extension on the device) the extension
		// features stay zero and the executor keeps refusing those commands, which is safe.
		if (vkGetPhysicalDeviceFeatures2KHR != nullptr) {
			VkPhysicalDeviceFeatures2 features2 {};
			features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
			features2.pNext = &supportedTransformFeedback;
			vkGetPhysicalDeviceFeatures2KHR(physicalDevice_, &features2);
		}
		transformFeedbackFeatures_ = supportedTransformFeedback;
		transformFeedbackFeatures_.sType =
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT;
		meshShaderFeatures_ = supportedMeshShader;
		meshShaderFeatures_.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
		fragmentShaderInterlockFeatures_ = supportedInterlock;
		fragmentShaderInterlockFeatures_.sType =
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT;
		fragmentShadingRateFeatures_ = supportedShadingRate;
		fragmentShadingRateFeatures_.sType =
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
		// Only an enabled extension may appear in the device's `pNext` chain. A disabled extension
		// keeps its feature struct out of the chain, and the executor refuses the matching command
		// because it cannot be called at all.
		void* featureChain = nullptr;
		const auto linkFeature = [&featureChain](auto& structure) {
			structure.pNext = featureChain;
			featureChain = &structure;
		};
		if (hasDeviceExtension(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME)) {
			linkFeature(transformFeedbackFeatures_);
		}
		if (hasDeviceExtension(VK_EXT_MESH_SHADER_EXTENSION_NAME)) {
			linkFeature(meshShaderFeatures_);
		}
		if (hasDeviceExtension(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME)) {
			linkFeature(fragmentShaderInterlockFeatures_);
		}
		if (hasDeviceExtension(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME)) {
			linkFeature(fragmentShadingRateFeatures_);
		}

		VkDeviceCreateInfo deviceInfo{};
		deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		deviceInfo.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
		deviceInfo.pQueueCreateInfos = queueInfos.data();
		deviceInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
		deviceInfo.ppEnabledExtensionNames = deviceExtensions.data();
		deviceInfo.pEnabledFeatures = &features_;
		deviceInfo.pNext = featureChain;

		result = vkCreateDevice(physicalDevice_, &deviceInfo, nullptr, &device_);
		if (result != VK_SUCCESS) {
			throwVkFailure("vkCreateDevice", result);
		}
		if (gladLoaderLoadVulkan(instance_, physicalDevice_, device_) == 0) {
			throw std::runtime_error("VkContext: the device entry points could not be loaded");
		}

		vkGetDeviceQueue(device_, graphicsQueueFamily_, 0, &graphicsQueue_);
		vkGetDeviceQueue(device_, presentQueueFamily_, 0, &presentQueue_);
		vkGetDeviceQueue(device_, transferQueueFamily_, 0, &transferQueue_);
	} catch (...) {
		destroy();
		throw;
	}
}

void Context::destroy() noexcept
{
	if (device_ != VK_NULL_HANDLE) {
		vkDeviceWaitIdle(device_);
		vkDestroyDevice(device_, nullptr);
		device_ = VK_NULL_HANDLE;
	}
	if (surface_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE) {
		vkDestroySurfaceKHR(instance_, surface_, nullptr);
		surface_ = VK_NULL_HANDLE;
	}
	if (instance_ != VK_NULL_HANDLE) {
		vkDestroyInstance(instance_, nullptr);
		instance_ = VK_NULL_HANDLE;
	}
	// No `gladLoaderUnloadVulkan()`: it would `dlclose` the loader whose WSI teardown hooks a
	// host's later `XCloseDisplay` still reaches. The loader is pinned; the entry points are
	// process-wide, so there is nothing per-context to release.
}

Context::~Context()
{
	destroy();
}

}
