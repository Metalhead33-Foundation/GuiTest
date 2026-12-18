#ifndef LTEUIDISPATCHER_HPP
#define LTEUIDISPATCHER_HPP
/**
 * @file LteUiDispatcher.hpp
 * @brief A UI-thread work queue: post from anywhere, drain on the thread that owns the UI.
 *
 * A widget tree is not thread-safe, and it is not meant to be: every widget call belongs to the
 * thread that owns the window. Work that starts elsewhere - an asset load finishing, a network
 * callback, a worker pool - hands a closure to `UiDispatcher` instead of touching widgets. The
 * UI thread drains the queue once per frame (or inside a modal loop, @ref Lotte::Gui::FormHost);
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
 */
#include <Lotte/LotteLib.hpp>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <utility>

namespace Lotte {
namespace Gui {

/** @brief Thread-safe queue of callables drained on the UI thread. */
class MH_LOTTE_API UiDispatcher {
public:
	UiDispatcher() = default;
	~UiDispatcher();
	UiDispatcher(const UiDispatcher&) = delete;
	UiDispatcher& operator=(const UiDispatcher&) = delete;

	///@name Posting and draining
	///@{
	/** @brief Queues @p task to run on the next @ref drain; safe from any thread. */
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

	mutable std::mutex mutex;
	/** @brief Tasks in FIFO order. */
	std::queue<Item> queue;
	/** @brief UI thread id; default-constructed means "any thread". */
	std::thread::id owner {};
	/** @brief Sink for posted-task exceptions; may be empty. */
	std::function<void(std::exception_ptr)> errorHandler;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEUIDISPATCHER_HPP
