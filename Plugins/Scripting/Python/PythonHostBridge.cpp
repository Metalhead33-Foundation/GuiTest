#include "PythonHostBridge.hpp"
#include "PythonCore.hpp"
#include <WasmBase/WasmVMContext.hpp>

namespace Mh::Scripting::Python {

PythonHostBridge::PythonHostBridge()
{
	ensurePythonInitialized();
}

PythonHostBridge::~PythonHostBridge()
{
	releaseAll();
}

void* PythonHostBridge::wrapValue(PyObject* value, WASM::VMContext* ownerCtx)
{
	if (value == nullptr) {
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
	Py_INCREF(value);
	slot->object = value;
	slot->refCount = 1u;
	slot->ownerCtx = ownerCtx;
	slot->live = true;
	liveSlots_.insert(slot);
	if (ownerCtx != nullptr) {
		instanceRoots_[ownerCtx].push_back(slot);
	}
	return slot;
}

PyObject* PythonHostBridge::unwrapValue(const void* ref) const noexcept
{
	if (ref == nullptr || liveSlots_.find(ref) == liveSlots_.end()) {
		Py_RETURN_NONE;
	}
	const auto* slot = static_cast<const Slot*>(ref);
	if (slot->object == nullptr) {
		Py_RETURN_NONE;
	}
	Py_INCREF(slot->object);
	return slot->object;
}

WASM::HostBridge PythonHostBridge::makeBridge() noexcept
{
	WASM::HostBridge bridge{};
	bridge.userData = this;
	bridge.references.isHostReference = &PythonHostBridge::isHostRefCallback;
	bridge.references.retain = &PythonHostBridge::retainCallback;
	bridge.references.release = &PythonHostBridge::releaseCallback;
	bridge.references.equals = &PythonHostBridge::equalsCallback;
	bridge.instanceCreated = &PythonHostBridge::instanceCreatedCallback;
	bridge.instanceDestroying = &PythonHostBridge::instanceDestroyingCallback;
	return bridge;
}

void PythonHostBridge::retainSlot(Slot* slot) noexcept
{
	if (slot == nullptr || !slot->live) {
		return;
	}
	++slot->refCount;
}

void PythonHostBridge::releaseSlot(Slot* slot) noexcept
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
	Py_XDECREF(slot->object);
	slot->object = nullptr;
	freeList_.push_back(slot->index);
}

void PythonHostBridge::releaseAll() noexcept
{
	instanceRoots_.clear();
	for (Slot& slot : slots_) {
		if (slot.live) {
			slot.live = false;
			slot.refCount = 0u;
			slot.ownerCtx = nullptr;
			Py_XDECREF(slot.object);
			slot.object = nullptr;
			freeList_.push_back(slot.index);
		}
	}
	liveSlots_.clear();
}

bool PythonHostBridge::isHostRefCallback(void* userData, WASM::VMContext*, const void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return false;
	}
	auto* self = static_cast<PythonHostBridge*>(userData);
	return self->liveSlots_.find(ref) != self->liveSlots_.end();
}

void PythonHostBridge::retainCallback(void* userData, WASM::VMContext*, void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return;
	}
	auto* self = static_cast<PythonHostBridge*>(userData);
	if (self->liveSlots_.find(ref) != self->liveSlots_.end()) {
		self->retainSlot(static_cast<Slot*>(ref));
	}
}

void PythonHostBridge::releaseCallback(void* userData, WASM::VMContext*, void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return;
	}
	auto* self = static_cast<PythonHostBridge*>(userData);
	if (self->liveSlots_.find(ref) != self->liveSlots_.end()) {
		self->releaseSlot(static_cast<Slot*>(ref));
	}
}

bool PythonHostBridge::equalsCallback(void* userData, WASM::VMContext*,
									  const void* lhs, const void* rhs) noexcept
{
	if (lhs == rhs) {
		return true;
	}
	if (userData == nullptr || lhs == nullptr || rhs == nullptr) {
		return false;
	}
	auto* self = static_cast<PythonHostBridge*>(userData);
	if (self->liveSlots_.find(lhs) == self->liveSlots_.end()
		|| self->liveSlots_.find(rhs) == self->liveSlots_.end()) {
		return false;
	}
	PyObject* a = static_cast<const Slot*>(lhs)->object;
	PyObject* b = static_cast<const Slot*>(rhs)->object;
	if (a == nullptr || b == nullptr) {
		return false;
	}
	const int eq = PyObject_RichCompareBool(a, b, Py_EQ);
	if (eq < 0) {
		PyErr_Clear();
		return false;
	}
	return eq == 1;
}

void PythonHostBridge::instanceCreatedCallback(void* userData, WASM::VMContext* context) noexcept
{
	if (userData == nullptr || context == nullptr) {
		return;
	}
	auto* self = static_cast<PythonHostBridge*>(userData);
	try {
		self->instanceRoots_.try_emplace(context);
	} catch (...) {
	}
	if (context->hostData == nullptr && self->defaultHostData_ != nullptr) {
		context->hostData = self->defaultHostData_;
	}
}

void PythonHostBridge::instanceDestroyingCallback(void* userData, WASM::VMContext* context) noexcept
{
	if (userData == nullptr || context == nullptr) {
		return;
	}
	auto* self = static_cast<PythonHostBridge*>(userData);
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

} // namespace Mh::Scripting::Python
