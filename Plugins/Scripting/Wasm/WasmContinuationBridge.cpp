#include "WasmContinuationBridge.hpp"
#include <WasmBase/WasmTrap.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

namespace Mh::Scripting::Wasm {

namespace {

std::uint8_t defaultKindByte(WASM::ContinuationValueKind kind) noexcept
{
	return static_cast<std::uint8_t>(kind);
}

bool readSixteenBytes(JSContext* cx, JSValueConst val, std::uint8_t out[16]) noexcept
{
	std::size_t byteOffset = 0;
	std::size_t byteLength = 0;
	std::size_t bytesPerElem = 0;
	JSValue ab = JS_GetTypedArrayBuffer(cx, val, &byteOffset, &byteLength, &bytesPerElem);
	if (!JS_IsException(ab)) {
		std::size_t abSize = 0;
		std::uint8_t* ptr = JS_GetArrayBuffer(cx, &abSize, ab);
		const bool ok = ptr != nullptr && byteLength == 16u && byteOffset + 16u <= abSize;
		if (ok) {
			std::memcpy(out, ptr + byteOffset, 16u);
		}
		JS_FreeValue(cx, ab);
		return ok;
	}
	// Clear exception produced by JS_GetTypedArrayBuffer on a plain ArrayBuffer.
	JSValue exc = JS_GetException(cx);
	JS_FreeValue(cx, exc);

	std::size_t abSize = 0;
	std::uint8_t* ptr = JS_GetArrayBuffer(cx, &abSize, val);
	if (ptr != nullptr && abSize == 16u) {
		std::memcpy(out, ptr, 16u);
		return true;
	}
	return false;
}

} // namespace

ContinuationPromiseBridge::ContinuationPromiseBridge(JSContext* cx,
													 QuickJsHostBridge* hostBridge) noexcept
	: cx_(cx)
	, hostBridge_(hostBridge)
	, ownerThread_(std::this_thread::get_id())
{
	WASM::HostContinuationScheduler::Hooks hooks{};
	hooks.userData = this;
	hooks.onSuspended = &ContinuationPromiseBridge::onSuspendedScalar;
	hooks.onCompleted = &ContinuationPromiseBridge::onCompletedScalar;
	hooks.onSuspendedEx = &ContinuationPromiseBridge::onSuspendedWide;
	hooks.onCompletedEx = &ContinuationPromiseBridge::onCompletedWide;
	hooks.onRejected = &ContinuationPromiseBridge::onRejectedHook;
	scheduler_.hooks() = hooks;
}

ContinuationPromiseBridge::~ContinuationPromiseBridge()
{
	releaseAll();
}

void ContinuationPromiseBridge::setSuspensionHandler(SuspensionHandler handler)
{
	suspensionHandler_ = std::move(handler);
}

void ContinuationPromiseBridge::assertOwnerThread() const
{
	if (std::this_thread::get_id() != ownerThread_) {
		throw std::logic_error("ContinuationPromiseBridge::pump called from wrong thread");
	}
}

void ContinuationPromiseBridge::freeSuspendedTask(SuspendedTask& task) noexcept
{
	if (cx_ != nullptr) {
		if (!JS_IsUndefined(task.promise)) JS_FreeValue(cx_, task.promise);
		if (!JS_IsUndefined(task.resolveFn)) JS_FreeValue(cx_, task.resolveFn);
		if (!JS_IsUndefined(task.rejectFn)) JS_FreeValue(cx_, task.rejectFn);
	}
	task.promise = JS_UNDEFINED;
	task.resolveFn = JS_UNDEFINED;
	task.rejectFn = JS_UNDEFINED;
	if (task.continuation != nullptr) {
		WASM::continuationRefRelease(task.continuation);
		task.continuation = nullptr;
	}
}

void ContinuationPromiseBridge::freePendingPromise(PendingPromise& p) noexcept
{
	if (cx_ != nullptr) {
		if (!JS_IsUndefined(p.promise)) JS_FreeValue(cx_, p.promise);
		if (!JS_IsUndefined(p.resolveFn)) JS_FreeValue(cx_, p.resolveFn);
		if (!JS_IsUndefined(p.rejectFn)) JS_FreeValue(cx_, p.rejectFn);
	}
	p.promise = JS_UNDEFINED;
	p.resolveFn = JS_UNDEFINED;
	p.rejectFn = JS_UNDEFINED;
}

void ContinuationPromiseBridge::releaseAll() noexcept
{
	scheduler_.clear();
	for (auto& [key, task] : suspended_) {
		(void)key;
		freeSuspendedTask(task);
	}
	suspended_.clear();
	resumedOnce_.clear();
	for (auto& p : pendingPromises_) {
		freePendingPromise(p);
	}
	pendingPromises_.clear();
}

JSValue ContinuationPromiseBridge::continuationValueToJs(JSContext* cx,
														 const WASM::ContinuationValue& value,
														 WASM::ContinuationValueKind kind,
														 QuickJsHostBridge* hostBridge)
{
	switch (kind) {
		case WASM::ContinuationValueKind::I32: {
			std::int32_t v = 0;
			std::memcpy(&v, &value.words[0], sizeof(v));
			return JS_NewInt32(cx, v);
		}
		case WASM::ContinuationValueKind::I64: {
			std::int64_t v = 0;
			std::memcpy(&v, &value.words[0], sizeof(v));
			return JS_NewBigInt64(cx, v);
		}
		case WASM::ContinuationValueKind::F32: {
			float v = 0.0f;
			std::memcpy(&v, &value.words[0], sizeof(v));
			return JS_NewFloat64(cx, static_cast<double>(v));
		}
		case WASM::ContinuationValueKind::F64: {
			double v = 0.0;
			std::memcpy(&v, &value.words[0], sizeof(v));
			return JS_NewFloat64(cx, v);
		}
		case WASM::ContinuationValueKind::Ref: {
			void* ref = nullptr;
			std::memcpy(&ref, &value.words[0], sizeof(ref));
			if (ref == nullptr || hostBridge == nullptr) {
				return JS_NULL;
			}
			return hostBridge->unwrapValue(ref);
		}
		case WASM::ContinuationValueKind::V128: {
			std::uint8_t bytes[16] = {};
			std::memcpy(bytes, value.words, 16u);
			return JS_NewUint8ArrayCopy(cx, bytes, 16u);
		}
	}
	return JS_UNDEFINED;
}

bool ContinuationPromiseBridge::jsToContinuationValue(JSContext* cx,
													  JSValueConst jsVal,
													  WASM::ContinuationValueKind kind,
													  QuickJsHostBridge* hostBridge,
													  WASM::ContinuationValue& outValue)
{
	outValue = WASM::ContinuationValue{};
	switch (kind) {
		case WASM::ContinuationValueKind::I32: {
			std::int32_t v = 0;
			if (JS_ToInt32(cx, &v, jsVal) != 0) {
				return false;
			}
			std::memcpy(&outValue.words[0], &v, sizeof(v));
			return true;
		}
		case WASM::ContinuationValueKind::I64: {
			std::int64_t v = 0;
			if (JS_IsBigInt(jsVal)) {
				if (JS_ToBigInt64(cx, &v, jsVal) != 0) {
					return false;
				}
			} else if (JS_ToInt64(cx, &v, jsVal) != 0) {
				return false;
			}
			std::memcpy(&outValue.words[0], &v, sizeof(v));
			return true;
		}
		case WASM::ContinuationValueKind::F32: {
			double d = 0.0;
			if (JS_ToFloat64(cx, &d, jsVal) != 0) {
				return false;
			}
			const float f = static_cast<float>(d);
			std::memcpy(&outValue.words[0], &f, sizeof(f));
			return true;
		}
		case WASM::ContinuationValueKind::F64: {
			double d = 0.0;
			if (JS_ToFloat64(cx, &d, jsVal) != 0) {
				return false;
			}
			std::memcpy(&outValue.words[0], &d, sizeof(d));
			return true;
		}
		case WASM::ContinuationValueKind::Ref: {
			void* ref = nullptr;
			if (!JS_IsNull(jsVal) && !JS_IsUndefined(jsVal)) {
				if (hostBridge == nullptr) {
					return false;
				}
				ref = hostBridge->wrapValue(jsVal);
			}
			std::memcpy(&outValue.words[0], &ref, sizeof(ref));
			return true;
		}
		case WASM::ContinuationValueKind::V128: {
			std::uint8_t bytes[16] = {};
			if (!readSixteenBytes(cx, jsVal, bytes)) {
				return false;
			}
			std::memcpy(outValue.words, bytes, 16u);
			return true;
		}
	}
	return false;
}

JSValue ContinuationPromiseBridge::submitContinuation(void* continuation,
													  const std::vector<WASM::ContinuationValue>& args,
													  const std::vector<std::uint8_t>& argKinds,
													  bool takeOwnership)
{
	if (cx_ == nullptr) {
		return JS_EXCEPTION;
	}
	JSValue resolving[2] = { JS_UNDEFINED, JS_UNDEFINED };
	JSValue promise = JS_NewPromiseCapability(cx_, resolving);
	if (JS_IsException(promise)) {
		return promise;
	}

	const bool accepted = scheduler_.submitEx(
		continuation,
		args.empty() ? nullptr : args.data(),
		static_cast<std::uint32_t>(args.size()),
		argKinds.empty() ? nullptr : argKinds.data(),
		0u,
		0u,
		takeOwnership);

	if (!accepted) {
		JSValue err = JS_NewError(cx_);
		JS_SetPropertyStr(cx_, err, "message", JS_NewString(cx_, "Invalid continuation reference"));
		JSValue ret = JS_Call(cx_, resolving[1], JS_UNDEFINED, 1, &err);
		JS_FreeValue(cx_, ret);
		JS_FreeValue(cx_, err);
		JS_FreeValue(cx_, resolving[0]);
		JS_FreeValue(cx_, resolving[1]);
		return promise;
	}

	PendingPromise pending;
	pending.promise = JS_DupValue(cx_, promise);
	pending.resolveFn = resolving[0];
	pending.rejectFn = resolving[1];
	pendingPromises_.push_back(pending);
	return promise;
}

bool ContinuationPromiseBridge::resumeSuspended(void* continuation,
												const std::vector<WASM::ContinuationValue>& resumeArgs,
												const std::vector<std::uint8_t>& resumeKinds)
{
	auto it = suspended_.find(continuation);
	if (it == suspended_.end() || it->second.settled) {
		return false;
	}
	if (!resumedOnce_.insert(continuation).second) {
		return false;
	}
	SuspendedTask task = std::move(it->second);
	suspended_.erase(it);
	task.settled = true;

	void* contHandle = task.continuation;
	task.continuation = nullptr; // Ownership transferred to scheduler.submitEx on success.

	const bool accepted = scheduler_.submitEx(
		contHandle,
		resumeArgs.empty() ? nullptr : resumeArgs.data(),
		static_cast<std::uint32_t>(resumeArgs.size()),
		resumeKinds.empty() ? nullptr : resumeKinds.data(),
		0u,
		0u,
		true);

	if (!accepted && contHandle != nullptr) {
		WASM::continuationRefRelease(contHandle);
	}
	freeSuspendedTask(task);
	return accepted;
}

bool ContinuationPromiseBridge::rejectSuspended(void* continuation, void* exception)
{
	auto it = suspended_.find(continuation);
	if (it == suspended_.end() || it->second.settled) {
		return false;
	}
	if (!resumedOnce_.insert(continuation).second) {
		return false;
	}
	SuspendedTask task = std::move(it->second);
	suspended_.erase(it);
	task.settled = true;

	void* contHandle = task.continuation;
	task.continuation = nullptr;

	const bool accepted = scheduler_.submitThrow(contHandle, exception, true);
	if (!accepted && contHandle != nullptr) {
		WASM::continuationRefRelease(contHandle);
	}
	freeSuspendedTask(task);
	return accepted;
}

std::size_t ContinuationPromiseBridge::pump(std::size_t maxSteps)
{
	assertOwnerThread();
	if (cx_ == nullptr) {
		return 0;
	}
	JSRuntime* rt = JS_GetRuntime(cx_);
	std::size_t total = 0;

	while (total < maxSteps) {
		bool progressed = false;

		if (scheduler_.pending() > 0 && total < maxSteps) {
			if (scheduler_.step()) {
				++total;
				progressed = true;
			}
		}

		if (total < maxSteps) {
			JSContext* jobCtx = nullptr;
			const int jobStatus = JS_ExecutePendingJob(rt, &jobCtx);
			if (jobStatus > 0) {
				++total;
				progressed = true;
			} else if (jobStatus < 0 && jobCtx != nullptr) {
				JSValue exc = JS_GetException(jobCtx);
				JS_FreeValue(jobCtx, exc);
			}
		}

		if (!progressed) {
			break;
		}
	}
	return total;
}

JSValue ContinuationPromiseBridge::onPromiseSettled(JSContext* cx, JSValueConst /*thisVal*/,
													int argc, JSValueConst* argv,
													int magic, JSValue* funcData)
{
	std::int64_t selfPtr = 0;
	std::int64_t contPtr = 0;
	if (JS_ToBigInt64(cx, &selfPtr, funcData[0]) != 0
		|| JS_ToBigInt64(cx, &contPtr, funcData[1]) != 0) {
		return JS_UNDEFINED;
	}
	auto* self = reinterpret_cast<ContinuationPromiseBridge*>(static_cast<std::uintptr_t>(selfPtr));
	void* cont = reinterpret_cast<void*>(static_cast<std::uintptr_t>(contPtr));
	if (self == nullptr || cont == nullptr) {
		return JS_UNDEFINED;
	}

	if (magic != 0) {
		self->rejectSuspended(cont, nullptr);
		return JS_UNDEFINED;
	}

	std::vector<WASM::ContinuationValue> vals;
	std::vector<std::uint8_t> kinds;
	if (argc > 0 && !JS_IsUndefined(argv[0])) {
		WASM::ContinuationValue slot{};
		WASM::ContinuationValueKind kind = WASM::ContinuationValueKind::I32;
		if (JS_IsBigInt(argv[0])) {
			kind = WASM::ContinuationValueKind::I64;
		} else if (JS_IsObject(argv[0])) {
			std::uint8_t bytes[16] = {};
			if (readSixteenBytes(cx, argv[0], bytes)) {
				kind = WASM::ContinuationValueKind::V128;
			} else {
				kind = WASM::ContinuationValueKind::Ref;
			}
		} else if (JS_IsNumber(argv[0])) {
			double d = 0.0;
			if (JS_ToFloat64(cx, &d, argv[0]) == 0
				&& (d != static_cast<double>(static_cast<std::int32_t>(d)))) {
				kind = WASM::ContinuationValueKind::F64;
			}
		}
		if (jsToContinuationValue(cx, argv[0], kind, self->hostBridge_, slot)) {
			vals.push_back(slot);
			kinds.push_back(defaultKindByte(kind));
		}
	}
	self->resumeSuspended(cont, vals, kinds);
	return JS_UNDEFINED;
}

void ContinuationPromiseBridge::attachPromiseCallbacks(void* continuation, JSValueConst promise)
{
	JSValue thenFn = JS_GetPropertyStr(cx_, promise, "then");
	if (!JS_IsFunction(cx_, thenFn)) {
		JS_FreeValue(cx_, thenFn);
		return;
	}

	JSValue data[2] = {
		JS_NewBigInt64(cx_, static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(this))),
		JS_NewBigInt64(cx_, static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(continuation)))
	};
	JSValue onFulfilled = JS_NewCFunctionData(cx_, &ContinuationPromiseBridge::onPromiseSettled, 1, 0, 2, data);
	JSValue onRejected = JS_NewCFunctionData(cx_, &ContinuationPromiseBridge::onPromiseSettled, 1, 1, 2, data);
	JS_FreeValue(cx_, data[0]);
	JS_FreeValue(cx_, data[1]);

	JSValue args[2] = { onFulfilled, onRejected };
	JSValue chained = JS_Call(cx_, thenFn, promise, 2, args);
	JS_FreeValue(cx_, chained);
	JS_FreeValue(cx_, onFulfilled);
	JS_FreeValue(cx_, onRejected);
	JS_FreeValue(cx_, thenFn);
}

