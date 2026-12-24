#ifndef ELVPOLLINGEVENTLOOP_HPP
#define ELVPOLLINGEVENTLOOP_HPP
/**
 * @file ElvPollingEventLoop.hpp
 * @brief Event loop variant that owns an OS readiness poller and a wakeup handle.
 *
 * `Elv::Util::EventLoop` remains the pure command pump. This class is the second
 * variant: commands still run sequentially on one thread, but the loop blocks in
 * an `Elv::Io::EventPoller` and dispatches ready handles to registered callbacks.
 * Enqueuing a command notifies an `Elv::Io::EventLoopWakeup`, so the poller wakes
 * immediately instead of relying on a short polling timeout.
 *
 * Registration and event callbacks run on the loop thread. `add`/`modify`/`remove`
 * from another thread marshal through the command queue, which keeps all access
 * to the non-thread-safe poller on one thread.
 */
#include <Elvavena/Io/ElvEventLoopWakeup.hpp>
#include <Elvavena/Io/ElvEventPoller.hpp>
#include <Elvavena/Util/Concurrency/ElvAsyncExecutor.hpp>
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Elv {
namespace Util {

/**
 * @class PollingEventLoop
 * @brief Single-threaded poller/reactor plus sequential command executor.
 */
class MH_UTIL_API PollingEventLoop {
public:
	/** @brief Command type, matching `EventLoop::Command`. */
	using Command = std::function<void()>;

	/** @brief Readiness callback invoked on the loop thread. */
	using EventCallback = void (*)(void* userData, const Elv::Io::PollEvent& event);

	/** @struct EventHandler
	 *  @brief Callback and opaque user data for one registration.
	 */
	struct EventHandler {
		EventCallback callback = nullptr; ///< Callback, or null to ignore events.
		void* userData = nullptr;         ///< Opaque callback context.
	};

	/** @brief Monotonic timer identifier; zero means "not scheduled". */
	using TimerId = std::uint64_t;

	/** @struct TimerEvent
	 *  @brief One timer firing, including the handle the timer was registered for.
	 */
	struct TimerEvent {
		TimerId id = 0;                                  ///< Timer identifier.
		Elv::Io::NativeHandle handle = Elv::Io::InvalidNativeHandle; ///< Associated handle.
	};

	/** @brief Timer callback invoked on the loop thread. */
	using TimerCallback = void (*)(void* userData, const TimerEvent& event);

	/** @struct TimerHandler
	 *  @brief Callback and opaque user data for one timer.
	 */
	struct TimerHandler {
		TimerCallback callback = nullptr; ///< Callback, or null to only wake the loop.
		void* userData = nullptr;         ///< Opaque callback context.
	};

	/**
	 * @brief Creates a polling loop from an owned poller and wakeup handle.
	 * @param poller Readiness poller; must be valid.
	 * @param wakeup Wakeup primitive; must be valid.
	 * @param memoryResource PMR resource for commands/tasks; may be null.
	 *
	 * If either dependency is invalid, or the wakeup cannot be registered, the
	 * loop reports `isValid() == false` and starts no thread.
	 */
	PollingEventLoop(std::unique_ptr<Elv::Io::EventPoller> poller,
		std::unique_ptr<Elv::Io::EventLoopWakeup> wakeup,
		std::pmr::memory_resource* memoryResource = std::pmr::get_default_resource());

	/** @brief Stops the loop and joins its thread. */
	~PollingEventLoop();

	PollingEventLoop(const PollingEventLoop&) = delete;
	PollingEventLoop& operator=(const PollingEventLoop&) = delete;
	PollingEventLoop(PollingEventLoop&&) = delete;
	PollingEventLoop& operator=(PollingEventLoop&&) = delete;

	/** @brief Returns whether the loop owns a usable poller/wakeup pair. */
	[[nodiscard]] bool isValid() const noexcept;

	/** @brief Returns whether the loop thread is running. */
	[[nodiscard]] bool running() const noexcept;

	/** @brief Returns the last poller error code. */
	[[nodiscard]] int lastError() const noexcept;

	/**
	 * @brief Registers a handle with the poller and an event callback.
	 * @param handle Native handle.
	 * @param interest Readiness interest.
	 * @param token Caller token, also used to find the callback.
	 * @param handler Callback/user-data pair.
	 * @param flags Optional edge/one-shot flags.
	 * @return True on success.
	 */
	bool add(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
		std::uint64_t token, EventHandler handler,
		Elv::Io::PollFlags flags = Elv::Io::PollFlags::None);

	/** @brief Changes an existing registration. */
	bool modify(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
		std::uint64_t token, EventHandler handler,
		Elv::Io::PollFlags flags = Elv::Io::PollFlags::None);

	/** @brief Removes a registration and its callback. */
	bool remove(Elv::Io::NativeHandle handle);

	/**
	 * @brief Schedules a timer on the loop thread.
	 * @param handle Handle the timer belongs to, or `InvalidNativeHandle` for a pure timer.
	 * @param delay First firing, from now.
	 * @param handler Callback/user-data pair.
	 * @param interval When set, the timer repeats at this interval; when empty it is one-shot.
	 * @return The timer id, or zero when the loop is not running.
	 *
	 * The timer is associated with @p handle: removing that handle from the loop cancels its
	 * pending timers, and @ref cancelTimers can cancel them directly. A timer callback runs on
	 * the loop thread, after the command batch and before the next poll wait.
	 */
	TimerId addTimer(Elv::Io::NativeHandle handle, Elv::Io::EventDuration delay,
		TimerHandler handler,
		std::optional<Elv::Io::EventDuration> interval = std::nullopt);

	/** @brief Cancels one timer; false when it was already gone. */
	bool cancelTimer(TimerId id);

	/** @brief Cancels every timer associated with @p handle; returns how many were removed. */
	int cancelTimers(Elv::Io::NativeHandle handle);

	/**
	 * @brief The token that is cancelled when the loop stops or @ref cancel is called.
	 *
	 * A handler can hold this token to observe the loop's lifetime, and a caller can call
	 * @ref cancel to interrupt an in-flight poll wait: the stop callback notifies the wakeup
	 * handle, so the poller returns even when it was waiting with an infinite timeout.
	 */
	[[nodiscard]] std::stop_token cancellationToken() const noexcept
	{
		return cancellationSource.get_token();
	}

	/** @brief Requests cancellation and wakes the poller; does not join the thread. */
	void cancel();

	/** @brief Stops the loop and wakes a blocked poller. */
	void stop();

	/** @brief Enqueues a fire-and-forget command. */
	void enqueue(Command&& callable);

	/** @brief Enqueues a callable and waits for its result. */
	template<typename Func, typename... Args> inline auto enqueueSync(Func&& callable, Args&&... args)
	{
		if (!isRunning.load(std::memory_order_acquire)
			|| std::this_thread::get_id() == loopThread.get_id())
		{
			return std::invoke(std::forward<Func>(callable), std::forward<Args>(args)...);
		}
		return enqueueAsync(std::forward<Func>(callable), std::forward<Args>(args)...).get();
	}

	/** @brief Enqueues a callable and returns a future for its result. */
	template<typename Func, typename... Args> [[nodiscard]] auto enqueueAsync(Func&& callable, Args&&... args)
	{
		using return_type = std::invoke_result_t<Func, Args...>;
		auto taskAllocator = std::pmr::polymorphic_allocator<std::packaged_task<return_type()> >(memoryResource);
		auto taskPtr = std::allocate_shared<std::packaged_task<return_type()> >(
			taskAllocator,
			[func = std::forward<Func>(callable),
			 argsTuple = std::make_tuple(std::forward<Args>(args)...)]() mutable -> return_type
			{
				return std::apply(std::move(func), std::move(argsTuple));
			});
		auto future = taskPtr->get_future();
		enqueue([taskPtr]() mutable { (*taskPtr)(); });
		return future;
	}

private:
	/** @brief Registration record keyed by handle. */
	struct Registration {
		std::uint64_t token = 0;
		Elv::Io::EventMask interest = Elv::Io::EventMask::None;
		Elv::Io::PollFlags flags = Elv::Io::PollFlags::None;
	};

	/** @brief One scheduled timer. */
	struct Timer {
		TimerId id = 0;
		Elv::Io::NativeHandle handle = Elv::Io::InvalidNativeHandle;
		TimerHandler handler;
		std::chrono::steady_clock::time_point deadline;
		std::optional<Elv::Io::EventDuration> interval;
	};

	/** @brief Internal wakeup token; rejected for user registrations. */
	static constexpr std::uint64_t WakeupToken = ~std::uint64_t(0);

	std::unique_ptr<Elv::Io::EventPoller> poller;
	std::unique_ptr<Elv::Io::EventLoopWakeup> wakeup;
	std::pmr::vector<Command> writeBuffer;
	mutable std::mutex commandsMutex;
	std::pmr::memory_resource* memoryResource = std::pmr::get_default_resource();
	std::atomic<bool> isRunning { false };
	std::thread loopThread;
	std::unordered_map<Elv::Io::NativeHandle, Registration> registrations;
	std::unordered_map<std::uint64_t, EventHandler> handlers;
	Elv::Io::NativeHandle wakeupHandle = Elv::Io::InvalidNativeHandle;
	bool valid = false;
	std::atomic<int> lastErrorMessage { 0 };
	/** @brief Cancellation token state; `cancel()` and `stop()` request a stop. */
	std::stop_source cancellationSource;
	/** @brief Wakes the poller when the token is cancelled from another thread. */
	std::unique_ptr<std::stop_callback<std::function<void()>>> cancellationCallback;
	/** @brief Scheduled timers, keyed by id. */
	std::unordered_map<TimerId, Timer> timers;
	/** @brief Deadline index; an entry whose id is no longer in @ref timers is stale. */
	std::multimap<std::chrono::steady_clock::time_point, TimerId> timerQueue;
	/** @brief Next timer id; zero is reserved for "not scheduled". */
	TimerId nextTimerId = 1;

	void loopFunction();
	/** @brief Runs every timer whose deadline has passed; returns false when cancelled. */
	bool runDueTimers();
	/** @brief The next poll timeout, or empty when no timer is pending. */
	std::optional<Elv::Io::EventDuration> nextTimerWait() const;
	TimerId addTimerImpl(Elv::Io::NativeHandle handle, Elv::Io::EventDuration delay,
		TimerHandler handler, std::optional<Elv::Io::EventDuration> interval);
	bool cancelTimerImpl(TimerId id);
	int cancelTimersImpl(Elv::Io::NativeHandle handle);
	bool addImpl(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
		std::uint64_t token, EventHandler handler, Elv::Io::PollFlags flags);
	bool modifyImpl(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
		std::uint64_t token, EventHandler handler, Elv::Io::PollFlags flags);
	bool removeImpl(Elv::Io::NativeHandle handle);
};

static_assert(AsyncExecutor<PollingEventLoop>);

} // namespace Util
} // namespace Elv

#endif // ELVPOLLINGEVENTLOOP_HPP

