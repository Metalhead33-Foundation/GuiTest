#ifndef ELVJOBGRAPH_HPP
#define ELVJOBGRAPH_HPP

/**
 * @file ElvJobGraph.hpp
 * @brief Counter-driven DAG job graph and parallel-for helpers over ThreadPool.
 *
 * Provides deterministic dependency ordering, parallel range batching with
 * configurable grain size, and main/render-thread affinity dispatch without
 * adding a second thread pool implementation.
 *
 * @section elv_jobgraph_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Worker thread execution | `Elv::Util::ThreadPool` | a second worker pool or thread-spawning scheduler |
 * | Async submission contract | `Elv::Util::AsyncExecutor` | a separate executor trait or interface |
 * | Affinity queue pattern | `Elv::Util::CommandQueue` (caller-provided runners) | a hardcoded window/render thread handle |
 *
 * `JobGraph` adds only dependency edges, cycle validation, completion counters,
 * and affinity routing on top of `ThreadPool` so per-frame culling, animation
 * sampling, skin-palette evaluation, and parallel command recording can fan
 * out deterministically.
 */

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <Elvavena/Util/Concurrency/ElvThreadPool.hpp>
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

namespace Elv {
namespace Util {

/**
 * @enum JobAffinity
 * @brief Thread affinity requirement for a job node inside a JobGraph.
 */
enum class JobAffinity : std::uint8_t {
	/** Execute on any ThreadPool worker thread. */
	AnyWorker = 0,
	/** Execute via the main-thread runner (or inline on the calling thread if unset). */
	MainThread,
	/** Execute via the render-thread runner (or inline on the calling thread if unset). */
	RenderThread,
};

/**
 * @struct JobId
 * @brief Strong handle identifying a node registered in a JobGraph.
 */
struct JobId {
	/** Sentinel value representing an invalid or unassigned job handle. */
	static constexpr std::uint32_t kInvalid = ~std::uint32_t(0);

	/** Zero-based index inside the owning JobGraph, or kInvalid. */
	std::uint32_t value = kInvalid;

	/**
	 * @brief Checks whether this handle refers to a job slot rather than kInvalid.
	 * @return True if value is not kInvalid.
	 */
	[[nodiscard]] constexpr bool valid() const noexcept { return value != kInvalid; }

	/**
	 * @brief Compares two job handles for equality.
	 * @param other Handle to compare against.
	 * @return True if both handles hold the same value.
	 */
	[[nodiscard]] constexpr bool operator==(const JobId& other) const noexcept = default;
};

/**
 * @class JobCounter
 * @brief Thread-safe countdown latch used to synchronize asynchronous jobs.
 *
 * Callers increment the counter before scheduling work, workers decrement it
 * on completion, and waiters block in wait() until the count reaches zero.
 * Decrements saturate at zero so over-decrement bugs cannot wrap negative or
 * deadlock waiters.
 */
class MH_UTIL_API JobCounter {
public:
	/**
	 * @brief Constructs a counter with an optional initial count.
	 * @param initial Starting count (negative values are clamped to zero).
	 */
	explicit JobCounter(std::int64_t initial = 0);

	/**
	 * @brief Destroys the counter.
	 */
	~JobCounter() = default;

	JobCounter(const JobCounter&) = delete;
	JobCounter& operator=(const JobCounter&) = delete;
	JobCounter(JobCounter&&) = delete;
	JobCounter& operator=(JobCounter&&) = delete;

	/**
	 * @brief Adds delta to the pending job count.
	 * @param delta Positive increment to add (non-positive values are ignored).
	 */
	void increment(std::int64_t delta = 1);

	/**
	 * @brief Subtracts delta from the pending job count, clamping at zero.
	 *
	 * Wakes all threads blocked in wait() when the count transitions to zero.
	 *
	 * @param delta Positive decrement to apply (non-positive values are ignored).
	 */
	void decrement(std::int64_t delta = 1);

	/**
	 * @brief Returns the current pending job count.
	 * @return Non-negative count snapshot.
	 */
	[[nodiscard]] std::int64_t value() const noexcept;

	/**
	 * @brief Checks whether all tracked work has completed.
	 * @return True when the counter is zero.
	 */
	[[nodiscard]] bool isComplete() const noexcept;

	/**
	 * @brief Blocks until the pending job count reaches zero.
	 */
	void wait();

private:
	mutable std::mutex mutex_;
	std::condition_variable cv_;
	std::int64_t count_ = 0;
};

/**
 * @struct JobAffinityRunners
 * @brief Optional dispatch callbacks for affinity-pinned JobGraph nodes.
 *
 * When a runner is empty, jobs with that affinity are executed inline by the
 * thread calling JobGraph::execute(), ensuring execution never deadlocks in
 * single-threaded or headless contexts.
 */
struct JobAffinityRunners {
	/** Runner receiving JobAffinity::MainThread tasks. */
	std::function<void(std::function<void()>)> mainThread;
	/** Runner receiving JobAffinity::RenderThread tasks. */
	std::function<void(std::function<void()>)> renderThread;
};

/**
 * @class JobGraph
 * @brief Directed acyclic graph (DAG) of jobs dispatched over a ThreadPool.
 *
 * Nodes are registered with addJob(), addBarrier(), or addParallelFor(), linked
 * via prerequisite lists or addDependency(), validated for cycles with
 * validate(), and executed to completion with execute().
 *
 * A single JobGraph instance may be executed repeatedly; all scheduling state
 * is scoped to each execute() invocation.
 */
class MH_UTIL_API JobGraph {
public:
	/**
	 * @brief Constructs an empty job graph.
	 */
	JobGraph() = default;

