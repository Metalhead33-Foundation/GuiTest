#include "WasmQuickJsBridge.hpp"
#include <WasmBase/WasmVMContext.hpp>
#include <cmath>
#include <cstring>
#include <string_view>

namespace Mh::Scripting::Wasm {

QuickJsHostBridge::QuickJsHostBridge(JSContext* cx) noexcept
	: cx_(cx), rt_(cx != nullptr ? JS_GetRuntime(cx) : nullptr)
{
}

QuickJsHostBridge::~QuickJsHostBridge()
{
	releaseAll();
}

void* QuickJsHostBridge::wrapValue(JSValueConst value, WASM::VMContext* ownerCtx)
{
	if (cx_ == nullptr) {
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
	slot->value = JS_DupValue(cx_, value);
	slot->refCount = 1u;
	slot->ownerCtx = ownerCtx;
	slot->live = true;
	liveSlots_.insert(slot);
	if (ownerCtx != nullptr) {
		instanceRoots_[ownerCtx].push_back(slot);
	}
	return slot;
}

JSValue QuickJsHostBridge::unwrapValue(const void* ref) const noexcept
{
	if (cx_ == nullptr || ref == nullptr || liveSlots_.find(ref) == liveSlots_.end()) {
		return JS_UNDEFINED;
	}
	const auto* slot = static_cast<const Slot*>(ref);
	return JS_DupValue(cx_, slot->value);
}

WASM::HostBridge QuickJsHostBridge::makeBridge() noexcept
{
	WASM::HostBridge bridge{};
	bridge.userData = this;
	bridge.references.isHostReference = &QuickJsHostBridge::isHostRefCallback;
	bridge.references.retain = &QuickJsHostBridge::retainCallback;
	bridge.references.release = &QuickJsHostBridge::releaseCallback;
	bridge.references.equals = &QuickJsHostBridge::equalsCallback;
	bridge.instanceCreated = &QuickJsHostBridge::instanceCreatedCallback;
	bridge.instanceDestroying = &QuickJsHostBridge::instanceDestroyingCallback;
	return bridge;
}

void QuickJsHostBridge::retainSlot(Slot* slot) noexcept
{
	if (slot == nullptr || !slot->live) {
		return;
	}
	++slot->refCount;
}

void QuickJsHostBridge::releaseSlot(Slot* slot) noexcept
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
	if (rt_ != nullptr && !JS_IsUndefined(slot->value)) {
		JS_FreeValueRT(rt_, slot->value);
	}
	slot->value = JS_UNDEFINED;
	freeList_.push_back(slot->index);
}

void QuickJsHostBridge::releaseAll() noexcept
{
	instanceRoots_.clear();
	for (Slot& slot : slots_) {
		if (slot.live) {
			slot.live = false;
			slot.refCount = 0u;
			slot.ownerCtx = nullptr;
			if (rt_ != nullptr && !JS_IsUndefined(slot.value)) {
				JS_FreeValueRT(rt_, slot.value);
			}
			slot.value = JS_UNDEFINED;
			freeList_.push_back(slot.index);
		}
	}
	liveSlots_.clear();
}

void QuickJsHostBridge::detachContext() noexcept
{
	releaseAll();
	cx_ = nullptr;
	rt_ = nullptr;
}

bool QuickJsHostBridge::sameValue(JSContext* cx, JSValueConst lhs, JSValueConst rhs) noexcept
{
	if (cx == nullptr) {
		return false;
	}
	if (JS_IsUndefined(lhs) && JS_IsUndefined(rhs)) return true;
	if (JS_IsNull(lhs) && JS_IsNull(rhs)) return true;
	if (JS_IsBool(lhs) && JS_IsBool(rhs)) {
		return JS_ToBool(cx, lhs) == JS_ToBool(cx, rhs);
	}
	if (JS_IsNumber(lhs) && JS_IsNumber(rhs)) {
		double a = 0.0;
		double b = 0.0;
		if (JS_ToFloat64(cx, &a, lhs) < 0 || JS_ToFloat64(cx, &b, rhs) < 0) {
			JSValue ex = JS_GetException(cx);
			JS_FreeValue(cx, ex);
			return false;
		}
		if (std::isnan(a) && std::isnan(b)) {
			return true;
		}
		if (a == 0.0 && b == 0.0) {
			// Distinguish +0 and -0 per ECMAScript SameValue.
			return std::signbit(a) == std::signbit(b);
		}
		return a == b;
	}
	if (JS_IsString(lhs) && JS_IsString(rhs)) {
		std::size_t lenA = 0;
		std::size_t lenB = 0;
		const char* strA = JS_ToCStringLen(cx, &lenA, lhs);
		const char* strB = JS_ToCStringLen(cx, &lenB, rhs);
		const bool equal = (strA != nullptr && strB != nullptr && lenA == lenB
							&& (lenA == 0 || std::memcmp(strA, strB, lenA) == 0));
		if (strA != nullptr) JS_FreeCString(cx, strA);
		if (strB != nullptr) JS_FreeCString(cx, strB);
		return equal;
	}
	return JS_VALUE_GET_TAG(lhs) == JS_VALUE_GET_TAG(rhs)
		&& JS_VALUE_GET_PTR(lhs) == JS_VALUE_GET_PTR(rhs);
}

bool QuickJsHostBridge::isHostRefCallback(void* userData, WASM::VMContext*, const void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return false;
	}
	auto* self = static_cast<QuickJsHostBridge*>(userData);
	return self->liveSlots_.find(ref) != self->liveSlots_.end();
}

