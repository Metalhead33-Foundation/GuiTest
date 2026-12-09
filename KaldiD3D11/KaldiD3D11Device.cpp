#include "KaldiD3D11Device.hpp"
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include "D3D11Capabilities.hpp"
#include "D3D11CommandExecutor.hpp"
#include "D3D11Context.hpp"
#endif

namespace {
/** @brief Last `kld_create_rendering_device` failure on this thread. */
thread_local std::string d3d11LastError;
}

namespace D3D11 {

Device::Device() = default;

Device::Device(const Kld::SystemWindowInfo& window)
{
#ifndef _WIN32
	(void)window;
	throw std::runtime_error(
		"KaldiD3D11: the Direct3D 11 backend is only available on Windows");
#else
	if (window.window == nullptr) {
		throw std::invalid_argument("KaldiD3D11: the window descriptor has no Win32 handle");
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
	// `Context` and `CommandExecutor` are only defined in a Windows translation unit, so the
	// deletes have to live in the platform-specific branch. The executor goes first: it holds
	// views into the device the context owns.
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
		"the Direct3D 11 backend is detached: it owns no device to execute on";
	return Kld::HalStatus { Kld::HalStatusCode::UnsupportedBaseline, message };
}

const char* Device::apiName() const noexcept
{
	return context_ != nullptr ? "Direct3D 11" : "none";
}

}

MhRenderingDeviceHandle kld_create_rendering_device(const Kld::SystemWindowInfo* window_info,
						    const MhRenderingDeviceCreationInfo* creationInfo)
{
	// The drawable is already sized by the windowing layer, so `width`/`height` are advisory.
	// `targetIndependentRaster` is a real request (`D3D_FEATURE_LEVEL_11_1` reports whether the
	// device rasterises independently of the render-target format), but nothing in this backend
	// reads it yet: the device is created from `D3D11::ContextConfig`, which has no field for it.
	// Until that plumb-through exists the flag is expressible in the HAL and *pending* here, which
	// is exactly what `D3D::FeatureStatus::BackendPending` reports for `TargetIndependentRaster`.
	(void)creationInfo;
	if (window_info == nullptr) {
		d3d11LastError = "kld_create_rendering_device: window_info is null";
		return nullptr;
	}
	try {
		return reinterpret_cast<MhRenderingDeviceHandle>(new D3D11::Device(*window_info));
	} catch (const std::exception& error) {
		d3d11LastError = error.what();
		return nullptr;
	}
}
void kld_destroy_rendering_device(MhRenderingDeviceHandle device)
{
	delete reinterpret_cast<D3D11::Device*>(device);
}
const char* kld_get_renderer_name(void)
{
	return "Direct3D11 Renderer";
}
const char* kld_get_version(void)
{
	return "0.0.1";
}
const char* kld_get_last_error_message(void)
{
	return d3d11LastError.empty() ? nullptr : d3d11LastError.c_str();
}
