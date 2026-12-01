#ifndef EUPHEVENTPOLLERFACTORY_HPP
#define EUPHEVENTPOLLERFACTORY_HPP
/**
 * @file EuphEventPollerFactory.hpp
 * @brief Selects the native readiness poller for the current platform.
 *
 * `Auto` means "give me a poller": the preferred backend for the platform is tried first, and if
 * it cannot be created - an old kernel, a container that denies epoll - the factory falls back to
 * `select(2)`, which exists everywhere. `nullptr` from `Auto` therefore means the process cannot
 * poll at all.
 *
 * An **explicit** backend request is answered literally, including `nullptr` when the platform has
 * no such backend: a caller that asks for kqueue on Linux is asking a question, not asking for any
 * poller. Such a caller can fall back by asking for `Auto`, or by asking for `Select` by name.
 *
 * The io_uring helper reports its own outcome for the same reason: a build can have liburing, run
 * on a kernel that supports it, and still be refused by seccomp at run time.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Io/ElvEventPoller.hpp>
#include <memory>
#include <memory_resource>

namespace Elv {
namespace Util {
class PollingEventLoop;
}
}

namespace Euph {
namespace Platform {

class IoUring;

/**
 * @enum PollerBackend
 * @brief Requested readiness backend.
 */
enum class PollerBackend : unsigned char {
	Auto,	 ///< Best native backend, falling back to `Select`.
	Epoll,	 ///< Linux epoll.
	Kqueue,	 ///< BSD/macOS kqueue.
	WSAPoll, ///< Windows socket poll.
	Select,	 ///< `select(2)`: available everywhere, and the fallback for everything else.
};

/**
 * @brief Creates a readiness poller.
 * @param backend Requested backend; `Auto` chooses the platform default.
 * @return Poller on success, null when unsupported or initialization failed.
 */
[[nodiscard]] MH_EUPH_API std::unique_ptr<Elv::Io::EventPoller> createEventPoller(
	PollerBackend backend = PollerBackend::Auto);

/**
 * @brief Returns the backend name Auto would select on this platform.
 * @return Static backend name, or "none".
 */
[[nodiscard]] MH_EUPH_API const char* defaultEventPollerName() noexcept;

/**
 * @brief Creates an io_uring queue if the kernel permits it.
 * @param entries Requested queue depth.
 * @return Valid queue, or null when liburing/io_uring is unavailable at compile
 *         time or `io_uring_setup` is rejected at runtime.
 */
[[nodiscard]] MH_EUPH_API std::unique_ptr<IoUring> createIoUringIfAvailable(
	unsigned entries = 256);

/**
 * @enum AsyncIoBackend
 * @brief What asynchronous I/O a process can actually use right now.
 */
enum class AsyncIoBackend : unsigned char {
	IoUring, ///< `io_uring` initialised; completions are available.
	Poller,	 ///< No usable ring; readiness through the platform poller (or `select`).
	None,	 ///< Neither: the caller has to run blocking I/O on its own threads.
};

/**
 * @brief Probes which asynchronous I/O mechanism works in this process.
 * @param entries Ring depth to request when probing `io_uring`.
 * @return The first backend that initialises, in order of preference.
 *
 * This is the runtime half of the fallback story: `io_uring` can be compiled in, supported by the
 * kernel and still refused at run time by a seccomp profile (Docker's default, some Android and
 * ChromeOS sandboxes). The probe answers that question once, so callers do not repeat it per
 * request, and it answers with `Poller` rather than `None` whenever readiness I/O is available at
 * all - which is the case on every supported platform.
 */
[[nodiscard]] MH_EUPH_API AsyncIoBackend selectAsyncIoBackend(unsigned entries = 64);

/**
 * @brief Creates a `PollingEventLoop` with the native poller and wakeup.
 * @param memoryResource PMR resource for command/task allocations.
 * @return Valid loop, or null when no readiness backend/wakeup is available.
 */
[[nodiscard]] MH_EUPH_API std::unique_ptr<Elv::Util::PollingEventLoop>
createPollingEventLoop(std::pmr::memory_resource* memoryResource =
	std::pmr::get_default_resource());

} // namespace Platform
} // namespace Euph

#endif // EUPHEVENTPOLLERFACTORY_HPP
