#include "KaldiD3D12Device.hpp"
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include "D3D12Capabilities.hpp"
#include "D3D12CommandExecutor.hpp"
#include "D3D12Context.hpp"
#endif

namespace {
/** @brief Last `kld_create_rendering_device` failure on this thread. */
thread_local std::string d3d12LastError;
}

namespace D3D12 {

Device::Device() = default;

Device::Device(const Kld::SystemWindowInfo& window)
{
#ifndef _WIN32
	(void)window;
	throw std::runtime_error(
		"KaldiD3D12: the Direct3D 12 backend is only available on Windows");
#else
	if (window.window == nullptr) {
		throw std::invalid_argument("KaldiD3D12: the window descriptor has no Win32 handle");
	}
	context_ = new Context(window.window);
	try {
		capabilities_ = probeCapabilities(context_->device());
		executor_ = new CommandExecutor(*context_, capabilities_);
	} catch (...) {
		delete executor_;
		executor_ = nullptr;
		delete context_;
		context_ = nullptr;
		throw;
	}
#endif
}

Device::~Device()
{
#ifdef _WIN32
	// The executor holds command lists, heaps and views into the device the context owns, so it
	// must be destroyed before the context, just like the Direct3D 11 device.
	delete executor_;
	delete context_;
#endif
	executor_ = nullptr;
	context_ = nullptr;
}

const Kld::HalCapabilities& Device::capabilities() const noexcept
{
	return capabilities_;
}

Kld::HalStatus Device::processCommandQueue(std::span<const Kld::GfxOp> commands)
{
#ifdef _WIN32
	// `CommandExecutor` is only defined in a Windows translation unit.
	if (executor_ != nullptr) {
		return executor_->process(commands);
	}
#else
	(void)commands;
#endif
	static constexpr char message[] =
		"the Direct3D 12 backend is detached: it owns no device to execute on";
	return Kld::HalStatus { Kld::HalStatusCode::UnsupportedBaseline, message };
}

const char* Device::apiName() const noexcept
{
	return context_ != nullptr ? "Direct3D 12" : "none";
}

}

MhRenderingDeviceHandle kld_create_rendering_device(const Kld::SystemWindowInfo* window_info,
						    const MhRenderingDeviceCreationInfo* creationInfo)
{
	// The drawable is already sized by the windowing layer, so `width`/`height` are advisory.
	// `targetIndependentRaster` is a real request - Direct3D 12 reports
	// `D3D12_FEATURE_D3D12_OPTIONS::TargetIndependentRasterization` - but nothing in this backend
	// reads it yet: the device is created from `D3D12::ContextConfig`, which has no field for it.
	// Until that plumb-through exists the flag is expressible in the HAL and *pending* here, which
	// is what `D3D::FeatureStatus::BackendPending` reports for `TargetIndependentRaster`.
	(void)creationInfo;
	if (window_info == nullptr) {
		d3d12LastError = "kld_create_rendering_device: window_info is null";
		return nullptr;
	}
	try {
		return reinterpret_cast<MhRenderingDeviceHandle>(new D3D12::Device(*window_info));
	} catch (const std::exception& error) {
		d3d12LastError = error.what();
		return nullptr;
	}
}
void kld_destroy_rendering_device(MhRenderingDeviceHandle device)
{
	delete reinterpret_cast<D3D12::Device*>(device);
}
const char* kld_get_renderer_name(void)
{
	return "Direct3D12 Renderer";
}
const char* kld_get_version(void)
{
	return "0.0.1";
}
const char* kld_get_last_error_message(void)
{
	return d3d12LastError.empty() ? nullptr : d3d12LastError.c_str();
}
