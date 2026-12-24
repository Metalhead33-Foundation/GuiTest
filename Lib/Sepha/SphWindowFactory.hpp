#ifndef SPHWINDOWFACTORY_HPP
#define SPHWINDOWFACTORY_HPP
/**
 * @file SphWindowFactory.hpp
 * @brief The one place that knows which window implementation this host can create.
 *
 * A host asks for a window; it does not name a backend, include a platform header or care which
 * windowing system it is on. That decision needs exactly one home, and this is it: the factory
 * maps "this build, this host" to a concrete @ref Sph::Window.
 *
 * @section sph_window_factory_selection How the backend is chosen
 *
 * Selection is **compile-time**, one `MH_SEPHA_HAS_<SYSTEM>` macro per platform implementation,
 * defined by that platform's block in `Sepha.pro` when its development headers were found - the
 * same shape `Euphemy` uses for io_uring and `Haruka` for PortAudio. A build with no macro defined
 * has no native backend, which is a supported configuration rather than an error: `createWindow()`
 * returns a @ref Sph::NullWindow and the application still runs.
 *
 * Nothing is probed at run time. A windowing system that exists on the build host and not on the
 * target is not a thing worth supporting, and a run-time probe would only turn a build mistake
 * into a mysterious fallback.
 *
 * @section sph_window_factory_fallback The fallback
 *
 * `createNativeWindow()` returns @c nullptr when this build has no backend for the host, so a
 * caller that wants to report "no window support" can. `createWindow()` never fails: it asks for
 * the native window first and hands back a @ref Sph::NullWindow when there is none. That is what
 * `isValid()` exists for - the host gets a working object either way and asks once whether it is
 * running with a real window.
 */
#include <Sepha/SphWindow.hpp>
#include <memory>
#include <string_view>

namespace Sph {

/**
 * @brief Name of the native backend this build selected.
 * @return `"x11"`, `"wayland"`, `"win32"`, `"cocoa"`, `"android"`; empty when there is none.
 */
MH_SEPHA_API std::string_view nativeBackendName() noexcept;

/** @brief True when this build can create a native window on this host. */
MH_SEPHA_API bool nativeBackendAvailable() noexcept;

/**
 * @brief Creates this host's native window.
 * @param descriptor Size, position, title and mode to create it with.
 * @return The window, or @c nullptr when this build has no backend for the host.
 * @throws std::exception When a backend is compiled in but this session cannot provide it (no
 *         `DISPLAY`, no server, no permission). The two failures stay distinct on purpose: a host
 *         that wants the reason calls this, and a host that wants a window either way calls
 *         @ref createWindow.
 */
MH_SEPHA_API std::unique_ptr<Window> createNativeWindow(const WindowDescriptor& descriptor);

/**
 * @brief Creates the platform-independent window.
 * @param descriptor Size, position, title and mode to record.
 * @return A window that is never @c nullptr and reports `isValid() == false`.
 */
MH_SEPHA_API std::unique_ptr<Window> createNullWindow(const WindowDescriptor& descriptor);

/**
 * @brief Creates the best window this host can: the native one, else a @ref NullWindow.
 * @param descriptor Size, position, title and mode to create it with.
 * @return A window; never @c nullptr.
 */
MH_SEPHA_API std::unique_ptr<Window> createWindow(const WindowDescriptor& descriptor);

}
#endif // SPHWINDOWFACTORY_HPP
