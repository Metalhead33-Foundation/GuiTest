#ifndef MH_SCRIPTING_WASM_CONTINUATIONBRIDGE_HPP
#define MH_SCRIPTING_WASM_CONTINUATIONBRIDGE_HPP
/**
 * @file WasmContinuationBridge.hpp
 * @brief Seam 2: `WASM::HostContinuationScheduler::Hooks` + `WASM::HostContinuation`
 *        bridged to QuickJS `Promise`s, wide `ContinuationValue` marshalling, and
 *        interleaved microtask pumping.
 */
#include <quickjs.h>
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/Wasm/WasmQuickJsBridge.hpp>
#include <WasmBase/WasmContinuation.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Mh::Scripting::Wasm {

/**
 * @brief Snapshot of one suspended continuation bridged to a QuickJS `Promise` capability.
 *
 * Borrowed `values`/`kinds` arrays passed to `HostContinuationScheduler::Hooks::onSuspendedEx`
 * are copied into @ref tagValues and @ref tagKinds immediately so no borrowed pointer escapes
 * the callback.
 */
struct SuspendedTask {
	void* continuation = nullptr;
	std::int32_t tagId = 0;
	std::vector<WASM::ContinuationValue> tagValues;
	std::vector<std::uint8_t> tagKinds;
	JSValue promise = JS_UNDEFINED;
	JSValue resolveFn = JS_UNDEFINED;
	JSValue rejectFn = JS_UNDEFINED;
	bool settled = false;
};

/**
 * @brief Embedder-owned bridge connecting `WASM::HostContinuationScheduler` to QuickJS `Promise`s.
 *
 * Installs both the wide (`onSuspendedEx`, `onCompletedEx`, `onRejected`) and legacy scalar
 * (`onSuspended`, `onCompleted`) hooks. Marshals `ContinuationValue` slots (`i32`, `i64` ↔ `BigInt`,
 * `f32`/`f64`, `externref`/`GcRef` via @ref QuickJsHostBridge, and `v128` ↔ 16-byte `Uint8Array`),
 * guards against double-resume of a continuation, and interleaves `scheduler.step()` with
 * `JS_ExecutePendingJob` on the owning thread.
 */
class MH_SCRIPTING_QUICKJS_API ContinuationPromiseBridge {
public:
	/**
	 * @brief Handler invoked when a continuation suspends; returns a QuickJS `Promise` (or `JS_UNDEFINED`
	 *        to create a manually settled deferred task accessible via @ref suspendedTasks()).
	 */
	using SuspensionHandler = std::function<JSValue(
		JSContext* cx,
		std::int32_t tagId,
		const std::vector<WASM::ContinuationValue>& values,
		const std::vector<std::uint8_t>& kinds)>;

	/**
	 * @brief Creates a continuation bridge bound to @p cx and an optional @p hostBridge.
	 * @param cx Owning QuickJS context (must outlive the bridge, or call @ref releaseAll()).
	 * @param hostBridge Optional non-owning bridge used for `ContinuationValueKind::Ref` slots.
	 */
	explicit ContinuationPromiseBridge(JSContext* cx, QuickJsHostBridge* hostBridge = nullptr) noexcept;

	/** @brief Frees all rooted QuickJS `Promise`/callback handles and clears the scheduler. */
	~ContinuationPromiseBridge();

	ContinuationPromiseBridge(const ContinuationPromiseBridge&) = delete;
	ContinuationPromiseBridge& operator=(const ContinuationPromiseBridge&) = delete;

	/** @brief Installs a callback invoked on every `onSuspended`/`onSuspendedEx` event. */
	void setSuspensionHandler(SuspensionHandler handler);

	/**
	 * @brief Submits a wide continuation resume and returns a QuickJS `Promise` representing
	 *        its eventual completion or rejection.
	 * @param continuation Continuation reference to submit.
	 * @param args Wide argument slots (may be empty).
	 * @param argKinds Optional type-kind array matching @p args.
	 * @param takeOwnership True to transfer one continuation reference to the scheduler.
	 * @return Owned QuickJS `Promise` `JSValue` (caller must `JS_FreeValue`), or `JS_EXCEPTION`.
	 */
	JSValue submitContinuation(void* continuation,
							   const std::vector<WASM::ContinuationValue>& args = {},
							   const std::vector<std::uint8_t>& argKinds = {},
							   bool takeOwnership = true);

	/**
	 * @brief Manually resolves a deferred suspended task by queuing a wide resume onto the scheduler.
	 * @param continuation Continuation handle previously recorded in @ref suspendedTasks().
	 * @param resumeArgs Wide resume payload slots.
	 * @param resumeKinds Matching kind array.
	 * @return True if accepted (false if unknown, already resumed, or rejected by scheduler).
	 */
	bool resumeSuspended(void* continuation,
						 const std::vector<WASM::ContinuationValue>& resumeArgs,
						 const std::vector<std::uint8_t>& resumeKinds);

