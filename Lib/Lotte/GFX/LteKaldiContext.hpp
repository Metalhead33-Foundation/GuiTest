#ifndef LTEKALDICONTEXT_HPP
#define LTEKALDICONTEXT_HPP
/**
 * @file LteKaldiContext.hpp
 * @brief Lotte's rendering context: a Kaldi backend loaded at run time, its device, and the frame loop.
 *
 * This is the promoted form of `Sandbox/KaldiContext.{hpp,cpp}`. The reasoning did
 * not change - a host should *pick* a backend, not link one, because the backends
 * are separate shared libraries that export one C ABI and cannot be linked side by
 * side - but the ownership now belongs to Lotte so every consumer of the graphics
 * stack gets the same loader, resource factory and frame recording.
 *
 * @section lte_kaldi_context_frame Frame protocol
 *
 * A frame is a command batch, not an API call sequence:
 *
 * @code
 * context.beginFrame();        // BeginFrame + ClearColorAttachment
 * renderer.render(...);        // draws record into the same dispatcher
 * context.endFrame();          // EndFrame + Present, then swap and submit
 * @endcode
 *
 * `beginFrame()`/`endFrame()` are the only places that submit, so resources created
 * between them travel in the same command span as the frame that first uses them.
 *
 * @section lte_kaldi_context_lifetime Lifetime
 *
 * The backend library is declared before the device and destroyed last: the device
 * object and its virtual table live inside it, so `kld_destroy_rendering_device()`
 * runs first, `dlclose` second.
 *
 * Every `Lotte::Texture`/`Buffer`/`Pipeline` proxy created through `resources()`
 * records its destroy command into this context's dispatcher when the proxy dies,
 * so proxies must be destroyed **before** the context. Declare the context first
 * among the graphics members of a host class and the member order guarantees it.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Kaldi/KaldiLib.h>
#include <Kaldi/KldDevice.hpp>
#include <Kaldi/KldHal.hpp>
#include <Elvavena/Util/Core/ElvDynamicLib.hpp>
#include <Kaldi/KldNativeWindow.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Everything a context needs beyond the window and its size. */
struct KaldiContextSettings {
	/**
	 * @brief Backend library to load.
	 *
	 * Either a path or a plain soname (`libKaldiVK.so`, `libKaldiGL.so`, `libKaldiGLES.so`). A
	 * plain soname is looked up in the executable's directory first - the shipped-game layout -
	 * and only then through the loader's search path (`Elv::Util::resolveModulePath`).
	 */
	std::string backendLibrary = "libKaldiVK.so";
	/** @brief Linear RGBA the window is cleared to every frame. */
	float clearColor[4] = { 0.05f, 0.06f, 0.09f, 1.0f };
	/**
	 * @brief Opt-in for a 10-bit presentation (`MhRenderingDeviceCreationInfo::tenBitOutput`).
	 *
	 * Passive: the backend presents 8 bits unless this is set, and even then only a backend whose
	 * surface offers a 10-bit format takes it. Ask @ref KaldiContext::device's
	 * `capabilities().presentationFormat` what the device actually presents with.
	 */
	bool tenBitOutput = false;
	/**
	 * @brief Optional store for backend-side shader artefacts.
	 *
	 * A backend that links shaders itself can keep the driver's compiled program,
	 * which is the only artefact that also removes the driver's compile from a warm
	 * start. It receives this system and @ref shaderCacheDirectory through the
	 * optional `kld_attach_shader_cache` export; backends without that export
	 * (KaldiVK consumes SPIR-V directly) ignore both fields.
	 */
	Elv::Io::System* shaderCacheSystem = nullptr;
	/** @brief Cache root handed to the backend; it appends `gl` or `gles` itself. */
	std::string shaderCacheDirectory = "/shadercache";
	/** @brief Optional sink for the backend's own cache diagnostics. */
	void (*shaderCacheLog)(void* userData, const char* message) = nullptr;
	/** @brief Forwarded to @ref shaderCacheLog unchanged. */
	void* shaderCacheLogUserData = nullptr;
};

/** @brief Run-time-loaded Kaldi backend, its device, and the recording dispatcher. */
class MH_LOTTE_API KaldiContext {
public:
	/**
	 * @brief Loads @p settings.backendLibrary and creates its device for @p window.
	 * @param window Native handles of the window to render into.
	 * @param width Initial surface width in device pixels.
	 * @param height Initial surface height in device pixels.
	 * @param settings Backend selection and clear colour.
	 * @throws std::runtime_error When the library cannot be loaded, does not export
	 *         the backend entry points, or refuses to create a device. The message
	 *         carries the backend's own diagnostics when it has any.
	 */
	KaldiContext(const Kld::SystemWindowInfo& window, std::uint16_t width, std::uint16_t height,
		     const KaldiContextSettings& settings = {});

	/** @brief Destroys the device, then unloads the backend library. */
	~KaldiContext();

	KaldiContext(const KaldiContext&) = delete;
	KaldiContext& operator=(const KaldiContext&) = delete;
	KaldiContext(KaldiContext&&) = delete;
	KaldiContext& operator=(KaldiContext&&) = delete;

	/** @brief The loaded device, or @c nullptr when the backend declined to create one. */
	Kld::Device* device() const noexcept { return device_; }
	/** @brief True when a device exists and can be submitted to. */
	bool isValid() const noexcept { return device_ != nullptr; }

