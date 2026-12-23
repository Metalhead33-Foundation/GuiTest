#ifndef KALDID3D11DEVICE_HPP
#define KALDID3D11DEVICE_HPP
/**
 * @file KaldiD3D11Device.hpp
 * @brief Direct3D 11 implementation of the Kaldi rendering device contract.
 *
 * @section kaldid3d11_device_ownership Device ownership
 *
 * The device owns a `D3D11::Context` - the `ID3D11Device`, its immediate context
 * and the swap chain - exactly like the GL backends own their context. That
 * context is only *definable* on Windows, so the header forward-declares it and
 * the implementation creates it inside `_WIN32`. On any other platform the
 * windowed constructor throws `std::runtime_error` and the device stays detached
 * (`hasContext() == false`, `capabilities()` reports nothing), which keeps the
 * class usable - and honest - from portable code.
 *
 * `capabilities()` is probed from the owned device through `D3D11::probeCapabilities()`, and
 * `processCommandQueue()` runs the commands on `D3D11::CommandExecutor`, which owns the handle
 * registries and translates the whole `Kld::Opcode` vocabulary onto the immediate context.
 *
 * @note `KaldiD3D11.pro` compiles the Direct3D translation units on Windows, and on Linux too
 * when the meson-built DXVK Native install exists under `build/` (`CONFIG += kaldi_d3d_native`,
 * `MH_KALDI_D3D_NATIVE`). The windowed constructor then takes an XCB window descriptor and
 * builds the `dxvk_xcb_window` the context wants; see `docs/graphics/DIRECT3D_NATIVE.md`.
 */
#include <Kaldi/KldDevice.hpp>
#include "KldImplLib.h"
#include <span>

namespace D3D11 {

/** @brief Owns the D3D11 device, immediate context and swap chain. Windows-only. */
class Context;

/** @brief Executes Kaldi command queues on the owned immediate context. Windows-only. */
class CommandExecutor;

/**
 * @brief Direct3D 11 implementation of the Kaldi rendering device contract.
 */
class MH_KALDI_IMPL_API Device : public Kld::Device
{
public:
	/** @brief Creates a detached device without a context. */
	Device();

	/**
	 * @brief Creates the D3D11 device and swap chain for @p window.
	 * @throws std::runtime_error On non-Windows platforms, where the backend
	 *         cannot exist at all.
	 * @throws std::invalid_argument When @p window has no Win32 handle.
	 * @throws std::runtime_error When device or swap-chain creation fails.
	 */
	explicit Device(const Kld::SystemWindowInfo& window);

	/** @brief Releases the context, swap chain and device. */
	~Device() override;

	Device(const Device&) = delete;
	Device& operator=(const Device&) = delete;
	Device(Device&&) = delete;
	Device& operator=(Device&&) = delete;

	/** @brief The capabilities probed from the owned device, or none when detached. */
	const Kld::HalCapabilities& capabilities() const noexcept override;

	/**
	 * @brief Executes @p commands on the owned immediate context.
	 * @return `UnsupportedBaseline` for a detached device (there is nothing to execute on),
	 *         otherwise the executor's own status.
	 */
	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp> commands) override;

	/** @brief The owned executor, or @c nullptr for a detached device. */
	CommandExecutor* executor() noexcept { return executor_; }

	/** @brief The owned context, or @c nullptr for a detached device. */
	Context* context() noexcept { return context_; }
	/** @brief The owned context, or @c nullptr for a detached device. */
	const Context* context() const noexcept { return context_; }
	/** @brief True when the device owns a D3D11 context. */
	bool hasContext() const noexcept { return context_ != nullptr; }

	/** @brief "Direct3D 11", or "none" when the device is detached. */
	const char* apiName() const noexcept;

private:
	// The `dxvk_xcb_window` of a DXVK Native build, owned as `void*` so the header needs neither
	// that struct nor a conditional layout; null on Windows and in the stub build.
	void* nativeWindow_ = nullptr;
	// A raw pointer keeps this header compilable without <d3d11.h>; the
	// destructor deletes the context in the translation unit that defines it.
	Context* context_ = nullptr;
	CommandExecutor* executor_ = nullptr;
	Kld::HalCapabilities capabilities_ = Kld::halCapabilitiesNone();
};

}

#endif // KALDID3D11DEVICE_HPP
