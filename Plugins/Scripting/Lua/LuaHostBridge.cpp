#include "LuaHostBridge.hpp"
#include <WasmBase/WasmVMContext.hpp>

namespace Mh::Scripting::Lua {

LuaHostBridge::LuaHostBridge(lua_State* L) noexcept
	: L_(L)
{
}

LuaHostBridge::~LuaHostBridge()
{
	releaseAll();
}

void* LuaHostBridge::wrapStackValue(int stackIndex, WASM::VMContext* ownerCtx)
{
	if (L_ == nullptr) {
		return nullptr;
	}
	lua_pushvalue(L_, stackIndex);
	const int ref = luaL_ref(L_, LUA_REGISTRYINDEX);
	if (ref == LUA_NOREF || ref == LUA_REFNIL) {
		return nullptr;
	}

	Slot* slot = nullptr;
	if (!freeList_.empty()) {
		const std::size_t idx = freeList_.back();
		freeList_.pop_back();
		slot = &slots_[idx];
	} else {
		slots_.emplace_back();
		slot = &slots_.back();
		slot->index = slots_.size() - 1u;
	}
	slot->luaRef = ref;
	slot->refCount = 1u;
	slot->ownerCtx = ownerCtx;
	slot->live = true;
	liveSlots_.insert(slot);
	if (ownerCtx != nullptr) {
		instanceRoots_[ownerCtx].push_back(slot);
	}
	return slot;
}

bool LuaHostBridge::pushUnwrappedValue(const void* ref) const noexcept
{
	if (L_ == nullptr || ref == nullptr || liveSlots_.find(ref) == liveSlots_.end()) {
		return false;
	}
	const auto* slot = static_cast<const Slot*>(ref);
	lua_rawgeti(L_, LUA_REGISTRYINDEX, slot->luaRef);
	return true;
}

WASM::HostBridge LuaHostBridge::makeBridge() noexcept
{
	WASM::HostBridge bridge{};
	bridge.userData = this;
	bridge.references.isHostReference = &LuaHostBridge::isHostRefCallback;
	bridge.references.retain = &LuaHostBridge::retainCallback;
	bridge.references.release = &LuaHostBridge::releaseCallback;
	bridge.references.equals = &LuaHostBridge::equalsCallback;
	bridge.instanceCreated = &LuaHostBridge::instanceCreatedCallback;
	bridge.instanceDestroying = &LuaHostBridge::instanceDestroyingCallback;
	return bridge;
}

void LuaHostBridge::retainSlot(Slot* slot) noexcept
{
	if (slot == nullptr || !slot->live) {
		return;
	}
	++slot->refCount;
}

void LuaHostBridge::releaseSlot(Slot* slot) noexcept
{
	if (slot == nullptr || !slot->live) {
		return;
	}
	if (slot->refCount > 1u) {
		--slot->refCount;
		return;
	}
	slot->refCount = 0u;
	slot->live = false;
	slot->ownerCtx = nullptr;
	liveSlots_.erase(slot);
	if (L_ != nullptr && slot->luaRef != LUA_NOREF) {
		luaL_unref(L_, LUA_REGISTRYINDEX, slot->luaRef);
	}
	slot->luaRef = LUA_NOREF;
	freeList_.push_back(slot->index);
}

void LuaHostBridge::releaseAll() noexcept
{
	instanceRoots_.clear();
	for (Slot& slot : slots_) {
		if (slot.live) {
			slot.live = false;
			slot.refCount = 0u;
			slot.ownerCtx = nullptr;
			if (L_ != nullptr && slot.luaRef != LUA_NOREF) {
				luaL_unref(L_, LUA_REGISTRYINDEX, slot.luaRef);
			}
			slot.luaRef = LUA_NOREF;
			freeList_.push_back(slot.index);
		}
	}
	liveSlots_.clear();
}

void LuaHostBridge::detachState() noexcept
{
	releaseAll();
	L_ = nullptr;
}

bool LuaHostBridge::isHostRefCallback(void* userData, WASM::VMContext*, const void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return false;
	}
	auto* self = static_cast<LuaHostBridge*>(userData);
	return self->liveSlots_.find(ref) != self->liveSlots_.end();
}

void LuaHostBridge::retainCallback(void* userData, WASM::VMContext*, void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return;
	}
	auto* self = static_cast<LuaHostBridge*>(userData);
	if (self->liveSlots_.find(ref) != self->liveSlots_.end()) {
		self->retainSlot(static_cast<Slot*>(ref));
	}
}

void LuaHostBridge::releaseCallback(void* userData, WASM::VMContext*, void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return;
	}
	auto* self = static_cast<LuaHostBridge*>(userData);
	if (self->liveSlots_.find(ref) != self->liveSlots_.end()) {
		self->releaseSlot(static_cast<Slot*>(ref));
	}
}

bool LuaHostBridge::equalsCallback(void* userData, WASM::VMContext*,
								   const void* lhs, const void* rhs) noexcept
{
	if (lhs == rhs) {
		return true;
	}
	if (userData == nullptr || lhs == nullptr || rhs == nullptr) {
		return false;
	}
	auto* self = static_cast<LuaHostBridge*>(userData);
	if (self->L_ == nullptr
		|| self->liveSlots_.find(lhs) == self->liveSlots_.end()
		|| self->liveSlots_.find(rhs) == self->liveSlots_.end()) {
		return false;
	}
	const auto* a = static_cast<const Slot*>(lhs);
	const auto* b = static_cast<const Slot*>(rhs);
	lua_rawgeti(self->L_, LUA_REGISTRYINDEX, a->luaRef);
	lua_rawgeti(self->L_, LUA_REGISTRYINDEX, b->luaRef);
	const bool equal = lua_rawequal(self->L_, -2, -1) != 0;
	lua_pop(self->L_, 2);
	return equal;
}

void LuaHostBridge::instanceCreatedCallback(void* userData, WASM::VMContext* context) noexcept
{
	if (userData == nullptr || context == nullptr) {
		return;
	}
	auto* self = static_cast<LuaHostBridge*>(userData);
	try {
		self->instanceRoots_.try_emplace(context);
	} catch (...) {
	}
	if (context->hostData == nullptr && self->defaultHostData_ != nullptr) {
		context->hostData = self->defaultHostData_;
	}
}

void LuaHostBridge::instanceDestroyingCallback(void* userData, WASM::VMContext* context) noexcept
{
	if (userData == nullptr || context == nullptr) {
		return;
	}
	auto* self = static_cast<LuaHostBridge*>(userData);
	auto it = self->instanceRoots_.find(context);
	if (it == self->instanceRoots_.end()) {
		return;
	}
	const std::vector<Slot*> owned = std::move(it->second);
	self->instanceRoots_.erase(it);
	for (Slot* slot : owned) {
		self->releaseSlot(slot);
	}
}

} // namespace Mh::Scripting::Lua
