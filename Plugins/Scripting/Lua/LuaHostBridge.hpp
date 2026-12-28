#ifndef MH_SCRIPTING_LUA_LUAHOSTBRIDGE_HPP
#define MH_SCRIPTING_LUA_LUAHOSTBRIDGE_HPP
/**
 * @file LuaHostBridge.hpp
 * @brief `WASM::HostBridge` backed by a Lua registry handle arena.
 */
#include <Scripting/Lua/LuaCompat.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmHostBridge.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Mh::Scripting::Lua {

/**
 * @brief Embedder-owned `WASM::HostBridge` bridging Lua values into Wasm `externref`.
 *
 * Uses stable `std::deque<Slot>` storage so handle pointers never invalidate across arena
 * growth, keeps an O(1) membership set for `isHostReference`, roots values via `luaL_ref`
 * in `LUA_REGISTRYINDEX`, compares values with `lua_rawequal`, and drops per-instance
 * roots cleanly in `instanceDestroying`.
 */
class MH_SCRIPTING_LUA_API LuaHostBridge {
public:
	/**
	 * @brief Creates a bridge bound to @p L (must outlive the bridge, or call @ref detachState()).
	 * @param L Owning Lua state.
	 */
	explicit LuaHostBridge(lua_State* L) noexcept;

	/** @brief Unrefs every live Lua handle owned by this bridge. */
	~LuaHostBridge();

	LuaHostBridge(const LuaHostBridge&) = delete;
	LuaHostBridge& operator=(const LuaHostBridge&) = delete;

	/**
	 * @brief Copies the Lua value at @p stackIndex into a rooted arena slot.
	 * @param stackIndex Valid Lua stack index to capture.
	 * @param ownerCtx Optional owning `VMContext*` whose destruction will auto-release this handle.
	 * @return Opaque `void*` handle suitable for Wasm `externref`.
	 */
	void* wrapStackValue(int stackIndex, WASM::VMContext* ownerCtx = nullptr);

	/**
	 * @brief Pushes the Lua value stored behind @p ref onto the Lua stack.
	 * @param ref Handle previously returned by @ref wrapStackValue().
	 * @return True if @p ref was live and its value was pushed; false otherwise.
	 */
	bool pushUnwrappedValue(const void* ref) const noexcept;

	/** @brief Optional `hostData` published into `VMContext::hostData` on `instanceCreated`. */
	void setDefaultHostData(void* hostData) noexcept { defaultHostData_ = hostData; }

	/** @brief Builds a `WASM::HostBridge` pointing to this instance. */
	WASM::HostBridge makeBridge() noexcept;

	/** @brief Number of currently live arena slots. */
	std::size_t liveHandleCount() const noexcept { return liveSlots_.size(); }

	/** @brief Releases all live handles immediately (idempotent; safe before `lua_close`). */
	void releaseAll() noexcept;

	/** @brief Returns the owning Lua state (null after @ref detachState()). */
	lua_State* state() const noexcept { return L_; }

	/** @brief Releases all handles and clears the stored `lua_State*`. */
	void detachState() noexcept;

private:
	struct Slot {
		int luaRef = LUA_NOREF;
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

	lua_State* L_ = nullptr;
	void* defaultHostData_ = nullptr;
	std::deque<Slot> slots_;
	std::vector<std::size_t> freeList_;
	std::unordered_set<const void*> liveSlots_;
	std::unordered_map<WASM::VMContext*, std::vector<Slot*>> instanceRoots_;
};

} // namespace Mh::Scripting::Lua

#endif // MH_SCRIPTING_LUA_LUAHOSTBRIDGE_HPP