void ContinuationPromiseBridge::handleSuspended(void* continuation, std::int32_t tagId,
												std::vector<WASM::ContinuationValue> values,
												std::vector<std::uint8_t> kinds)
{
	if (cx_ == nullptr) {
		if (continuation != nullptr) {
			WASM::continuationRefRelease(continuation);
		}
		return;
	}

	SuspendedTask task;
	task.continuation = continuation;
	task.tagId = tagId;
	task.tagValues = std::move(values);
	task.tagKinds = std::move(kinds);

	if (suspensionHandler_) {
		JSValue maybePromise = suspensionHandler_(cx_, tagId, task.tagValues, task.tagKinds);
		if (JS_IsObject(maybePromise)) {
			task.promise = maybePromise;
			suspended_.insert_or_assign(continuation, std::move(task));
			attachPromiseCallbacks(continuation, maybePromise);
			return;
		}
		if (!JS_IsUndefined(maybePromise)) {
			JS_FreeValue(cx_, maybePromise);
		}
	}

	JSValue resolving[2] = { JS_UNDEFINED, JS_UNDEFINED };
	JSValue promise = JS_NewPromiseCapability(cx_, resolving);
	if (!JS_IsException(promise)) {
		task.promise = promise;
		task.resolveFn = resolving[0];
		task.rejectFn = resolving[1];
	}
	suspended_.insert_or_assign(continuation, std::move(task));
}

