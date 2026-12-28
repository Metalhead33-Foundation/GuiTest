#ifndef MH_SCRIPTING_PYTHON_PYTHONHOSTBRIDGE_HPP
#define MH_SCRIPTING_PYTHON_PYTHONHOSTBRIDGE_HPP
/**
 * @file PythonHostBridge.hpp
 * @brief `WASM::HostBridge` backed by a reference-counted CPython handle arena.
 */
#include <Scripting/Python/PythonCompat.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmHostBridge.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Mh::Scripting::Python {

/**
 * @brief Embedder-owned `WASM::HostBridge` bridging CPython `PyObject*` handles into Wasm `externref`.
 *
 * Uses stable `std::deque<Slot>` storage, balanced `Py_INCREF`/`Py_DECREF`,
 * `PyObject_RichCompareBool(..., Py_EQ)` equality with `PyErr_Clear()` on error,
 * and automatic per-instance root cleanup in `instanceDestroying`.
 */
class MH_SCRIPTING_PYTHON_API PythonHostBridge {
public:
	/** @brief Initializes the bridge (ensuring CPython is initialized). */
	PythonHostBridge();

	/** @brief Releases all live `PyObject*` references owned by this bridge. */
	~PythonHostBridge();

	PythonHostBridge(const PythonHostBridge&) = delete;
	PythonHostBridge& operator=(const PythonHostBridge&) = delete;

	/**
	 * @brief Roots @p value in a stable arena slot owning one Python reference.
	 * @param value Borrowed `PyObject*` to incref and root.
	 * @param ownerCtx Optional owning `VMContext*` whose destruction auto-releases this handle.
	 * @return Opaque `void*` handle suitable for Wasm `externref`.
	 */
	void* wrapValue(PyObject* value, WASM::VMContext* ownerCtx = nullptr);

	/**
	 * @brief Returns a new reference to the `PyObject*` behind @p ref (or `Py_None` if unknown).
	 */
	PyObject* unwrapValue(const void* ref) const noexcept;

	/** @brief Optional `hostData` published into `VMContext::hostData` on `instanceCreated`. */
	void setDefaultHostData(void* hostData) noexcept { defaultHostData_ = hostData; }

	/** @brief Builds a `WASM::HostBridge` pointing to this instance. */
	WASM::HostBridge makeBridge() noexcept;

	/** @brief Number of currently live arena slots. */
	std::size_t liveHandleCount() const noexcept { return liveSlots_.size(); }

	/** @brief Releases all live handles immediately (idempotent). */
	void releaseAll() noexcept;

private:
	struct Slot {
		PyObject* object = nullptr;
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

	void* defaultHostData_ = nullptr;
	std::deque<Slot> slots_;
	std::vector<std::size_t> freeList_;
	std::unordered_set<const void*> liveSlots_;
	std::unordered_map<WASM::VMContext*, std::vector<Slot*>> instanceRoots_;
};

} // namespace Mh::Scripting::Python

#endif // MH_SCRIPTING_PYTHON_PYTHONHOSTBRIDGE_HPP
