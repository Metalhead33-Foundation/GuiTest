#include "RubyHostBridge.hpp"
#include "RubyCore.hpp"
#include <WasmBase/WasmVMContext.hpp>

namespace Mh::Scripting::Ruby {

RubyHostBridge::RubyHostBridge()
{
	ensureRubyInitialized();
	rootArray_ = rb_ary_new();
	rb_gc_register_address(&rootArray_);
}

RubyHostBridge::~RubyHostBridge()
{
	releaseAll();
	if (rootArray_ != Qnil) {
		rb_gc_unregister_address(&rootArray_);
		rootArray_ = Qnil;
	}
}

void* RubyHostBridge::wrapValue(VALUE value, WASM::VMContext* ownerCtx)
{
	if (rootArray_ == Qnil) {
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
	rb_ary_store(rootArray_, static_cast<long>(slot->index), value);
	slot->refCount = 1u;
	slot->ownerCtx = ownerCtx;
	slot->live = true;
	liveSlots_.insert(slot);
	if (ownerCtx != nullptr) {
		instanceRoots_[ownerCtx].push_back(slot);
	}
	return slot;
}

VALUE RubyHostBridge::unwrapValue(const void* ref) const noexcept
{
	if (rootArray_ == Qnil || ref == nullptr || liveSlots_.find(ref) == liveSlots_.end()) {
		return Qnil;
	}
	const auto* slot = static_cast<const Slot*>(ref);
	return rb_ary_entry(rootArray_, static_cast<long>(slot->index));
}

WASM::HostBridge RubyHostBridge::makeBridge() noexcept
{
	WASM::HostBridge bridge{};
	bridge.userData = this;
	bridge.references.isHostReference = &RubyHostBridge::isHostRefCallback;
	bridge.references.retain = &RubyHostBridge::retainCallback;
	bridge.references.release = &RubyHostBridge::releaseCallback;
	bridge.references.equals = &RubyHostBridge::equalsCallback;
	bridge.instanceCreated = &RubyHostBridge::instanceCreatedCallback;
	bridge.instanceDestroying = &RubyHostBridge::instanceDestroyingCallback;
	return bridge;
}

void RubyHostBridge::retainSlot(Slot* slot) noexcept
{
	if (slot == nullptr || !slot->live) {
		return;
	}
	++slot->refCount;
}

void RubyHostBridge::releaseSlot(Slot* slot) noexcept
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
	if (rootArray_ != Qnil) {
		rb_ary_store(rootArray_, static_cast<long>(slot->index), Qnil);
	}
	freeList_.push_back(slot->index);
}

void RubyHostBridge::releaseAll() noexcept
{
	instanceRoots_.clear();
	for (Slot& slot : slots_) {
		if (slot.live) {
			slot.live = false;
			slot.refCount = 0u;
			slot.ownerCtx = nullptr;
			if (rootArray_ != Qnil) {
				rb_ary_store(rootArray_, static_cast<long>(slot.index), Qnil);
			}
			freeList_.push_back(slot.index);
		}
	}
	liveSlots_.clear();
}

bool RubyHostBridge::isHostRefCallback(void* userData, WASM::VMContext*, const void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return false;
	}
	auto* self = static_cast<RubyHostBridge*>(userData);
	return self->liveSlots_.find(ref) != self->liveSlots_.end();
}

void RubyHostBridge::retainCallback(void* userData, WASM::VMContext*, void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return;
	}
	auto* self = static_cast<RubyHostBridge*>(userData);
	if (self->liveSlots_.find(ref) != self->liveSlots_.end()) {
		self->retainSlot(static_cast<Slot*>(ref));
	}
}

void RubyHostBridge::releaseCallback(void* userData, WASM::VMContext*, void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return;
	}
	auto* self = static_cast<RubyHostBridge*>(userData);
	if (self->liveSlots_.find(ref) != self->liveSlots_.end()) {
		self->releaseSlot(static_cast<Slot*>(ref));
	}
}

bool RubyHostBridge::equalsCallback(void* userData, WASM::VMContext*,
									const void* lhs, const void* rhs) noexcept
{
	if (lhs == rhs) {
		return true;
	}
	if (userData == nullptr || lhs == nullptr || rhs == nullptr) {
		return false;
	}
	auto* self = static_cast<RubyHostBridge*>(userData);
	if (self->rootArray_ == Qnil
		|| self->liveSlots_.find(lhs) == self->liveSlots_.end()
		|| self->liveSlots_.find(rhs) == self->liveSlots_.end()) {
		return false;
	}
	const VALUE a = self->unwrapValue(lhs);
	const VALUE b = self->unwrapValue(rhs);
	return protectedEqual(a, b);
}

void RubyHostBridge::instanceCreatedCallback(void* userData, WASM::VMContext* context) noexcept
{
	if (userData == nullptr || context == nullptr) {
		return;
	}
	auto* self = static_cast<RubyHostBridge*>(userData);
	try {
		self->instanceRoots_.try_emplace(context);
	} catch (...) {
	}
	if (context->hostData == nullptr && self->defaultHostData_ != nullptr) {
		context->hostData = self->defaultHostData_;
	}
}

void RubyHostBridge::instanceDestroyingCallback(void* userData, WASM::VMContext* context) noexcept
{
	if (userData == nullptr || context == nullptr) {
		return;
	}
	auto* self = static_cast<RubyHostBridge*>(userData);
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

} // namespace Mh::Scripting::Ruby
