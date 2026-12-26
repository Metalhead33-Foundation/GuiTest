#include "WasmComponentExecutorImpl.hpp"
#include <WasmBase/WasmAgent.hpp>
#include <WasmBase/WasmContinuation.hpp>

#include <algorithm>
#include <stdexcept>

namespace Mh::Scripting::Wasm {

MhComponentExecutor::MhComponentExecutor(std::size_t workerCount, std::int32_t suspensionTag)
	: workerCount_(static_cast<std::uint32_t>(std::max<std::size_t>(1, workerCount)))
	, suspensionTag_(suspensionTag)
	, pool_(workerCount_)
{
}

MhComponentExecutor::~MhComponentExecutor()
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		shuttingDown_ = true;
		wakeFlag_ = true;
	}
	workCv_.notify_all();
	idleCv_.notify_all();
}

std::uint32_t MhComponentExecutor::ensureWorkerIndex()
{
	const auto tid = std::this_thread::get_id();
	std::lock_guard<std::mutex> lock(threadIndexMutex_);
	auto it = threadIndices_.find(tid);
	if (it != threadIndices_.end()) {
		return it->second;
	}
	const std::uint32_t idx = nextThreadIndex_++;
	threadIndices_.emplace(tid, idx);
	return idx;
}

std::uint32_t MhComponentExecutor::threadIndex() const
{
	const auto tid = std::this_thread::get_id();
	std::lock_guard<std::mutex> lock(threadIndexMutex_);
	auto it = threadIndices_.find(tid);
	return it != threadIndices_.end() ? it->second : 0u;
}

std::uint32_t MhComponentExecutor::availableParallelism() const
{
	return workerCount_;
}

void MhComponentExecutor::push(std::function<void()> work)
{
	if (!work) {
		return;
	}
	{
		std::lock_guard<std::mutex> lock(mutex_);
		queue_.push_back(std::move(work));
	}
	workCv_.notify_all();
}

std::size_t MhComponentExecutor::pending() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return queue_.size();
}

void MhComponentExecutor::runOneTask(std::function<void()> work)
{
	ensureWorkerIndex();
	WASM::Agent agent;
	WASM::AgentScope scope(agent);
	try {
		work();
	} catch (...) {
		// Prevent worker pool termination; caller observes completion via task state/future.
	}
	completed_.fetch_add(1u, std::memory_order_relaxed);
	if (inFlight_.fetch_sub(1u, std::memory_order_acq_rel) == 1u) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (queue_.empty()) {
			idleCv_.notify_all();
		} else {
			dispatchLocked();
		}
	}
}

void MhComponentExecutor::dispatchLocked()
{
	while (!queue_.empty() && !shuttingDown_) {
		std::function<void()> item = std::move(queue_.front());
		queue_.pop_front();
		inFlight_.fetch_add(1u, std::memory_order_acq_rel);
		pool_.enqueue([this, task = std::move(item)]() mutable {
			runOneTask(std::move(task));
		});
	}
}

void MhComponentExecutor::runUntilIdle()
{
	// If called from a pool worker itself, drain inline to avoid self-deadlock on idleCv_.
	if (threadIndex() != 0u) {
		for (;;) {
			std::function<void()> item;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				if (queue_.empty()) {
					break;
				}
				item = std::move(queue_.front());
				queue_.pop_front();
			}
			item();
			completed_.fetch_add(1u, std::memory_order_relaxed);
		}
		return;
	}

	std::unique_lock<std::mutex> lock(mutex_);
	dispatchLocked();
	idleCv_.wait(lock, [this]() {
		if (!queue_.empty() && !shuttingDown_) {
			dispatchLocked();
			return false;
		}
		return queue_.empty() && inFlight_.load(std::memory_order_acquire) == 0u;
	});
}

void MhComponentExecutor::waitForWork()
{
	std::unique_lock<std::mutex> lock(mutex_);
	workCv_.wait(lock, [this]() {
		return wakeFlag_ || !queue_.empty() || shuttingDown_;
	});
	wakeFlag_ = false;
	lock.unlock();
	runUntilIdle();
}

void MhComponentExecutor::wake()
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		wakeFlag_ = true;
	}
	workCv_.notify_all();
}

void MhComponentExecutor::suspendCurrent(std::function<void()> resume)
{
	if (!resume) {
		throw std::invalid_argument("MhComponentExecutor::suspendCurrent requires a non-empty resume callback");
	}

	// If executing inside an active Wasm continuation, yield the stack cleanly.
	// Checking `HostContinuation::inContinuation()` avoids calling `suspendCurrent`
	// outside a continuation, which would record a pending trap and diagnostic.
	if (WASM::HostContinuation::inContinuation()) {
		std::int32_t resumedValue = 0;
		const std::int32_t suspended = WASM::HostContinuation::suspendCurrent(suspensionTag_, 0, &resumedValue);
		if (suspended != 0) {
			resume();
			return;
		}
	}

	// Cooperative fallback when called outside a Wasm continuation: dispatch resume on the pool
	// and park this caller on a condition variable until resume completes.
	std::mutex doneMutex;
	std::condition_variable doneCv;
	bool done = false;
	std::exception_ptr error;

	push([&doneMutex, &doneCv, &done, &error, resume = std::move(resume)]() mutable {
		try {
			resume();
		} catch (...) {
			error = std::current_exception();
		}
		{
			std::lock_guard<std::mutex> lock(doneMutex);
			done = true;
		}
		doneCv.notify_all();
	});

	if (threadIndex() == 0u) {
		std::lock_guard<std::mutex> lock(mutex_);
		dispatchLocked();
	}

	std::unique_lock<std::mutex> lock(doneMutex);
	doneCv.wait(lock, [&done]() { return done; });
	if (error) {
		std::rethrow_exception(error);
	}
}

} // namespace Mh::Scripting::Wasm
