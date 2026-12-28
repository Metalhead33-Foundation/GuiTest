#ifndef MH_SCRIPTING_RUBY_RUBYHOSTBRIDGE_HPP
#define MH_SCRIPTING_RUBY_RUBYHOSTBRIDGE_HPP
/**
 * @file RubyHostBridge.hpp
 * @brief `WASM::HostBridge` backed by a GC-rooted CRuby handle arena.
 */
#include <Scripting/Ruby/RubyCompat.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmHostBridge.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Mh::Scripting::Ruby {

/**
 * @brief Embedder-owned `WASM::HostBridge` bridging CRuby `VALUE` handles into Wasm `externref`.
 *
 * Roots every live handle inside a single GC-registered Ruby `Array` (`rootArray_`),
 * keeps stable `std::deque<Slot>` pointers for `isHostReference`, compares values with
 * `protectedEqual()` (`rb_equal`), and drops per-instance roots in `instanceDestroying`.
 */
class MH_SCRIPTING_RUBY_API RubyHostBridge {
public:
	/** @brief Initializes the GC-rooted backing array (initializing CRuby if needed). */
	RubyHostBridge();

	/** @brief Drops all live handles and unregisters the backing array from CRuby GC. */
	~RubyHostBridge();

	RubyHostBridge(const RubyHostBridge&) = delete;
	RubyHostBridge& operator=(const RubyHostBridge&) = delete;

	/**
	 * @brief Roots @p value inside a stable arena slot owning one reference count.
	 * @param value Ruby `VALUE` to root.
	 * @param ownerCtx Optional owning `VMContext*` whose destruction auto-releases this handle.
	 * @return Opaque `void*` handle suitable for Wasm `externref`.
	 */
	void* wrapValue(VALUE value, WASM::VMContext* ownerCtx = nullptr);

	/**
	 * @brief Returns the Ruby `VALUE` stored behind @p ref (or `Qnil` if unknown/released).
	 */
	VALUE unwrapValue(const void* ref) const noexcept;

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

	VALUE rootArray_ = Qnil;
	void* defaultHostData_ = nullptr;
	std::deque<Slot> slots_;
	std::vector<std::size_t> freeList_;
	std::unordered_set<const void*> liveSlots_;
	std::unordered_map<WASM::VMContext*, std::vector<Slot*>> instanceRoots_;
};

} // namespace Mh::Scripting::Ruby

#endif // MH_SCRIPTING_RUBY_RUBYHOSTBRIDGE_HPP
