#ifndef KALDID3D12DEVICE_HPP
#define KALDID3D12DEVICE_HPP
/**
 * @file KaldiD3D12Device.hpp
 * @brief Direct3D 12 implementation of the Kaldi rendering device contract.
 *
 * @section kaldid3d12_device_ownership Device ownership
 *
 * The device owns a `D3D12::Context` - the `ID3D12Device`, its command queue,
 * swap chain, descriptor heaps and per-frame allocators. That context is only
 * *definable* on Windows, so the header forward-declares it and the
 * implementation creates it inside `_WIN32`. On any other platform the windowed
 * constructor throws `std::runtime_error` and the device stays detached
 * (`hasContext() == false`, `capabilities()` reports nothing).
 *
 * `capabilities()` is probed from the owned device through
 * `D3D12::probeCapabilities()`. `processCommandQueue()` runs commands on
 * `D3D12::CommandExecutor`, which owns the command lists, descriptor rings, upload
 * ring and the fence-checked retirement queue for destroyed COM objects.
 *
 * @note `KaldiD3D12.pro` compiles the Direct3D translation units on Windows, and on Linux too
 * when the meson-built vkd3d-proton install exists under `build/` (`CONFIG += kaldi_d3d_native`,
 * `MH_KALDI_D3D_NATIVE`). On Linux with an XCB window, presentation uses a readback + `xcb_put_image`
 * software swap-chain over a real D3D12 render target (since vkd3d-proton has no working DXGI
 * swap-chain handoff on Linux); without a window it stays offscreen
 * (`docs/graphics/DIRECT3D_NATIVE.md`).
 */
#include <Kaldi/KldDevice.hpp>
#include "KldImplLib.h"
#include <span>

namespace D3D12 {

/** @brief Owns the D3D12 device, queues, heaps and swap chain. Windows-only. */
class Context;

/** @brief Executes Kaldi command queues on the owned device. Windows-only. */
class CommandExecutor;

/**
 * @brief Direct3D 12 implementation of the Kaldi rendering device contract.
 */
class MH_KALDI_IMPL_API Device : public Kld::Device
{
public:
	/** @brief Creates a detached device without a context. */
	Device();

	/**
	 * @brief Creates the D3D12 device and swap chain for @p window.
	 * @throws std::runtime_error On non-Windows platforms, where the backend
	 *         cannot exist at all.
	 * @throws std::invalid_argument When @p window has no Win32 handle.
	 * @throws std::runtime_error When device, queue or swap-chain creation fails.
	 */
	explicit Device(const Kld::SystemWindowInfo& window);

	/** @brief Waits for the queue to drain and releases every object. */
	~Device() override;

	Device(const Device&) = delete;
	Device& operator=(const Device&) = delete;
	Device(Device&&) = delete;
	Device& operator=(Device&&) = delete;

	/** @brief The capabilities probed from the owned device, or none when detached. */
	const Kld::HalCapabilities& capabilities() const noexcept override;

	/**
	 * @brief Executes @p commands on the owned device.
	 * @return `UnsupportedBaseline` for a detached device, otherwise the executor's status.
	 */
	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp> commands) override;

	/** @brief The owned executor, or @c nullptr for a detached device. */
	CommandExecutor* executor() noexcept { return executor_; }

	/** @brief The owned context, or @c nullptr for a detached device. */
	Context* context() noexcept { return context_; }
	/** @brief The owned context, or @c nullptr for a detached device. */
	const Context* context() const noexcept { return context_; }
	/** @brief True when the device owns a D3D12 context. */
	bool hasContext() const noexcept { return context_ != nullptr; }

	/** @brief "Direct3D 12", or "none" when the device is detached. */
	const char* apiName() const noexcept;

private:
	// A raw pointer keeps this header compilable without <d3d12.h>; the
	// destructor deletes the context in the translation unit that defines it.
	Context* context_ = nullptr;
	CommandExecutor* executor_ = nullptr;
#if defined(MH_KALDI_D3D_NATIVE)
	/** @brief Owned DXVK XCB window descriptor backing the software present path. */
	void* nativeWindow_ = nullptr;
#endif
	Kld::HalCapabilities capabilities_ = Kld::halCapabilitiesNone();
};

}

#endif // KALDID3D12DEVICE_HPP
