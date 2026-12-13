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
#include <Elvavena/Util/Concurrency/ElvThreadPool.hpp>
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
 * @brief What *completion-based* asynchronous I/O a process can use right now.
 *
 * Readiness I/O is a different question, answered by @ref createEventPoller - `epoll` cannot watch
 * a regular file, so "there is a poller" does not mean "file I/O can be asynchronous". This enum
 * is about the latter.
 */
enum class AsyncIoBackend : unsigned char {
	IoUring,	///< `io_uring` initialised; kernel completions are available.
	ThreadPool, ///< No usable ring; blocking calls on a worker pool stand in for it.
	None,		///< No pool could be created either (allocation failure only).
};

/**
 * @brief Probes which asynchronous I/O mechanism works in this process.
 * @param entries Ring depth to request when probing `io_uring`.
 * @return `IoUring` when a ring initialises, otherwise `ThreadPool`.
 *
 * This is the runtime half of the fallback story: `io_uring` can be compiled in, supported by the
 * kernel and still refused at run time by a seccomp profile (Docker's default, some Android and
 * ChromeOS sandboxes). The probe answers that question once, so callers do not repeat it per
 * request.
 *
 * `ThreadPool` is the honest fallback rather than a limitation: the same `Elv::Io::Async<...>`
 * helpers accept any `Elv::Util::AsyncExecutor`, so an application swaps one template argument
 * and keeps its code. What it loses is the kernel's queueing - each operation occupies a worker
 * thread for its duration - which is why the probe prefers the ring whenever it exists.
 */
[[nodiscard]] MH_EUPH_API AsyncIoBackend selectAsyncIoBackend(unsigned entries = 64);

/**
 * @brief Creates a worker pool to run blocking I/O on when the ring is unavailable.
 * @param threads Worker count; zero selects `std::thread::hardware_concurrency()` (at least one).
 * @param memoryResource PMR resource for queued tasks; defaults to the global resource.
 * @return The pool, or null when the threads could not be created.
 *
 * A file-I/O pool wants fewer threads than a CPU pool: the work is blocked in the kernel most of
 * the time, so oversubscribing it buys latency at the cost of stack memory. The default is
 * therefore the hardware concurrency, and a caller that knows better passes a number.
 */
[[nodiscard]] MH_EUPH_API std::unique_ptr<Elv::Util::ThreadPool> createIoThreadPool(
	unsigned threads = 0,
	std::pmr::memory_resource* memoryResource = std::pmr::get_default_resource());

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
