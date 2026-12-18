#ifndef LTEUIDISPATCHER_HPP
#define LTEUIDISPATCHER_HPP
/**
 * @file LteUiDispatcher.hpp
 * @brief A UI-thread work queue: post from anywhere, drain on the thread that owns the UI.
 *
 * A widget tree is not thread-safe, and it is not meant to be: every widget call belongs to the
 * thread that owns the window. Work that starts elsewhere - an asset load finishing, a network
 * callback, a worker pool - hands a closure to `UiDispatcher` instead of touching widgets. The
 * UI thread drains the queue once per frame (or inside a modal loop, `Lotte::Gui::FormHost`);
 * `invoke` is the synchronous variant that waits for the queue and rethrows what the task threw.
 *
 * @section lte_ui_dispatcher_threads Threads
 *
 * `setOwnerThread()` names the UI thread. With no owner set every calling thread counts as the
 * owner and `invoke` runs inline - the honest default for a single-threaded host and for tests.
 * `post` never runs anything on the calling thread, even when called from the owner; `drain`
 * always runs everything queued, including tasks posted while it is running, so a task that
 * posts a follow-up cannot leave it behind. A throwing task is reported to the error handler
 * and the drain continues: one bad callback must not wedge the rest of the frame.
 *
 * @section lte_ui_dispatcher_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | producer/consumer task queue | `Elv::Util::ThreadsafeQueue<Item>` | a private queue plus mutex and condition variable |
 * | guarded owner thread and error sink | `Elv::Util::threadsafe<Control>` | another hand-rolled mutex around two fields |
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Containers/ElvThreadsafeContainer.hpp>
#include <Elvavena/Util/Containers/ElvThreadsafeQueue.hpp>
#include <atomic>
#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
namespace Lotte {
namespace Gui {

/** @brief Thrown by an async future whose queued task was cancelled before running. */
class MH_LOTTE_API TaskCancelled : public std::runtime_error {
public:
	TaskCancelled() : std::runtime_error("task cancelled") {}
};

/** @brief Shared cancellation flag copied into queued work. */
class CancellationToken {
public:
	/// @brief An empty token that is never cancelled.
	CancellationToken() = default;
	/// @brief True when the source was cancelled; an empty token is never cancelled.
	[[nodiscard]] bool isCancelled() const noexcept
	{
		return state_ && state_->load(std::memory_order_acquire);
	}
private:
	friend class CancellationSource;
	explicit CancellationToken(std::shared_ptr<std::atomic_bool> state)
		: state_(std::move(state)) {}
	std::shared_ptr<std::atomic_bool> state_;
};

/** @brief Owns a cancellation flag; cancel() is idempotent and thread-safe. */
class CancellationSource {
public:
	CancellationSource() : state_(std::make_shared<std::atomic_bool>(false)) {}
	[[nodiscard]] CancellationToken token() const noexcept { return CancellationToken(state_); }
	void cancel() noexcept { state_->store(true, std::memory_order_release); }
	[[nodiscard]] bool isCancelled() const noexcept
	{
		return state_->load(std::memory_order_acquire);
	}
private:
	std::shared_ptr<std::atomic_bool> state_;
};

/** @brief Thread-safe queue of callables drained on the UI thread. */
class MH_LOTTE_API UiDispatcher {
public:
	UiDispatcher() = default;
	~UiDispatcher();
	UiDispatcher(const UiDispatcher&) = delete;
	UiDispatcher& operator=(const UiDispatcher&) = delete;

	///@name Posting and draining
	///@{
	/** @brief Queues @p task to run on the next `drain`; safe from any thread. */
	void post(std::function<void()> task);
	/** @brief Runs every queued task on the calling thread; returns how many ran. */
	std::size_t drain();
	/**
	 * @brief Runs @p task on the UI thread, waiting when the caller is another thread.
	 *
	 * On the owner thread (or with no owner set) the task runs inline and its exception reaches
	 * the caller directly. From another thread the task is posted and the call blocks until the
	 * UI thread has run it; whatever it threw is rethrown here.
	 */
	void invoke(std::function<void()> task);
	/**
	 * @brief Queues @p task and returns a future with its result or exception.
	 *
	 * On the owner thread the task runs inline and the future is already ready. From another
	 * thread it is posted; if @p token is cancelled before the task starts the future holds
	 * `TaskCancelled` and the task never runs.
	 */
	template<class Function>
	auto invokeAsync(Function&& task, CancellationToken token = {})
		-> std::future<std::invoke_result_t<Function>>;
	/** @brief Number of tasks waiting for a drain. */
	std::size_t pending() const;
	///@}

	///@name Thread identity and errors
	///@{
	/** @brief Names the UI thread; the default-constructed id means "any thread owns it". */
	void setOwnerThread(std::thread::id owner) noexcept;
	/** @brief The UI thread id (default-constructed when no owner was set). */
	std::thread::id ownerThread() const noexcept;
	/** @brief True when the calling thread is the UI thread (or no owner was set). */
	bool isOwnerThread() const noexcept;
	/** @brief Installs the sink for exceptions thrown by posted tasks; empty swallows them. */
	void setErrorHandler(std::function<void(std::exception_ptr)> handler);
	///@}

private:
	/** @brief One queued task. */
	struct Item {
		std::function<void()> task;
	};
	/** @brief Thread identity and error sink guarded by @ref Elv::Util::threadsafe. */
	struct Control {
		std::thread::id owner {};
		std::function<void(std::exception_ptr)> errorHandler;
	};

	/** @brief Tasks in FIFO order, owned by Elvavena's producer/consumer queue. */
	Elv::Util::ThreadsafeQueue<Item> queue;
	/** @brief UI thread id and posted-task exception handler. */
	Elv::Util::threadsafe<Control> control;
};


template<class Function>
auto UiDispatcher::invokeAsync(Function&& task, CancellationToken token)
	-> std::future<std::invoke_result_t<Function>>
{
	using Result = std::invoke_result_t<Function>;
	auto promise = std::make_shared<std::promise<Result>>();
	std::future<Result> future = promise->get_future();
	if (token.isCancelled()) {
		promise->set_exception(std::make_exception_ptr(TaskCancelled {}));
		return future;
	}
	if (isOwnerThread()) {
		try {
			if constexpr (std::is_void_v<Result>) {
				task();
				promise->set_value();
			} else {
				promise->set_value(task());
			}
		} catch (...) {
			promise->set_exception(std::current_exception());
		}
		return future;
	}
	auto callable = std::make_shared<std::decay_t<Function>>(std::forward<Function>(task));
	post([promise, token, callable]() mutable {
		if (token.isCancelled()) {
			promise->set_exception(std::make_exception_ptr(TaskCancelled {}));
			return;
		}
		try {
			if constexpr (std::is_void_v<Result>) {
				(*callable)();
				promise->set_value();
			} else {
				promise->set_value((*callable)());
			}
		} catch (...) {
			promise->set_exception(std::current_exception());
		}
	});
	return future;
}

} // namespace Gui
} // namespace Lotte

#endif // LTEUIDISPATCHER_HPP
