#ifndef MH_SCRIPTING_WASM_QUICKJSBRIDGE_HPP
#define MH_SCRIPTING_WASM_QUICKJSBRIDGE_HPP
/**
 * @file WasmQuickJsBridge.hpp
 * @brief Seam 1: `WASM::HostBridge` backed by a QuickJS handle arena with `SameValue` equality.
 */
#include <quickjs.h>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmHostBridge.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Mh::Scripting::Wasm {

/**
 * @brief Embedder-owned `WASM::HostBridge` bridging QuickJS `JSValue` handles into Wasm `externref`.
 *
 * Uses stable `std::deque<Slot>` storage so handle pointers never invalidate across arena growth,
 * keeps an O(1) membership set for `isHostReference`, enforces balanced `JS_DupValue`/`JS_FreeValue`
 * ownership via `retain`/`release`, implements JS `SameValue` semantics for `equals`, and releases
 * per-instance roots cleanly in `instanceDestroying` without re-entering Wasm.
 */
class MH_SCRIPTING_QUICKJS_API QuickJsHostBridge {
public:
	/**
	 * @brief Creates a bridge bound to @p cx (must outlive the bridge, or call @ref releaseAll()).
	 * @param cx Owning QuickJS context.
	 */
	explicit QuickJsHostBridge(JSContext* cx) noexcept;

	/** @brief Drops every live QuickJS handle owned by this bridge. */
	~QuickJsHostBridge();

	QuickJsHostBridge(const QuickJsHostBridge&) = delete;
	QuickJsHostBridge& operator=(const QuickJsHostBridge&) = delete;

	/**
	 * @brief Wraps @p value in a stable arena slot owning one engine-visible reference count.
	 * @param value Borrowed QuickJS value to duplicate and root.
	 * @param ownerCtx Optional owning `VMContext*` whose destruction will auto-release this handle.
	 * @return Opaque `void*` handle suitable for Wasm `externref`.
	 */
	void* wrapValue(JSValueConst value, WASM::VMContext* ownerCtx = nullptr);

	/**
	 * @brief Duplicates the QuickJS value stored behind @p ref (caller owns the returned `JSValue`).
	 * @param ref Handle previously returned by @ref wrapValue().
	 * @return Duplicated `JSValue`, or `JS_UNDEFINED` when @p ref is unknown or released.
	 */
	JSValue unwrapValue(const void* ref) const noexcept;

	/** @brief Optional `hostData` published into `VMContext::hostData` on `instanceCreated`. */
	void setDefaultHostData(void* hostData) noexcept { defaultHostData_ = hostData; }

	/** @brief Builds a `WASM::HostBridge` pointing to this instance. */
	WASM::HostBridge makeBridge() noexcept;

	/** @brief Number of currently live arena slots. */
	std::size_t liveHandleCount() const noexcept { return liveSlots_.size(); }

	/** @brief Releases all live handles immediately (idempotent; safe before `JS_FreeContext`). */
	void releaseAll() noexcept;

	/** @brief Returns the owning QuickJS context (null after @ref detachContext()). */
	JSContext* context() const noexcept { return cx_; }

	/** @brief Releases all handles and clears the stored `JSContext*`. */
	void detachContext() noexcept;

	/** @brief Implements JavaScript `SameValue` comparison (`NaN === NaN`, `+0 !== -0`). */
	static bool sameValue(JSContext* cx, JSValueConst lhs, JSValueConst rhs) noexcept;

private:
	struct Slot {
		JSValue value = JS_UNDEFINED;
		std::uint32_t refCount = 0;
		std::size_t index = 0;
		WASM::VMContext* ownerCtx = nullptr;
		bool live = false;
	};

	static bool isHostRefCallback(void* userData, WASM::VMContext* context, const void* ref) noexcept;
	static void retainCallback(void* userData, WASM::VMContext* context, void* ref) noexcept;
	static void releaseCallback(void* userData, WASM::VMContext* context, void* ref) noexcept;
	static bool equalsCallback(void* userData, WASM::VMContext* context,
							   const void* lhs, const void* rhs) noexcept;
	static void instanceCreatedCallback(void* userData, WASM::VMContext* context) noexcept;
	static void instanceDestroyingCallback(void* userData, WASM::VMContext* context) noexcept;

	void retainSlot(Slot* slot) noexcept;
	void releaseSlot(Slot* slot) noexcept;

	JSContext* cx_ = nullptr;
	JSRuntime* rt_ = nullptr;
	void* defaultHostData_ = nullptr;
	std::deque<Slot> slots_;
	std::vector<std::size_t> freeList_;
	std::unordered_set<const void*> liveSlots_;
	std::unordered_map<WASM::VMContext*, std::vector<Slot*>> instanceRoots_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_QUICKJSBRIDGE_HPP
