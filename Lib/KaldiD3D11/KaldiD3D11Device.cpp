#include "KaldiD3D11Device.hpp"
#include <stdexcept>
#include <string>
#if defined(_WIN32) || defined(MH_KALDI_D3D_NATIVE)
#include "D3D11Capabilities.hpp"
#include "D3D11CommandExecutor.hpp"
#include "D3D11Context.hpp"
#endif
#if defined(MH_KALDI_D3D_NATIVE)
// DXVK Native: the `HWND` a Direct3D 11 context takes is a `dxvk_xcb_window`, not an XID, so the
// window descriptor is turned into one here (`docs/graphics/DIRECT3D_NATIVE.md`).
#include <wsi/native_xcb.h>
#include <xcb/xcb.h>
#include <cstdint>
#include <cstdlib>
#include <memory>
#endif

namespace {
/** @brief Last `kld_create_rendering_device` failure on this thread. */
thread_local std::string d3d11LastError;
}

namespace D3D11 {

Device::Device() = default;

Device::Device(const Kld::SystemWindowInfo& window)
{
#if !defined(_WIN32) && !defined(MH_KALDI_D3D_NATIVE)
	(void)window;
	throw std::runtime_error(
		"KaldiD3D11: the Direct3D 11 backend is only available on Windows");
#else
#if defined(MH_KALDI_D3D_NATIVE)
	// The swap chain keeps reading the XCB WSI struct for as long as it exists, so the device
	// owns it next to the context.
	if (window.system != Kld::WindowSystem::Xcb || window.display == nullptr || window.window == nullptr) {
		throw std::invalid_argument("KaldiD3D11: the DXVK Native build needs an XCB window");
	}
	auto native = std::make_unique<dxvk_xcb_window>();
	native->connection = static_cast<xcb_connection_t*>(window.display);
	native->window = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(window.window));
	// The client area is the drawable's own geometry: the window descriptor carries no extent.
	const xcb_get_geometry_cookie_t cookie = xcb_get_geometry(native->connection, native->window);
	if (xcb_get_geometry_reply_t* geometry = xcb_get_geometry_reply(native->connection, cookie, nullptr)) {
		native->width = geometry->width;
		native->height = geometry->height;
		std::free(geometry);
	}
	// DXVK Native refuses to guess a WSI driver off Windows unless `DXVK_WSI_DRIVER` is set.
	::setenv("DXVK_WSI_DRIVER", "XCB", 0);
	context_ = new Context(native.get());
#else
	if (window.window == nullptr) {
		throw std::invalid_argument("KaldiD3D11: the window descriptor has no Win32 handle");
	}
	context_ = new Context(window.window);
#endif
	try {
		capabilities_ = probeCapabilities(context_->device());
		executor_ = new CommandExecutor(*context_, capabilities_);
#if defined(MH_KALDI_D3D_NATIVE)
		nativeWindow_ = native.release();
#endif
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
#if defined(_WIN32) || defined(MH_KALDI_D3D_NATIVE)
	// `Context` and `CommandExecutor` are only defined in a backend translation unit, so the
	// deletes have to live in the platform-specific branch. The executor goes first: it holds
	// views into the device the context owns.
	delete executor_;
	delete context_;
#endif
#if defined(MH_KALDI_D3D_NATIVE)
	// The context has released the swap chain, which held the only reference to the XCB struct.
	delete static_cast<dxvk_xcb_window*>(nativeWindow_);
#endif
	nativeWindow_ = nullptr;
	executor_ = nullptr;
	context_ = nullptr;
}

const Kld::HalCapabilities& Device::capabilities() const noexcept
{
	return capabilities_;
}

Kld::HalStatus Device::processCommandQueue(std::span<const Kld::GfxOp> commands)
{
#if defined(_WIN32) || defined(MH_KALDI_D3D_NATIVE)
	// `CommandExecutor` is only defined in a backend translation unit.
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
