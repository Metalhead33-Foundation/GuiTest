#include "WasmAgentScheduler.hpp"
#include <algorithm>
#include <exception>

namespace Mh::Scripting::Wasm {

ThreadPoolAgentScheduler::ThreadPoolAgentScheduler(std::size_t workerCount,
												   WASM::Runtime* runtime)
	: ownedPool_(std::make_unique<Elv::Util::ThreadPool>(std::max<std::size_t>(1, workerCount)))
	, pool_(ownedPool_.get())
	, runtime_(runtime)
{
}

ThreadPoolAgentScheduler::ThreadPoolAgentScheduler(Elv::Util::ThreadPool& pool,
												   WASM::Runtime* runtime)
	: pool_(&pool)
	, runtime_(runtime)
{
}

ThreadPoolAgentScheduler::~ThreadPoolAgentScheduler()
{
	joinAll();
}

WASM::HostAgentScheduler ThreadPoolAgentScheduler::makeHooks() noexcept
{
	WASM::HostAgentScheduler hooks{};
	hooks.userData = this;
	hooks.spawn = &ThreadPoolAgentScheduler::hookSpawn;
	hooks.park = &ThreadPoolAgentScheduler::hookPark;
	hooks.wake = &ThreadPoolAgentScheduler::hookWake;
	hooks.join = &ThreadPoolAgentScheduler::hookJoin;
	hooks.step = &ThreadPoolAgentScheduler::hookStep;
	return hooks;
}

std::shared_ptr<ThreadPoolAgentScheduler::AgentEntry> ThreadPoolAgentScheduler::findEntry(std::uint64_t id) const
{
	std::lock_guard<std::mutex> lock(registryMutex_);
	auto it = agents_.find(id);
	if (it != agents_.end()) {
		return it->second;
	}
	auto mapIt = runtimeToSchedulerId_.find(id);
	if (mapIt != runtimeToSchedulerId_.end()) {
		auto it2 = agents_.find(mapIt->second);
		if (it2 != agents_.end()) {
			return it2->second;
		}
	}
	return nullptr;
}

std::uint64_t ThreadPoolAgentScheduler::spawnAgent(std::function<void(WASM::Agent&)> entry,
												   const void* instanceKey)
{
	if (!entry) {
		return 0;
	}
	const std::uint64_t schedId = nextAgentId_.fetch_add(1u, std::memory_order_relaxed);
	auto state = std::make_shared<AgentEntry>();
	{
		std::lock_guard<std::mutex> lock(registryMutex_);
		agents_.emplace(schedId, state);
	}
	activeCount_.fetch_add(1u, std::memory_order_relaxed);

	pool_->enqueue([this, schedId, state, entry = std::move(entry), instanceKey]() mutable {
		std::unique_ptr<WASM::Agent> agent;
		if (runtime_ != nullptr) {
			agent = runtime_->createAgent();
		} else {
			agent = std::make_unique<WASM::Agent>();
		}
		const std::uint64_t runtimeId = agent->id();
		{
			std::lock_guard<std::mutex> lock(registryMutex_);
			state->runtimeAgentId = runtimeId;
			runtimeToSchedulerId_[runtimeId] = schedId;
			threadToSchedulerId_[std::this_thread::get_id()] = schedId;
		}

		try {
			WASM::AgentScope scope(*agent);
			entry(*agent);
		} catch (const std::exception& ex) {
			if (instanceKey != nullptr && poisonOnTrap_.load(std::memory_order_relaxed)) {
				poisonInstance(instanceKey, ex.what());
			}
		} catch (...) {
			if (instanceKey != nullptr && poisonOnTrap_.load(std::memory_order_relaxed)) {
				poisonInstance(instanceKey, "unknown trap/exception in concurrent agent");
			}
		}

		{
			std::lock_guard<std::mutex> lock(registryMutex_);
			threadToSchedulerId_.erase(std::this_thread::get_id());
			runtimeToSchedulerId_.erase(runtimeId);
		}
		{
			std::lock_guard<std::mutex> lock(state->mutex);
			state->done = true;
			state->wakeRequested = true;
		}
		state->cv.notify_all();

		if (activeCount_.fetch_sub(1u, std::memory_order_acq_rel) == 1u) {
			std::lock_guard<std::mutex> lock(registryMutex_);
			allIdleCv_.notify_all();
		}
	});
	return schedId;
}

void ThreadPoolAgentScheduler::parkAgent(std::uint64_t agentId)
{
	std::uint64_t resolvedId = agentId;
	if (resolvedId == 0) {
		std::lock_guard<std::mutex> lock(registryMutex_);
		auto it = threadToSchedulerId_.find(std::this_thread::get_id());
		if (it != threadToSchedulerId_.end()) {
			resolvedId = it->second;
		} else if (WASM::Agent* cur = WASM::currentAgent(); cur != nullptr) {
			resolvedId = cur->id();
		}
	}

	auto state = findEntry(resolvedId);
	if (!state) {
		// Allow parking an ad-hoc calling thread/agent by lazily registering it.
		state = std::make_shared<AgentEntry>();
		std::lock_guard<std::mutex> lock(registryMutex_);
		if (resolvedId == 0) {
			resolvedId = nextAgentId_.fetch_add(1u, std::memory_order_relaxed);
		}
		agents_[resolvedId] = state;
		threadToSchedulerId_[std::this_thread::get_id()] = resolvedId;
	}

	std::unique_lock<std::mutex> lock(state->mutex);
	state->cv.wait(lock, [&state]() { return state->wakeRequested || state->done; });
	state->wakeRequested = false;
}

void ThreadPoolAgentScheduler::wakeAgent(std::uint64_t agentId)
{
	auto state = findEntry(agentId);
	if (!state) {
		return;
	}
	{
		std::lock_guard<std::mutex> lock(state->mutex);
		state->wakeRequested = true;
	}
	state->cv.notify_all();
}

void ThreadPoolAgentScheduler::joinAgent(std::uint64_t agentId)
{
	auto state = findEntry(agentId);
	if (!state) {
		return;
	}
	std::unique_lock<std::mutex> lock(state->mutex);
	state->cv.wait(lock, [&state]() { return state->done; });
}

void ThreadPoolAgentScheduler::joinAll()
{
	std::unique_lock<std::mutex> lock(registryMutex_);
	allIdleCv_.wait(lock, [this]() {
		return activeCount_.load(std::memory_order_acquire) == 0u;
	});
}

void ThreadPoolAgentScheduler::step()
{
	std::this_thread::yield();
}

void ThreadPoolAgentScheduler::quiescentSafepoint(WASM::Runtime& runtime)
{
	std::lock_guard<std::mutex> guard(safepointMutex_);
	joinAll();
	runtime.safepoint();
	safepointCount_.fetch_add(1u, std::memory_order_relaxed);
}

void ThreadPoolAgentScheduler::poisonInstance(const void* instanceKey, std::string reason)
{
	if (instanceKey == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> lock(poisonMutex_);
	poisonedInstances_.insert_or_assign(instanceKey, std::move(reason));
}

bool ThreadPoolAgentScheduler::isInstancePoisoned(const void* instanceKey) const
{
	if (instanceKey == nullptr) {
		return false;
	}
	std::lock_guard<std::mutex> lock(poisonMutex_);
	return poisonedInstances_.find(instanceKey) != poisonedInstances_.end();
}

std::optional<std::string> ThreadPoolAgentScheduler::poisonReason(const void* instanceKey) const
{
	if (instanceKey == nullptr) {
		return std::nullopt;
	}
	std::lock_guard<std::mutex> lock(poisonMutex_);
	auto it = poisonedInstances_.find(instanceKey);
	if (it == poisonedInstances_.end()) {
		return std::nullopt;
	}
	return it->second;
}

void ThreadPoolAgentScheduler::clearPoison(const void* instanceKey)
{
	if (instanceKey == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> lock(poisonMutex_);
	poisonedInstances_.erase(instanceKey);
}

void ThreadPoolAgentScheduler::setJsRealmThread(std::thread::id threadId) noexcept
{
	jsRealmThread_.store(threadId, std::memory_order_release);
}

bool ThreadPoolAgentScheduler::isOnJsRealmThread() const noexcept
{
	return std::this_thread::get_id() == jsRealmThread_.load(std::memory_order_acquire);
}

void ThreadPoolAgentScheduler::hookSpawn(void* userData, void (*entry)(void*), void* argument)
{
	auto* self = static_cast<ThreadPoolAgentScheduler*>(userData);
	if (self == nullptr || entry == nullptr) {
		return;
	}
	self->spawnAgent([entry, argument](WASM::Agent&) { entry(argument); });
}

void ThreadPoolAgentScheduler::hookPark(void* userData)
{
	auto* self = static_cast<ThreadPoolAgentScheduler*>(userData);
	if (self != nullptr) {
		self->parkAgent(0);
	}
}

void ThreadPoolAgentScheduler::hookWake(void* userData, std::uint64_t agentId)
{
	auto* self = static_cast<ThreadPoolAgentScheduler*>(userData);
	if (self != nullptr) {
		self->wakeAgent(agentId);
	}
}

void ThreadPoolAgentScheduler::hookJoin(void* userData, std::uint64_t agentId)
{
	auto* self = static_cast<ThreadPoolAgentScheduler*>(userData);
	if (self != nullptr) {
		self->joinAgent(agentId);
	}
}

void ThreadPoolAgentScheduler::hookStep(void* userData)
{
	auto* self = static_cast<ThreadPoolAgentScheduler*>(userData);
	if (self != nullptr) {
		self->step();
	}
}

} // namespace Mh::Scripting::Wasm
