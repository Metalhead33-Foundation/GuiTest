#include <Elvavena/Util/Concurrency/ElvJobGraph.hpp>

#include <algorithm>
#include <deque>
#include <exception>
#include <memory>
#include <queue>
#include <utility>

namespace Elv {
namespace Util {

// -----------------------------------------------------------------------------
// JobCounter
// -----------------------------------------------------------------------------

JobCounter::JobCounter(std::int64_t initial)
	: count_(initial > 0 ? initial : 0)
{
}

void JobCounter::increment(std::int64_t delta)
{
	if (delta <= 0) {
		return;
	}
	std::lock_guard<std::mutex> lock(mutex_);
	count_ += delta;
}

void JobCounter::decrement(std::int64_t delta)
{
	if (delta <= 0) {
		return;
	}
	bool reachedZero = false;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (count_ > 0) {
			count_ = (delta >= count_) ? 0 : (count_ - delta);
			reachedZero = (count_ == 0);
		}
	}
	if (reachedZero) {
		cv_.notify_all();
	}
}

std::int64_t JobCounter::value() const noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	return count_;
}

bool JobCounter::isComplete() const noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	return count_ == 0;
}

void JobCounter::wait()
{
	std::unique_lock<std::mutex> lock(mutex_);
	cv_.wait(lock, [this]() { return count_ == 0; });
}

// -----------------------------------------------------------------------------
// JobGraph
// -----------------------------------------------------------------------------

JobId JobGraph::addJob(
	std::string name,
	std::function<void()> body,
	JobAffinity affinity,
	std::span<const JobId> prerequisites)
{
	const auto idValue = static_cast<std::uint32_t>(nodes_.size());
	Node node;
	node.name = std::move(name);
	node.body = std::move(body);
	node.affinity = affinity;
	nodes_.push_back(std::move(node));

	const JobId id{idValue};
	for (const JobId prereq : prerequisites) {
		addDependency(prereq, id);
	}
	return id;
}

JobId JobGraph::addBarrier(std::string name, std::span<const JobId> prerequisites)
{
	return addJob(std::move(name), {}, JobAffinity::AnyWorker, prerequisites);
}

bool JobGraph::addDependency(JobId prerequisite, JobId dependent)
{
	if (!prerequisite.valid() || !dependent.valid()) {
		return false;
	}
	if (prerequisite == dependent) {
		return false;
	}
	if (prerequisite.value >= nodes_.size() || dependent.value >= nodes_.size()) {
		return false;
	}

	auto& dependents = nodes_[prerequisite.value].dependents;
	if (std::find(dependents.begin(), dependents.end(), dependent.value) != dependents.end()) {
		return true;
	}

	dependents.push_back(dependent.value);
	++nodes_[dependent.value].inDegree;
	return true;
}

JobId JobGraph::addParallelFor(
	std::string name,
	std::size_t count,
	std::size_t grainSize,
	std::function<void(std::size_t begin, std::size_t end)> body,
	std::span<const JobId> prerequisites)
{
	if (count == 0 || !body) {
		return addBarrier(std::move(name), prerequisites);
	}

	const std::size_t grain = std::max<std::size_t>(grainSize, 1);
	const std::size_t chunkCount = (count + grain - 1) / grain;
	auto sharedBody = std::make_shared<std::function<void(std::size_t, std::size_t)>>(std::move(body));

	std::vector<JobId> chunkIds;
	chunkIds.reserve(chunkCount);

	for (std::size_t chunk = 0; chunk < chunkCount; ++chunk) {
		const std::size_t begin = chunk * grain;
		const std::size_t end = std::min(begin + grain, count);
		std::string chunkName = name + "[" + std::to_string(begin) + ".." + std::to_string(end) + "]";
		chunkIds.push_back(addJob(
			std::move(chunkName),
			[sharedBody, begin, end]() { (*sharedBody)(begin, end); },
			JobAffinity::AnyWorker,
			prerequisites));
	}

	return addBarrier(name + ".join", chunkIds);
}

bool JobGraph::validate(std::string* error) const
{
	const std::size_t count = nodes_.size();
	std::vector<std::uint32_t> inDegrees(count, 0);
	std::queue<std::uint32_t> ready;

	for (std::size_t i = 0; i < count; ++i) {
		inDegrees[i] = nodes_[i].inDegree;
		if (inDegrees[i] == 0) {
			ready.push(static_cast<std::uint32_t>(i));
		}
	}

	std::size_t visited = 0;
	while (!ready.empty()) {
		const std::uint32_t current = ready.front();
		ready.pop();
		++visited;

		for (const std::uint32_t dep : nodes_[current].dependents) {
			if (dep >= count) {
				if (error) {
					*error = "JobGraph contains an out-of-range dependency edge";
				}
				return false;
			}
			if (--inDegrees[dep] == 0) {
				ready.push(dep);
			}
		}
	}

	if (visited != count) {
		if (error) {
			*error = "JobGraph contains a dependency cycle ("
				+ std::to_string(count - visited) + " node(s) unreachable)";
		}
		return false;
	}

	return true;
}

