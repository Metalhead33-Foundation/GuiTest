#include "KaldiVulkanDevice.hpp"
#include "VkCapabilities.hpp"
#include "VkPipelineCache.hpp"
#include <stdexcept>
#include <string>

namespace {
/**
 * @brief Last failure recorded on this thread.
 *
 * Creation failures and command failures both land here, so `kld_get_last_error_message()`
 * reports a real message for either; a successful call leaves it untouched.
 */
thread_local std::string vkLastError;

/** @brief Records @p status in the thread-local error slot when it is a failure. */
void recordFailure(const Kld::HalStatus& status)
{
	if (status.ok()) {
		return;
	}
	vkLastError = status.message != nullptr ? status.message : "command queue failed";
}
}

namespace Vk {

Device::Device() = default;

Device::Device(const Kld::SystemWindowInfo& window, const ContextConfig& config)
	: context_(std::make_unique<Context>(window, config))
{
	capabilities_ = probeCapabilities(*context_);
	executor_ = std::make_unique<CommandExecutor>(*context_, capabilities_);
}

Device::~Device() = default;

Kld::HalStatus Device::processCommandQueue(std::span<const Kld::GfxOp> commands)
{
	if (executor_ == nullptr) {
		vkLastError = "the device has no Vulkan context to execute commands on";
		return Kld::HalStatus { Kld::HalStatusCode::InitializationFailed,
					vkLastError.c_str() };
	}
	const Kld::HalStatus status = executor_->process(commands);
	recordFailure(status);
	return status;
}

Kld::GpuMemoryTelemetry Device::queryMemoryTelemetry() const noexcept
{
	if (executor_ == nullptr) {
		return Kld::GpuMemoryTelemetry {};
	}
	return executor_->memory().queryMemoryTelemetry();
}

const char* Device::lastDiagnosticBreadcrumb() const noexcept
{
	if (executor_ == nullptr) {
		return "";
	}
	return executor_->lastBreadcrumb();
}

void Device::setUploadBudget(Kld::StagingUploadBudget budget) noexcept
{
	if (executor_ != nullptr) {
		executor_->setUploadBudget(budget);
	}
}

Kld::StagingUploadBudget Device::uploadBudget() const noexcept
{
	if (executor_ == nullptr) {
		return Kld::StagingUploadBudget {};
	}
	return executor_->uploadBudget();
}

Kld::HalStatus Device::flushAsyncUploads()
{
	if (executor_ == nullptr) {
		return Kld::HalOk;
	}
	const Kld::HalStatus status = executor_->flushAsyncUploads();
	recordFailure(status);
	return status;
}

Kld::StagingUploadStats Device::stagingUploadStats() const noexcept
{
	if (executor_ == nullptr) {
		return Kld::StagingUploadStats {};
	}
	return executor_->stagingUploadStats();
}

const char* Device::apiName() const noexcept
{
	return context_ != nullptr ? "Vulkan" : "none";
}

}

MhRenderingDeviceHandle kld_create_rendering_device(const Kld::SystemWindowInfo* window_info, const MhRenderingDeviceCreationInfo* creationInfo)
{
	if (window_info == nullptr) {
		vkLastError = "kld_create_rendering_device: window_info is null";
		return nullptr;
	}
	try {
		// The swapchain derives its extent from the surface; the one creation flag this backend
		// reads is the 10-bit presentation opt-in (`ContextConfig::tenBitOutput`).
		Vk::ContextConfig config;
		if (creationInfo != nullptr) {
			config.tenBitOutput = creationInfo->tenBitOutput;
			if (creationInfo->presentMode == 1) {
				config.presentMode = Kld::PresentMode::Immediate;
			} else if (creationInfo->presentMode == 3) {
				config.presentMode = Kld::PresentMode::Mailbox;
			} else {
				config.presentMode = Kld::PresentMode::Fifo;
			}
			config.maxFramesInFlight = creationInfo->maxFramesInFlight;
		}
		return reinterpret_cast<MhRenderingDeviceHandle>(new Vk::Device(*window_info, config));
	} catch (const std::exception& error) {
		vkLastError = error.what();
		return nullptr;
	}
}
void kld_destroy_rendering_device(MhRenderingDeviceHandle device)
{
	delete reinterpret_cast<Vk::Device*>(device);
}
const char* kld_get_renderer_name(void)
{
	return "Vulkan Renderer";
}
const char* kld_get_version(void)
{
	return "0.1.0";
}
const char* kld_get_last_error_message(void)
{
	return vkLastError.empty() ? nullptr : vkLastError.c_str();
}
int kld_attach_shader_cache(const MhShaderCacheBinding* binding)
{
	if (binding == nullptr) {
		Vk::PipelineCacheStore::detach();
		return 0;
	}
	Vk::PipelineCacheStore::attach(
		static_cast<Elv::Io::System*>(binding->ioSystem),
		binding->directory != nullptr ? binding->directory : "",
		binding->log,
		binding->logUserData);
	return Vk::PipelineCacheStore::attached() ? 1 : 0;
}
