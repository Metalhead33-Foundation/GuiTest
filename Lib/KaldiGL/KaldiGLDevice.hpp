#ifndef KALDIGLDEVICE_HPP
#define KALDIGLDEVICE_HPP
/**
 * @file KaldiGLDevice.hpp
 * @brief OpenGL implementation of the Kaldi rendering device contract.
 *
 * The device owns the GL context (EGL or GLX, see `GlContext.hpp`) and therefore
 * the window-system half of the backend. `capabilities()` is probed from that
 * context during construction; `processCommandQueue()` is still unimplemented, so
 * `Device` remains abstract until the command-queue implementation lands.
 *
 * @section kaldigl_device_lifetime Lifetime
 *
 * The context is created and made current on the calling thread, and the GL
 * entry points are loaded for it. Until the backend grows a threading model, the
 * same thread must be used for recording and presenting; the destructor releases
 * the context and unloads the entry points again.
 */
#include <Kaldi/KldDevice.hpp>
#include "GlCommandExecutor.hpp"
#include "GlContext.hpp"
#include "KldImplLib.h"
#include <memory>
#include <span>

namespace GL {
/**
 * @brief OpenGL implementation of the Kaldi rendering device contract.
 *
 * The device owns the context and a `CommandExecutor`; `capabilities()` is probed
 * from the context in the constructor and `processCommandQueue()` delegates to
 * the executor. See `GlCommandExecutor.hpp` for the implemented command set and
 * the deliberate `UnsupportedBaseline` gaps.
 */
class MH_KALDI_IMPL_API Device : public Kld::Device
{
public:
	/** @brief Creates a detached device without a context. */
	Device();

	/**
	 * @brief Creates a device and a GL context for @p window.
	 * @param window Native handles of the window to render into.
	 * @param config Context request plus command-executor policy.
	 * @throws std::invalid_argument When @p window has no usable native drawable.
	 * @throws std::runtime_error When context creation or GL loading fails.
	 */
	explicit Device(const Kld::SystemWindowInfo& window, const DeviceConfig& config = defaultDeviceConfig());

	/**
	 * @brief Convenience overload using the default command-executor policy.
	 * @param window Native handles of the window to render into.
	 * @param config Requested context version, profile and buffer sizes.
	 */
	explicit Device(const Kld::SystemWindowInfo& window, const ContextConfig& config);

	/** @brief Releases the executor, the context and the GL entry points. */
	~Device() override;

	Device(const Device&) = delete;
	Device& operator=(const Device&) = delete;
	Device(Device&&) = delete;
	Device& operator=(Device&&) = delete;

	/** @brief The capabilities probed from the owned context, or none when detached. */
	const Kld::HalCapabilities& capabilities() const override { return capabilities_; }

	/** @brief Executes the command queue through the owned GL executor. */
	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp> commands) override;

	/** @brief Queries live GPU memory telemetry when vendor GL extensions expose it. */
	Kld::GpuMemoryTelemetry queryMemoryTelemetry() const noexcept override;

	/** @brief Returns the last debug-label/opcode breadcrumb captured on failure. */
	const char* lastDiagnosticBreadcrumb() const noexcept override;

	/** @brief Configures the per-flush budget for time-sliced staging uploads (HAL 1.1). */
	void setUploadBudget(Kld::StagingUploadBudget budget) noexcept override;
	/** @brief Returns the active time-sliced staging upload budget (HAL 1.1). */
	Kld::StagingUploadBudget uploadBudget() const noexcept override;
	/** @brief Drains queued async staging uploads up to budget (HAL 1.1). */
	Kld::HalStatus flushAsyncUploads() override;
	/** @brief Returns staging upload scheduler telemetry (HAL 1.1). */
	Kld::StagingUploadStats stagingUploadStats() const noexcept override;

	/** @brief The owned context, or @c nullptr for a detached device. */
	Context* context() noexcept { return context_.get(); }
	/** @brief The owned context, or @c nullptr for a detached device. */
	const Context* context() const noexcept { return context_.get(); }
	/** @brief The owned command executor, or @c nullptr for a detached device. */
	CommandExecutor* executor() noexcept { return executor_.get(); }
	/** @brief The owned command executor, or @c nullptr for a detached device. */
	const CommandExecutor* executor() const noexcept { return executor_.get(); }
	/** @brief True when the device owns a context. */
	bool hasContext() const noexcept { return context_ != nullptr; }

	/** @brief "EGL", "GLX", or "none" when the device is detached. */
	const char* apiName() const noexcept;

	/**
	 * @brief Presents the drawable.
	 * @throws std::logic_error When the device has no context.
	 */
	void swapBuffers();

private:
	std::unique_ptr<Context> context_;
	std::unique_ptr<CommandExecutor> executor_;
	Kld::HalCapabilities capabilities_ = Kld::halCapabilitiesNone();
};
}
#endif // KALDIGLDEVICE_HPP

