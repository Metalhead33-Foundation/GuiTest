#ifndef MH_SCRIPTING_WASM_AGENTSCHEDULER_HPP
#define MH_SCRIPTING_WASM_AGENTSCHEDULER_HPP
/**
 * @file WasmAgentScheduler.hpp
 * @brief Seam 4: `WASM::HostAgentScheduler` backed by `Elv::Util::ThreadPool`, per-worker
 *        `WASM::Agent`/`AgentScope`, quiescent `safepoint()` barrier, instance poisoning,
 *        and JS realm thread-affinity checks.
 */
#include <Elvavena/Util/Concurrency/ElvThreadPool.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmAgent.hpp>
#include <WasmBase/WasmConcurrency.hpp>
#include <WasmBase/WasmRuntime.hpp>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Mh::Scripting::Wasm {

/**
 * @brief Multi-agent scheduler implementing `WASM::HostAgentScheduler` on top of `Elv::Util::ThreadPool`.
 *
 * Each spawned worker creates its own `WASM::Agent` (via `Runtime::createAgent()` when attached)
 * and installs `WASM::AgentScope` for the duration of execution. Enforces quiescent safepoint
 * barriers (`THREADSAFETY.md` §9–§10), explicit instance poisoning on concurrent traps, and
 * single-thread affinity checks for the QuickJS realm.
 */
class MH_SCRIPTING_API ThreadPoolAgentScheduler {
public:
	/**
	 * @brief Creates a scheduler owning a private `Elv::Util::ThreadPool`.
	 * @param workerCount Number of pool worker threads (clamped to at least 1).
	 * @param runtime Optional non-owning runtime used to call `createAgent()` on spawned workers.
	 */
	explicit ThreadPoolAgentScheduler(std::size_t workerCount = 2,
										WASM::Runtime* runtime = nullptr);

	/**
	 * @brief Creates a scheduler borrowing an external `Elv::Util::ThreadPool`.
	 * @param pool External thread pool (must outlive this scheduler).
	 * @param runtime Optional non-owning runtime used to call `createAgent()` on spawned workers.
	 */
	explicit ThreadPoolAgentScheduler(Elv::Util::ThreadPool& pool,
										WASM::Runtime* runtime = nullptr);

	/** @brief Waits for all spawned agents to finish before destroying scheduler state. */
	~ThreadPoolAgentScheduler();

	ThreadPoolAgentScheduler(const ThreadPoolAgentScheduler&) = delete;
	ThreadPoolAgentScheduler& operator=(const ThreadPoolAgentScheduler&) = delete;

	/** @brief Builds a `WASM::HostAgentScheduler` hook table pointing to this scheduler. */
	WASM::HostAgentScheduler makeHooks() noexcept;

	/**
	 * @brief Spawns an agent worker on the thread pool with its own `WASM::Agent` and `AgentScope`.
	 * @param entry Callable invoked on the worker thread with the worker's `WASM::Agent&`.
	 * @param instanceKey Optional instance identity poisoned automatically if @p entry throws and
	 *                    @ref setPoisonOnTrap() is enabled.
	 * @return Unique scheduler-assigned agent ID (non-zero).
	 */
	std::uint64_t spawnAgent(std::function<void(WASM::Agent&)> entry,
							 const void* instanceKey = nullptr);

	/**
	 * @brief Blocks the calling agent until @ref wakeAgent() is called for @p agentId.
	 * @param agentId Identifier of the agent to park (or 0 to use the current agent's ID).
	 */
	void parkAgent(std::uint64_t agentId);

	/**
	 * @brief Wakes an agent waiting in @ref parkAgent().
	 * @param agentId Scheduler agent ID (or `WASM::Agent::id()`).
	 */
	void wakeAgent(std::uint64_t agentId);

	/**
	 * @brief Waits until the spawned agent identified by @p agentId finishes.
	 * @param agentId Scheduler agent ID returned by @ref spawnAgent().
	 */
	void joinAgent(std::uint64_t agentId);

	/** @brief Waits until every spawned agent finishes. */
	void joinAll();

