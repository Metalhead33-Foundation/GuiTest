#include "WasmHostObjectRegistry.hpp"
#include <tuple>
#include <utility>

namespace Mh::Scripting::Wasm {

WASM::HostHandle NativeHandleTable::acquireErased(std::shared_ptr<void> object, std::type_index type)
{
	if (!object) {
		return WASM::HostHandle{};
	}
	std::lock_guard<std::mutex> lock(mutex_);
	std::uint32_t index = 0;
	if (free_.empty()) {
		Slot slot;
		slot.object = std::move(object);
		slot.type = type;
		slot.live = true;
		slots_.push_back(std::move(slot));
		index = static_cast<std::uint32_t>(slots_.size() - 1u);
	} else {
		index = free_.back();
		free_.pop_back();
		Slot& slot = slots_[index];
		slot.object = std::move(object);
		slot.type = type;
		slot.live = true;
	}
	++live_;
	return WASM::HostHandle::pack(index, slots_[index].generation);
}

void* NativeHandleTable::resolveErased(WASM::HostHandle handle, std::type_index type,
									   std::shared_ptr<void>* out) const noexcept
{
	if (handle.isNone() || handle.generation() == 0u) {
		return nullptr;
	}
	std::lock_guard<std::mutex> lock(mutex_);
	const std::uint32_t index = handle.index();
	if (index >= slots_.size()) {
		return nullptr;
	}
	const Slot& slot = slots_[index];
	if (!slot.live || slot.generation != handle.generation() || slot.type != type) {
		return nullptr;
	}
	if (out != nullptr) {
		*out = slot.object;
	}
	return slot.object.get();
}

bool NativeHandleTable::release(WASM::HostHandle handle) noexcept
{
	if (handle.isNone() || handle.generation() == 0u) {
		return false;
	}
	std::lock_guard<std::mutex> lock(mutex_);
	const std::uint32_t index = handle.index();
	if (index >= slots_.size()) {
		return false;
	}
	Slot& slot = slots_[index];
	if (!slot.live || slot.generation != handle.generation()) {
		return false;
	}
	slot.object.reset();
	slot.type = typeid(void);
	slot.live = false;
	++slot.generation;
	if (slot.generation == 0u) {
		slot.generation = 1u;
	}
	free_.push_back(index);
	--live_;
	return true;
}

std::size_t NativeHandleTable::liveCount() const noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	return live_;
}

void NativeHandleTable::clear() noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (std::size_t i = 0; i < slots_.size(); ++i) {
		if (slots_[i].live) {
			slots_[i].object.reset();
			slots_[i].type = typeid(void);
			slots_[i].live = false;
			++slots_[i].generation;
			if (slots_[i].generation == 0u) {
				slots_[i].generation = 1u;
			}
			free_.push_back(static_cast<std::uint32_t>(i));
		}
	}
	live_ = 0;
}

HostObjectRegistry::HostObjectRegistry(WASM::Store& store) noexcept
	: store_(store), gcHandles_(store)
{
}

HostObjectRegistry::~HostObjectRegistry()
{
	clearSubscriptions();
}

WASM::HostType HostObjectRegistry::internType(const WASM::HostTypeDefinition& definition)
{
	return WASM::HostType::intern(store_, definition);
}

WASM::HostHandle HostObjectRegistry::createStructHandle(const WASM::HostType& type)
{
	WASM::HostObject obj = WASM::HostObject::createStruct(store_, type);
	return gcHandles_.acquire(std::move(obj), type);
}

WASM::HostHandle HostObjectRegistry::createArrayHandle(const WASM::HostType& type, std::uint32_t length)
{
	WASM::HostObject obj = WASM::HostObject::createArray(store_, type, length);
	return gcHandles_.acquire(std::move(obj), type);
}

void HostObjectRegistry::registerResourceDrop(WASM::ComponentInstanceValue& bag,
											  std::uint32_t typeId,
											  std::function<void(std::uint32_t)> onDrop)
{
	bag.resourceDrops.insert_or_assign(typeId, std::move(onDrop));
}

bool HostObjectRegistry::unsubscribe(std::uint64_t subscriptionId) noexcept
{
	std::function<void()> disconnect;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = subscriptions_.find(subscriptionId);
		if (it == subscriptions_.end()) {
			return false;
		}
		disconnect = std::move(it->second);
		subscriptions_.erase(it);
	}
	if (disconnect) {
		try {
			disconnect();
		} catch (...) {
		}
	}
	return true;
}

void HostObjectRegistry::clearSubscriptions() noexcept
{
	std::unordered_map<std::uint64_t, std::function<void()>> subs;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		subs = std::move(subscriptions_);
		subscriptions_.clear();
		dispatchQueue_.clear();
	}
	for (auto& [id, disconnect] : subs) {
		(void)id;
		if (disconnect) {
			try {
				disconnect();
			} catch (...) {
			}
		}
	}
}

void HostObjectRegistry::enqueueDispatch(std::function<void()> task)
{
	if (!task) {
		return;
	}
	std::lock_guard<std::mutex> lock(mutex_);
	dispatchQueue_.push_back(std::move(task));
}

bool HostObjectRegistry::isSubscribed(std::uint64_t id) const noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	return subscriptions_.find(id) != subscriptions_.end();
}

std::size_t HostObjectRegistry::pumpSignalQueue()
{
	std::deque<std::function<void()>> batch;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		batch.swap(dispatchQueue_);
	}
	std::size_t count = 0;
	for (auto& task : batch) {
		task();
		++count;
	}
	return count;
}

std::size_t HostObjectRegistry::pendingSignalCount() const noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	return dispatchQueue_.size();
}

} // namespace Mh::Scripting::Wasm
