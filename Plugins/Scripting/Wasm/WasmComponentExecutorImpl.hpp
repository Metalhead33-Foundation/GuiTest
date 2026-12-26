#ifndef MH_SCRIPTING_WASM_COMPONENTEXECUTORIMPL_HPP
#define MH_SCRIPTING_WASM_COMPONENTEXECUTORIMPL_HPP
/**
 * @file WasmComponentExecutorImpl.hpp
 * @brief Seam 5: Multi-agent `WASM::ComponentExecutor` backed by `Elv::Util::ThreadPool`
 *        with `waitForWork`/`wake` signaling and continuation-aware `suspendCurrent`.
 */
#include <Elvavena/Util/Concurrency/ElvThreadPool.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmComponentExecutor.hpp>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace Mh::Scripting::Wasm {

/**
 * @brief Multi-agent Component Model async executor over `Elv::Util::ThreadPool`.
 *
 * Reports `singleAgent() == false`, executes queued tasks concurrently across pool workers
 * (each installing its own `WASM::Agent` and `WASM::AgentScope`), supports blocking
 * `waitForWork()` / `wake()`, and overrides `suspendCurrent()` to park via native-stack
 * continuations when inside a Wasm continuation or cooperative condition-variable wait otherwise.
 */
class MH_SCRIPTING_API MhComponentExecutor final : public WASM::ComponentExecutor {
public:
	/**
	 * @brief Creates a multi-agent executor with @p workerCount pool threads (clamped to >= 1).
	 * @param workerCount Number of concurrent worker threads.
	 * @param suspensionTag Optional suspension tag used when parking inside a Wasm continuation.
	 */
	explicit MhComponentExecutor(std::size_t workerCount = 2,
								 std::int32_t suspensionTag = 0);

	/** @brief Drains/stops the executor and joins its owned worker pool. */
	~MhComponentExecutor() override;

	MhComponentExecutor(const MhComponentExecutor&) = delete;
	MhComponentExecutor& operator=(const MhComponentExecutor&) = delete;

	/** @brief Returns a deterministic slot index (0 for host/unassigned threads, 1..N for workers). */
	std::uint32_t threadIndex() const override;

	/** @brief Returns the configured worker count (>= 1). */
	std::uint32_t availableParallelism() const override;

	/** @brief Always returns false for this multi-agent executor. */
	bool singleAgent() const override { return false; }

	/** @brief Enqueues @p work onto the thread-safe task queue and notifies waiters. */
	void push(std::function<void()> work) override;

	/** @brief Dispatches queued work across the thread pool and waits until idle. */
	void runUntilIdle() override;

	/** @brief Returns the number of queued tasks not yet picked up by a worker. */
	std::size_t pending() const override;

	/** @brief Blocks until work is enqueued or @ref wake() is called, then drains runnable work. */
	void waitForWork() override;

	/** @brief Wakes a thread blocked inside @ref waitForWork(). */
	void wake() override;

	/**
	 * @brief Suspends the current execution context until @p resume completes.
	 *
	 * Inside an active Wasm continuation (`WASM::HostContinuation::suspendCurrent`), yields the
	 * native stack after scheduling @p resume. Outside a Wasm continuation, schedules @p resume
	 * on the executor and waits cooperatively until it runs.
	 *
	 * @param resume Callback that triggers or performs resumption (must be non-empty).
	 * @throws std::invalid_argument if @p resume is empty.
	 */
	void suspendCurrent(std::function<void()> resume) override;

	/** @brief Number of tasks currently executing on worker threads. */
	std::size_t inFlight() const noexcept { return inFlight_.load(std::memory_order_acquire); }

	/** @brief Total number of tasks completed since construction. */
	std::uint64_t completedCount() const noexcept { return completed_.load(std::memory_order_relaxed); }

private:
	void dispatchLocked();
	void runOneTask(std::function<void()> work);
	std::uint32_t ensureWorkerIndex();

	std::uint32_t workerCount_ = 1;
	std::int32_t suspensionTag_ = 0;
	Elv::Util::ThreadPool pool_;

	mutable std::mutex mutex_;
	std::condition_variable workCv_;
	std::condition_variable idleCv_;
	std::deque<std::function<void()>> queue_;
	bool wakeFlag_ = false;
	bool shuttingDown_ = false;

	std::atomic<std::size_t> inFlight_{ 0 };
	std::atomic<std::uint64_t> completed_{ 0 };

	mutable std::mutex threadIndexMutex_;
	std::unordered_map<std::thread::id, std::uint32_t> threadIndices_;
	std::uint32_t nextThreadIndex_ = 1;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_COMPONENTEXECUTORIMPL_HPP