void ContinuationPromiseBridge::settleActivePromise(std::int32_t status,
													const WASM::ContinuationValue* results,
													std::uint32_t resultCount,
													const std::uint8_t* kinds,
													bool rejected,
													const char* errorText)
{
	if (cx_ == nullptr || pendingPromises_.empty()) {
		return;
	}
	PendingPromise pending = pendingPromises_.front();
	pendingPromises_.erase(pendingPromises_.begin());

	const bool isTrap = status != static_cast<std::int32_t>(WASM::ContinuationStatus::Completed);
	if (rejected || isTrap) {
		std::string msg = errorText ? errorText : "Wasm continuation trapped or rejected";
		if (const char* pendingMsg = WASM::pendingTrapMessage(); pendingMsg != nullptr && pendingMsg[0] != '\0') {
			msg = pendingMsg;
		}
		JSValue err = JS_NewError(cx_);
		JS_SetPropertyStr(cx_, err, "message", JS_NewString(cx_, msg.c_str()));
		JSValue ret = JS_Call(cx_, pending.rejectFn, JS_UNDEFINED, 1, &err);
		JS_FreeValue(cx_, ret);
		JS_FreeValue(cx_, err);
	} else {
		JSValue val = JS_UNDEFINED;
		if (resultCount == 1u && results != nullptr) {
			const auto k = (kinds != nullptr)
				? static_cast<WASM::ContinuationValueKind>(kinds[0])
				: WASM::ContinuationValueKind::I32;
			val = continuationValueToJs(cx_, results[0], k, hostBridge_);
		} else if (resultCount > 1u && results != nullptr) {
			val = JS_NewArray(cx_);
			for (std::uint32_t i = 0; i < resultCount; ++i) {
				const auto k = (kinds != nullptr)
					? static_cast<WASM::ContinuationValueKind>(kinds[i])
					: WASM::ContinuationValueKind::I32;
				JS_SetPropertyUint32(cx_, val, i, continuationValueToJs(cx_, results[i], k, hostBridge_));
			}
		}
		JSValue ret = JS_Call(cx_, pending.resolveFn, JS_UNDEFINED, 1, &val);
		JS_FreeValue(cx_, ret);
		JS_FreeValue(cx_, val);
	}
	freePendingPromise(pending);
}