	/**
	 * @brief Runs one cooperative scheduling step if any queued hook callbacks exist.
	 */
	void step();

	/**
	 * @brief Waits for all active agents to reach quiescence and then calls `runtime.safepoint()`.
	 * @param runtime Runtime whose instances should be collected safely.
	 */
	void quiescentSafepoint(WASM::Runtime& runtime);

	/** @brief Controls whether uncaught exceptions/traps in @ref spawnAgent() poison @p instanceKey. */
	void setPoisonOnTrap(bool enable) noexcept { poisonOnTrap_.store(enable, std::memory_order_relaxed); }
	/** @brief Returns whether automatic instance poisoning on concurrent traps is enabled. */
	bool poisonOnTrap() const noexcept { return poisonOnTrap_.load(std::memory_order_relaxed); }

	/**
	 * @brief Marks @p instanceKey as poisoned after a trap in a concurrent critical section.
	 * @param instanceKey Opaque instance pointer/key.
	 * @param reason Diagnostic message explaining why the instance was poisoned.
	 */
	void poisonInstance(const void* instanceKey, std::string reason);

	/** @brief Returns true if @p instanceKey is currently poisoned. */
	bool isInstancePoisoned(const void* instanceKey) const;

	/** @brief Returns the poison reason for @p instanceKey, if poisoned. */
	std::optional<std::string> poisonReason(const void* instanceKey) const;

	/** @brief Clears the poisoned flag for @p instanceKey. */
	void clearPoison(const void* instanceKey);

	/**
	 * @brief Records the OS thread that owns the single-threaded QuickJS realm.
	 * @param threadId Owning JS thread ID.
	 */
	void setJsRealmThread(std::thread::id threadId) noexcept;

	/** @brief Returns true when called from the registered QuickJS realm thread. */
	bool isOnJsRealmThread() const noexcept;

	/** @brief Number of currently running spawned agents. */
	std::size_t activeAgentCount() const noexcept { return activeCount_.load(std::memory_order_relaxed); }

	/** @brief Total number of safepoints completed through @ref quiescentSafepoint(). */
	std::uint64_t safepointCount() const noexcept { return safepointCount_.load(std::memory_order_relaxed); }

	/** @brief Returns the underlying `Elv::Util::ThreadPool`. */
	Elv::Util::ThreadPool& threadPool() noexcept { return *pool_; }

private:
	struct AgentEntry {
		bool done = false;
		bool wakeRequested = false;
		std::uint64_t runtimeAgentId = 0;
		std::mutex mutex;
		std::condition_variable cv;
	};

	static void hookSpawn(void* userData, void (*entry)(void*), void* argument);
	static void hookPark(void* userData);
	static void hookWake(void* userData, std::uint64_t agentId);
	static void hookJoin(void* userData, std::uint64_t agentId);
	static void hookStep(void* userData);

	std::shared_ptr<AgentEntry> findEntry(std::uint64_t id) const;

	std::unique_ptr<Elv::Util::ThreadPool> ownedPool_;
	Elv::Util::ThreadPool* pool_ = nullptr;
	WASM::Runtime* runtime_ = nullptr;

	std::atomic<std::uint64_t> nextAgentId_{ 1 };
	std::atomic<std::size_t> activeCount_{ 0 };
	std::atomic<std::uint64_t> safepointCount_{ 0 };
	std::atomic<bool> poisonOnTrap_{ true };

	mutable std::mutex registryMutex_;
	std::unordered_map<std::uint64_t, std::shared_ptr<AgentEntry>> agents_;
	std::unordered_map<std::uint64_t, std::uint64_t> runtimeToSchedulerId_;
	std::unordered_map<std::thread::id, std::uint64_t> threadToSchedulerId_;
	std::condition_variable allIdleCv_;

	std::mutex safepointMutex_;

	mutable std::mutex poisonMutex_;
	std::unordered_map<const void*, std::string> poisonedInstances_;

	std::atomic<std::thread::id> jsRealmThread_{};
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_AGENTSCHEDULER_HPP