	/**
	 * @brief Manually rejects a deferred suspended task by queuing `submitThrow` onto the scheduler.
	 * @param continuation Continuation handle previously recorded in @ref suspendedTasks().
	 * @param exception Borrowed exception payload passed to `submitThrow`.
	 * @return True if accepted.
	 */
	bool rejectSuspended(void* continuation, void* exception);

	/**
	 * @brief Interleaves `scheduler.step()` with QuickJS microtasks (`JS_ExecutePendingJob`).
	 * @param maxSteps Maximum combined scheduler steps + microtask jobs to execute.
	 * @return Total number of scheduler steps and microtask jobs executed.
	 * @throws std::logic_error if called from a thread other than the owning realm thread.
	 */
	std::size_t pump(std::size_t maxSteps = 64);

	/** @brief Provides access to the owned `WASM::HostContinuationScheduler`. */
	WASM::HostContinuationScheduler& scheduler() noexcept { return scheduler_; }
	/** @brief Provides read-only access to the owned `WASM::HostContinuationScheduler`. */
	const WASM::HostContinuationScheduler& scheduler() const noexcept { return scheduler_; }

	/** @brief Returns the currently tracked suspended tasks (read-only snapshot map). */
	const std::unordered_map<void*, SuspendedTask>& suspendedTasks() const noexcept { return suspended_; }

	/** @brief Releases all rooted JS values and clears queued continuations (idempotent). */
	void releaseAll() noexcept;

	/** @brief Converts one wide `ContinuationValue` slot to an owned QuickJS `JSValue`. */
	static JSValue continuationValueToJs(JSContext* cx,
										 const WASM::ContinuationValue& value,
										 WASM::ContinuationValueKind kind,
										 QuickJsHostBridge* hostBridge = nullptr);

	/** @brief Converts a QuickJS `JSValue` into one wide `ContinuationValue` slot. */
	static bool jsToContinuationValue(JSContext* cx,
									  JSValueConst jsVal,
									  WASM::ContinuationValueKind kind,
									  QuickJsHostBridge* hostBridge,
									  WASM::ContinuationValue& outValue);

	/** @brief Returns the owning thread ID recorded at construction. */
	std::thread::id ownerThread() const noexcept { return ownerThread_; }

private:
	struct PendingPromise {
		JSValue promise = JS_UNDEFINED;
		JSValue resolveFn = JS_UNDEFINED;
		JSValue rejectFn = JS_UNDEFINED;
	};

	struct PromiseAttachData {
		ContinuationPromiseBridge* bridge = nullptr;
		void* continuation = nullptr;
		bool isReject = false;
	};

	static void onSuspendedScalar(void* userData, void* continuation,
								  std::int32_t tagId, std::int32_t value) noexcept;
	static void onCompletedScalar(void* userData, std::int32_t status) noexcept;
	static void onSuspendedWide(void* userData, void* continuation,
								std::int32_t tagId, const WASM::ContinuationValue* values,
								std::uint32_t valueCount, const std::uint8_t* kinds) noexcept;
	static void onCompletedWide(void* userData, std::int32_t status,
								const WASM::ContinuationValue* results,
								std::uint32_t resultCount, const std::uint8_t* kinds) noexcept;
	static void onRejectedHook(void* userData, std::int32_t status, void* exception) noexcept;

	static JSValue onPromiseSettled(JSContext* cx, JSValueConst thisVal, int argc,
									JSValueConst* argv, int magic, JSValue* funcData);

	void handleSuspended(void* continuation, std::int32_t tagId,
						 std::vector<WASM::ContinuationValue> values,
						 std::vector<std::uint8_t> kinds);
	void settleActivePromise(std::int32_t status,
							 const WASM::ContinuationValue* results,
							 std::uint32_t resultCount,
							 const std::uint8_t* kinds,
							 bool rejected,
							 const char* errorText);
	void freeSuspendedTask(SuspendedTask& task) noexcept;
	void freePendingPromise(PendingPromise& p) noexcept;
	void attachPromiseCallbacks(void* continuation, JSValueConst promise);
	void assertOwnerThread() const;

	JSContext* cx_ = nullptr;
	QuickJsHostBridge* hostBridge_ = nullptr;
	std::thread::id ownerThread_;
	WASM::HostContinuationScheduler scheduler_;
	SuspensionHandler suspensionHandler_;
	std::unordered_map<void*, SuspendedTask> suspended_;
	std::unordered_set<void*> resumedOnce_;
	std::vector<PendingPromise> pendingPromises_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_CONTINUATIONBRIDGE_HPP