	/**
	 * @brief Destroys the job graph.
	 */
	~JobGraph() = default;

	/**
	 * @brief Registers a job node with optional affinity and prerequisites.
	 * @param name Human-readable label for diagnostics.
	 * @param body Callable executed when all prerequisites complete.
	 * @param affinity Target thread affinity for execution.
	 * @param prerequisites Existing job handles that must finish first.
	 * @return Handle identifying the newly registered job.
	 */
	JobId addJob(
		std::string name,
		std::function<void()> body,
		JobAffinity affinity = JobAffinity::AnyWorker,
		std::span<const JobId> prerequisites = {});

	/**
	 * @brief Registers a no-op synchronization barrier node.
	 * @param name Human-readable label for diagnostics.
	 * @param prerequisites Existing job handles joined by this barrier.
	 * @return Handle identifying the barrier node.
	 */
	JobId addBarrier(
		std::string name,
		std::span<const JobId> prerequisites = {});

	/**
	 * @brief Adds a directed dependency edge from prerequisite to dependent.
	 *
	 * Duplicate edges are accepted without incrementing in-degree twice.
	 *
	 * @param prerequisite Job that must complete first.
	 * @param dependent Job that waits on prerequisite.
	 * @return False if either handle is invalid/out-of-range or equals the other.
	 */
	bool addDependency(JobId prerequisite, JobId dependent);

	/**
	 * @brief Registers a chunked parallel-for fan-out joined by a barrier node.
	 *
	 * Splits [0, count) into contiguous ranges of at most max(grainSize, 1)
	 * elements, wires each chunk after prerequisites, and connects all chunks
	 * into a returned join barrier. When count is zero (or body is empty), only
	 * the join barrier is added and wired to prerequisites.
	 *
	 * @param name Base label for diagnostics.
	 * @param count Total number of elements to iterate.
	 * @param grainSize Maximum elements per chunk (clamped to at least 1).
	 * @param body Range callback receiving half-open [begin, end) indices.
	 * @param prerequisites Existing job handles that must finish before chunks start.
	 * @return Handle identifying the join barrier node.
	 */
	JobId addParallelFor(
		std::string name,
		std::size_t count,
		std::size_t grainSize,
		std::function<void(std::size_t begin, std::size_t end)> body,
		std::span<const JobId> prerequisites = {});

	/**
	 * @brief Verifies that the graph is acyclic via Kahn's topological sort.
	 * @param error Optional output string describing the validation failure.
	 * @return True if the graph contains no cycles.
	 */
	[[nodiscard]] bool validate(std::string* error = nullptr) const;

	/**
	 * @brief Executes all jobs in dependency order and waits for completion.
	 *
	 * If validation detects a cycle, returns false immediately without running
	 * any job callbacks. If a job throws, the first exception is captured,
	 * unstarted dependent jobs are skipped without hanging, all already
	 * in-flight jobs are drained, and the captured exception is rethrown.
	 *
	 * @param pool Worker pool used for JobAffinity::AnyWorker jobs.
	 * @param runners Optional dispatch callbacks for affinity-pinned jobs.
	 * @return True if execution ran (or the graph was empty), false if cyclic.
	 */
	bool execute(ThreadPool& pool, JobAffinityRunners runners = {});

	/**
	 * @brief Removes all registered jobs and dependencies.
	 */
	void clear();

	/**
	 * @brief Returns the number of registered job nodes (including barriers).
	 * @return Node count.
	 */
	[[nodiscard]] std::size_t jobCount() const noexcept;

	/**
	 * @brief Checks whether the graph has no registered nodes.
	 * @return True when jobCount() is zero.
	 */
	[[nodiscard]] bool empty() const noexcept;

private:
	/**
	 * @brief Internal representation of a single node in the DAG.
	 */
	struct Node {
		std::string name;
		std::function<void()> body;
		JobAffinity affinity = JobAffinity::AnyWorker;
		std::vector<std::uint32_t> dependents;
		std::uint32_t inDegree = 0;
	};

	std::vector<Node> nodes_;
};

/**
 * @brief Executes a half-open range [0, count) in parallel across a ThreadPool.
 *
 * When count is zero (or body is empty), returns immediately. When count is at
 * most max(grainSize, 1), executes inline on the calling thread without pool
 * overhead. Otherwise dispatches chunks to pool, waits via JobCounter, and
 * rethrows the first exception after all in-flight chunks drain.
 *
 * @param pool Worker pool used to run range chunks.
 * @param count Total number of elements.
 * @param grainSize Maximum elements per chunk (clamped to at least 1).
 * @param body Callback receiving half-open [begin, end) bounds.
 */
MH_UTIL_API void parallelFor(
	ThreadPool& pool,
	std::size_t count,
	std::size_t grainSize,
	const std::function<void(std::size_t begin, std::size_t end)>& body);

} // namespace Util
} // namespace Elv

#endif // ELVJOBGRAPH_HPP