void QuickJsHostBridge::retainCallback(void* userData, WASM::VMContext*, void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return;
	}
	auto* self = static_cast<QuickJsHostBridge*>(userData);
	if (self->liveSlots_.find(ref) != self->liveSlots_.end()) {
		self->retainSlot(static_cast<Slot*>(ref));
	}
}

void QuickJsHostBridge::releaseCallback(void* userData, WASM::VMContext*, void* ref) noexcept
{
	if (userData == nullptr || ref == nullptr) {
		return;
	}
	auto* self = static_cast<QuickJsHostBridge*>(userData);
	if (self->liveSlots_.find(ref) != self->liveSlots_.end()) {
		self->releaseSlot(static_cast<Slot*>(ref));
	}
}

bool QuickJsHostBridge::equalsCallback(void* userData, WASM::VMContext*,
									   const void* lhs, const void* rhs) noexcept
{
	if (lhs == rhs) {
		return true;
	}
	if (userData == nullptr || lhs == nullptr || rhs == nullptr) {
		return false;
	}
	auto* self = static_cast<QuickJsHostBridge*>(userData);
	if (self->liveSlots_.find(lhs) == self->liveSlots_.end()
		|| self->liveSlots_.find(rhs) == self->liveSlots_.end()) {
		return false;
	}
	return sameValue(self->cx_, static_cast<const Slot*>(lhs)->value,
					 static_cast<const Slot*>(rhs)->value);
}

void QuickJsHostBridge::instanceCreatedCallback(void* userData, WASM::VMContext* context) noexcept
{
	if (userData == nullptr || context == nullptr) {
		return;
	}
	auto* self = static_cast<QuickJsHostBridge*>(userData);
	try {
		self->instanceRoots_.try_emplace(context);
	} catch (...) {
	}
	if (context->hostData == nullptr && self->defaultHostData_ != nullptr) {
		context->hostData = self->defaultHostData_;
	}
}

void QuickJsHostBridge::instanceDestroyingCallback(void* userData, WASM::VMContext* context) noexcept
{
	if (userData == nullptr || context == nullptr) {
		return;
	}
	auto* self = static_cast<QuickJsHostBridge*>(userData);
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

} // namespace Mh::Scripting::Wasm