void ContinuationPromiseBridge::onSuspendedScalar(void* userData, void* continuation,
												  std::int32_t tagId, std::int32_t value) noexcept
{
	auto* self = static_cast<ContinuationPromiseBridge*>(userData);
	if (self == nullptr) {
		return;
	}
	try {
		WASM::ContinuationValue slot{};
		std::memcpy(&slot.words[0], &value, sizeof(value));
		self->handleSuspended(continuation, tagId, { slot },
							  { defaultKindByte(WASM::ContinuationValueKind::I32) });
	} catch (...) {
		if (continuation != nullptr) {
			WASM::continuationRefRelease(continuation);
		}
	}
}

void ContinuationPromiseBridge::onCompletedScalar(void* userData, std::int32_t status) noexcept
{
	auto* self = static_cast<ContinuationPromiseBridge*>(userData);
	if (self == nullptr) {
		return;
	}
	try {
		self->settleActivePromise(status, nullptr, 0u, nullptr, false, nullptr);
	} catch (...) {
	}
}

void ContinuationPromiseBridge::onSuspendedWide(void* userData, void* continuation,
												std::int32_t tagId,
												const WASM::ContinuationValue* values,
												std::uint32_t valueCount,
												const std::uint8_t* kinds) noexcept
{
	auto* self = static_cast<ContinuationPromiseBridge*>(userData);
	if (self == nullptr) {
		return;
	}
	try {
		std::vector<WASM::ContinuationValue> copiedVals;
		std::vector<std::uint8_t> copiedKinds;
		if (values != nullptr && valueCount > 0u) {
			copiedVals.assign(values, values + valueCount);
			if (kinds != nullptr) {
				copiedKinds.assign(kinds, kinds + valueCount);
			} else {
				copiedKinds.assign(valueCount, defaultKindByte(WASM::ContinuationValueKind::I32));
			}
		}
		self->handleSuspended(continuation, tagId, std::move(copiedVals), std::move(copiedKinds));
	} catch (...) {
		if (continuation != nullptr) {
			WASM::continuationRefRelease(continuation);
		}
	}
}

void ContinuationPromiseBridge::onCompletedWide(void* userData, std::int32_t status,
												const WASM::ContinuationValue* results,
												std::uint32_t resultCount,
												const std::uint8_t* kinds) noexcept
{
	auto* self = static_cast<ContinuationPromiseBridge*>(userData);
	if (self == nullptr) {
		return;
	}
	try {
		self->settleActivePromise(status, results, resultCount, kinds, false, nullptr);
	} catch (...) {
	}
}

void ContinuationPromiseBridge::onRejectedHook(void* userData, std::int32_t status,
											   void* /*exception*/) noexcept
{
	auto* self = static_cast<ContinuationPromiseBridge*>(userData);
	if (self == nullptr) {
		return;
	}
	try {
		self->settleActivePromise(status, nullptr, 0u, nullptr, true, "Wasm continuation rejected");
	} catch (...) {
	}
}

} // namespace Mh::Scripting::Wasm