	/** @brief The portable capability snapshot of the device. */
	const Kld::HalCapabilities& capabilities() const noexcept { return capabilities_; }

	/** @brief The backend's own name, for logs (`kld_get_renderer_name`). */
	std::string_view rendererName() const noexcept { return rendererName_; }
	/** @brief The backend library version string (`kld_get_version`). */
	std::string_view backendVersion() const noexcept { return backendVersion_; }
	/** @brief The HAL contract version the device reports. */
	std::string halVersionName() const;

	/**
	 * @brief Reports whether the backend accepted a shader-artefact store.
	 * @return True when the backend exports `kld_attach_shader_cache`, a store was
	 *         configured and the attach call succeeded.
	 */
	bool hasShaderCache() const noexcept { return attachedShaderCache_; }

	/** @brief The dispatcher every resource and frame command is recorded into. */
	CommandBuffer& commands() noexcept { return commands_; }
	/** @brief The resource factory bound to @ref commands() and @ref device(). */
	ResourceFactory& resources() noexcept { return resources_; }

	/** @brief Replaces the clear colour used by @ref beginFrame(). */
	void setClearColor(const float (&color)[4]) noexcept;
	/** @brief The clear colour used by @ref beginFrame(). */
	const float (&clearColor() const noexcept)[4] { return clearColor_; }

	/**
	 * @brief Records `BeginFrame` and clears the default framebuffer.
	 * @return `Succeeded`, or a status describing why the frame could not start.
	 */
	Kld::HalStatus beginFrame();
	/**
	 * @brief Records `EndFrame` and `Present`, then swaps and submits the batch.
	 * @return The device's status for the whole frame.
	 */
	Kld::HalStatus endFrame();
	/** @brief Swaps and submits whatever has been recorded so far. */
	Kld::HalStatus submit();

	/**
	 * @brief Recreates the default swapchain at a new size.
	 * @param width New framebuffer width in pixels.
	 * @param height New framebuffer height in pixels.
	 * @return `Succeeded`, or the device's status.
	 *
	 * A window that is resized or switched to fullscreen invalidates its swapchain: the backend
	 * reports `SwapchainLost` from `endFrame()` and destroys the images it can no longer present.
	 * This is the call that builds the replacement - without it every later frame fails, which is
	 * what a fullscreen toggle used to look like from the application side.
	 */
	Kld::HalStatus resizeSwapchain(std::uint16_t width, std::uint16_t height);

private:
	/**
	 * @brief The loaded backend library.
	 *
	 * Declared first so it is destroyed *last*: the device pointer and every entry
	 * point below live inside it.
	 */
	std::unique_ptr<Elv::Util::DynamicLibrary> library_;
	MhDestroyRenderingDevice destroyDevice_ = nullptr;
	MhGetLastError getLastError_ = nullptr;
	/** @brief Raw C handle; released with @ref destroyDevice_. */
	MhRenderingDeviceHandle handle_ = nullptr;
	/** @brief The same object as @ref handle_, viewed as its C++ interface. */
	Kld::Device* device_ = nullptr;
	Kld::HalCapabilities capabilities_ = Kld::halCapabilitiesNone();
	std::string rendererName_;
	std::string backendVersion_;
	float clearColor_[4] = { 0.05f, 0.06f, 0.09f, 1.0f };
	/** @brief True when the backend accepted the host's artefact store. */
	bool attachedShaderCache_ = false;
	/** @brief Recording dispatcher; destroyed before the device. */
	CommandBuffer commands_;
	/** @brief Factory over @ref commands_ and @ref device_. */
	ResourceFactory resources_;
};

/** @brief Metadata discovered from one dynamically loadable Kaldi backend library. */
struct KaldiBackendInfo {
	/** @brief Bare filename (e.g. `libKaldiGL.so`), suitable for config persistence. */
	std::string fileName;
	/** @brief Full filesystem path that was probed. */
	std::string path;
	/** @brief Human-readable backend name from `kld_get_renderer_name()`. */
	std::string rendererName;
	/** @brief Version string from `kld_get_version()`, or empty if absent. */
	std::string version;
};

/**
 * @brief Probes one shared library for Kaldi backend entry points without creating a device.
 *
 * Uses `RTLD_LOCAL` on POSIX and verifies with `dladdr` / `GetModuleHandleEx` that the resolved
 * entry points originate from @p path itself rather than from an already-loaded global backend.
 *
 * @param path Filesystem path to the candidate shared library.
 * @return Populated metadata when @p path is a valid Kaldi backend, or `std::nullopt` otherwise.
 */
[[nodiscard]] MH_LOTTE_API std::optional<KaldiBackendInfo> probeKaldiBackend(
	const std::string& path);

/**
 * @brief Dynamically discovers every Kaldi renderer backend library in @p directory.
 *
 * Scans regular shared-library files (matching the platform suffix `.so`, `.dylib`, or `.dll`)
 * with no hardcoded backend list or filename prefix filter, probes each candidate via
 * @ref probeKaldiBackend, deduplicates by filename, and sorts by renderer name then filename.
 *
 * @param directory Directory to scan; empty defaults to @ref Elv::Util::executableDirectory.
 * @return Sorted list of valid discovered Kaldi backends.
 */
[[nodiscard]] MH_LOTTE_API std::vector<KaldiBackendInfo> discoverKaldiBackends(
	const std::string& directory = {});

} // namespace Gfx
} // namespace Lotte

#endif // LTEKALDICONTEXT_HPP