bool JobGraph::execute(ThreadPool& pool, JobAffinityRunners runners)
{
	if (!validate()) {
		return false;
	}
	if (nodes_.empty()) {
		return true;
	}

	struct ExecutionState {
		const std::vector<Node>* nodes = nullptr;
		ThreadPool* pool = nullptr;
		JobAffinityRunners runners;

		std::mutex mutex;
		std::condition_variable cv;
		std::vector<std::uint32_t> inDegrees;
		std::deque<std::uint32_t> inlineQueue;
		std::size_t remaining = 0;
		std::exception_ptr firstException;
		bool hasError = false;

		void recordException(std::exception_ptr ep)
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (!hasError) {
				hasError = true;
				firstException = std::move(ep);
			}
		}

		void dispatchOrQueue(const std::shared_ptr<ExecutionState>& self, std::uint32_t id)
		{
			const Node& node = (*nodes)[id];
			if (!node.body) {
				// Barrier / empty job completes immediately without touching any thread.
				onComplete(self, id);
				return;
			}

			auto task = [self, id]() {
				try {
					(*self->nodes)[id].body();
				} catch (...) {
					self->recordException(std::current_exception());
				}
				self->onComplete(self, id);
			};

			switch (node.affinity) {
			case JobAffinity::AnyWorker:
				try {
					pool->enqueue(std::move(task));
				} catch (...) {
					recordException(std::current_exception());
					onComplete(self, id);
				}
				return;

			case JobAffinity::MainThread:
				if (runners.mainThread) {
					try {
						runners.mainThread(std::move(task));
					} catch (...) {
						recordException(std::current_exception());
						onComplete(self, id);
					}
					return;
				}
				break;

			case JobAffinity::RenderThread:
				if (runners.renderThread) {
					try {
						runners.renderThread(std::move(task));
					} catch (...) {
						recordException(std::current_exception());
						onComplete(self, id);
					}
					return;
				}
				break;
			}

			{
				std::lock_guard<std::mutex> lock(mutex);
				inlineQueue.push_back(id);
			}
			cv.notify_one();
		}

		void onComplete(const std::shared_ptr<ExecutionState>& self, std::uint32_t finishedId)
		{
			std::vector<std::uint32_t> toDispatch;
			bool done = false;

			{
				std::lock_guard<std::mutex> lock(mutex);
				std::deque<std::uint32_t> completed;
				completed.push_back(finishedId);

				while (!completed.empty()) {
					const std::uint32_t current = completed.front();
					completed.pop_front();

					if (remaining > 0) {
						--remaining;
					}

					for (const std::uint32_t dep : (*nodes)[current].dependents) {
						if (--inDegrees[dep] == 0) {
							if (hasError) {
								// Skip unstarted dependents immediately so execution drains cleanly.
								completed.push_back(dep);
							} else {
								toDispatch.push_back(dep);
							}
						}
					}
				}

				done = (remaining == 0);
			}

			if (done) {
				cv.notify_all();
				return;
			}

			for (const std::uint32_t nextId : toDispatch) {
				dispatchOrQueue(self, nextId);
			}
		}
	};

	auto state = std::make_shared<ExecutionState>();
	state->nodes = &nodes_;
	state->pool = &pool;
	state->runners = std::move(runners);
	state->remaining = nodes_.size();
	state->inDegrees.resize(nodes_.size());

	std::vector<std::uint32_t> roots;
	for (std::size_t i = 0; i < nodes_.size(); ++i) {
		state->inDegrees[i] = nodes_[i].inDegree;
		if (state->inDegrees[i] == 0) {
			roots.push_back(static_cast<std::uint32_t>(i));
		}
	}

	for (const std::uint32_t rootId : roots) {
		state->dispatchOrQueue(state, rootId);
	}

	// Wait for completion while pumping inline affinity jobs on the calling thread.
	for (;;) {
		std::uint32_t inlineJobId = JobId::kInvalid;
		bool skipInline = false;

		{
			std::unique_lock<std::mutex> lock(state->mutex);
			state->cv.wait(lock, [&state]() {
				return state->remaining == 0 || !state->inlineQueue.empty();
			});

			if (state->remaining == 0) {
				break;
			}

			inlineJobId = state->inlineQueue.front();
			state->inlineQueue.pop_front();
			skipInline = state->hasError;
		}

		if (!skipInline) {
			try {
				nodes_[inlineJobId].body();
			} catch (...) {
				state->recordException(std::current_exception());
			}
		}
		state->onComplete(state, inlineJobId);
	}

	if (state->firstException) {
		std::rethrow_exception(state->firstException);
	}

	return true;
}

void JobGraph::clear()
{
	nodes_.clear();
}

std::size_t JobGraph::jobCount() const noexcept
{
	return nodes_.size();
}

bool JobGraph::empty() const noexcept
{
	return nodes_.empty();
}

// -----------------------------------------------------------------------------
// parallelFor
// -----------------------------------------------------------------------------

void parallelFor(
	ThreadPool& pool,
	std::size_t count,
	std::size_t grainSize,
	const std::function<void(std::size_t begin, std::size_t end)>& body)
{
	if (count == 0 || !body) {
		return;
	}

	const std::size_t grain = std::max<std::size_t>(grainSize, 1);
	if (count <= grain) {
		body(0, count);
		return;
	}

	const std::size_t chunkCount = (count + grain - 1) / grain;
	JobCounter counter(static_cast<std::int64_t>(chunkCount));
	std::mutex errorMutex;
	std::exception_ptr firstException;
	std::atomic<bool> hasError{false};

	for (std::size_t chunk = 0; chunk < chunkCount; ++chunk) {
		const std::size_t begin = chunk * grain;
		const std::size_t end = std::min(begin + grain, count);
		pool.enqueue([&body, &counter, &errorMutex, &firstException, &hasError, begin, end]() {
			if (!hasError.load(std::memory_order_acquire)) {
				try {
					body(begin, end);
				} catch (...) {
					std::lock_guard<std::mutex> lock(errorMutex);
					if (!firstException) {
						firstException = std::current_exception();
						hasError.store(true, std::memory_order_release);
					}
				}
			}
			counter.decrement();
		});
	}

	counter.wait();

	if (firstException) {
		std::rethrow_exception(firstException);
	}
}

} // namespace Util
} // namespace Elv
