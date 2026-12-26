#ifndef MH_SCRIPTING_WASM_HOSTOBJECTREGISTRY_HPP
#define MH_SCRIPTING_WASM_HOSTOBJECTREGISTRY_HPP
/**
 * @file WasmHostObjectRegistry.hpp
 * @brief Seam 6: synthetic WasmGC host types/objects, opaque `i64` native handle table,
 *        Component Model `resourceDrops`, and call-safe queued `Elv::Util::Signal` dispatch.
 *
 * Strictly honors `EMBEDDING_SURFACE.md` `EN-8`/`EN-9`: host C++ objects stay on the host behind
 * generation-tagged `i64` handles; no `sizeof(T)` or raw C++ memory image is ever registered.
 */
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmComponentValue.hpp>
#include <WasmBase/WasmHostObject.hpp>
#include <WasmBase/WasmStore.hpp>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace Mh::Scripting::Wasm {

/**
 * @brief Generation-tagged `i64` table for opaque host C++ objects (`NativeTable`).
 *
 * Unlike `WASM::HostHandleTable` (which roots synthetic WasmGC objects), this table holds
 * arbitrary host objects behind `std::shared_ptr<void>` + `std::type_index` without exposing
 * C++ layout or `sizeof(T)` across the Wasm ABI.
 */
class MH_SCRIPTING_API NativeHandleTable {
public:
	/** @brief Creates an empty handle table. */
	NativeHandleTable() = default;
	/** @brief Releases all remaining object references. */
	~NativeHandleTable() = default;

	NativeHandleTable(const NativeHandleTable&) = delete;
	NativeHandleTable& operator=(const NativeHandleTable&) = delete;

	/**
	 * @brief Inserts @p object and returns a unique generation-tagged @ref WASM::HostHandle.
	 * @tparam T Concrete host type.
	 * @param object Shared pointer owning @p T.
	 * @return Non-null handle encoding `(generation << 32 | index)`.
	 */
	template <typename T>
	WASM::HostHandle acquire(std::shared_ptr<T> object)
	{
		return acquireErased(std::static_pointer_cast<void>(std::move(object)), typeid(T));
	}

	/**
	 * @brief Resolves @p handle with runtime type checking.
	 * @tparam T Expected concrete host type.
	 * @param handle Handle returned by @ref acquire().
	 * @return Shared pointer to @p T, or empty when stale, null, or type-mismatched.
	 */
	template <typename T>
	std::shared_ptr<T> resolve(WASM::HostHandle handle) const noexcept
	{
		void* ptr = resolveErased(handle, typeid(T), nullptr);
		if (ptr == nullptr) {
			return {};
		}
		std::shared_ptr<void> holder;
		resolveErased(handle, typeid(T), &holder);
		return std::static_pointer_cast<T>(holder);
	}

	/** @brief Releases @p handle and bumps its slot generation; returns false if already dead. */
	bool release(WASM::HostHandle handle) noexcept;
	/** @brief Number of currently live handles. */
	std::size_t liveCount() const noexcept;
	/** @brief Releases every live handle immediately. */
	void clear() noexcept;

private:
	struct Slot {
		std::shared_ptr<void> object;
		std::type_index type = typeid(void);
		std::uint32_t generation = 1u;
		bool live = false;
	};

	WASM::HostHandle acquireErased(std::shared_ptr<void> object, std::type_index type);
	void* resolveErased(WASM::HostHandle handle, std::type_index type,
						std::shared_ptr<void>* out) const noexcept;

	mutable std::mutex mutex_;
	std::deque<Slot> slots_;
	std::vector<std::uint32_t> free_;
	std::size_t live_ = 0;
};

/**
 * @brief Combined registry managing synthetic WasmGC types/handles, opaque C++ handles,
 *        Component Model `resourceDrops`, and call-safe queued `Elv::Util::Signal` dispatch.
 */
class MH_SCRIPTING_API HostObjectRegistry {
public:
	/**
	 * @brief Binds this registry to @p store for synthetic WasmGC types and handles.
	 * @param store Runtime `WASM::Store` outliving this registry.
	 */
	explicit HostObjectRegistry(WASM::Store& store) noexcept;
	/** @brief Disconnects all signal subscriptions and clears pending queues. */
	~HostObjectRegistry();

	HostObjectRegistry(const HostObjectRegistry&) = delete;
	HostObjectRegistry& operator=(const HostObjectRegistry&) = delete;

	/** @brief Interns a synthetic WasmGC type into the bound store. */
	WASM::HostType internType(const WASM::HostTypeDefinition& definition);
	/** @brief Allocates and roots a synthetic struct object, returning its `HostHandle`. */
	WASM::HostHandle createStructHandle(const WASM::HostType& type);
	/** @brief Allocates and roots a synthetic array object, returning its `HostHandle`. */
	WASM::HostHandle createArrayHandle(const WASM::HostType& type, std::uint32_t length);

	/** @brief Accesses the underlying synthetic `WASM::HostHandleTable`. */
	WASM::HostHandleTable& syntheticHandles() noexcept { return gcHandles_; }
	/** @brief Accesses the opaque C++ `NativeHandleTable`. */
	NativeHandleTable& nativeHandles() noexcept { return nativeHandles_; }

	/**
	 * @brief Registers a Component Model resource drop callback inside @p bag.
	 * @param bag Component instance export bag receiving the `resourceDrops` entry.
	 * @param typeId Resource type ID key.
	 * @param onDrop Drop callback invoked when a guest releases a handle of @p typeId.
	 */
	static void registerResourceDrop(WASM::ComponentInstanceValue& bag,
									 std::uint32_t typeId,
									 std::function<void(std::uint32_t)> onDrop);

	/**
	 * @brief Subscribes to an `Elv::Util::Signal` using call-safe queued dispatch (`SO19`).
	 *
	 * Emitted arguments are captured and queued rather than re-entering Wasm directly inside
	 * the signal emitter; invoke @ref pumpSignalQueue() on the host frame to drain them.
	 *
	 * @tparam Handler Callable matching `(Args...)`.
	 * @tparam Args Signal argument types.
	 * @param signal Source signal to observe.
	 * @param handler Callback executed when @ref pumpSignalQueue() runs.
	 * @return Subscription ID accepted by @ref unsubscribe().
	 */
	template <typename Handler, typename... Args>
	std::uint64_t subscribeSignal(Elv::Util::Signal<Args...>& signal, Handler handler)
	{
		const std::uint64_t id = nextSubscriptionId_++;
		auto conn = signal.connect([this, id, fn = std::move(handler)](Args... args) mutable {
			enqueueDispatch([this, id, fn, tup = std::make_tuple(std::move(args)...)]() mutable {
				if (isSubscribed(id)) {
					std::apply(fn, std::move(tup));
				}
			});
		});
		std::lock_guard<std::mutex> lock(mutex_);
		subscriptions_.emplace(id, [c = std::move(conn)]() mutable { c.disconnect(); });
		return id;
	}

	/** @brief Cancels a signal subscription registered via @ref subscribeSignal(). */
	bool unsubscribe(std::uint64_t subscriptionId) noexcept;
	/** @brief Disconnects all active signal subscriptions and drops queued dispatches. */
	void clearSubscriptions() noexcept;
	/** @brief Executes all queued signal dispatches in FIFO order; returns count drained. */
	std::size_t pumpSignalQueue();
	/** @brief Number of queued signal events waiting for @ref pumpSignalQueue(). */
	std::size_t pendingSignalCount() const noexcept;

private:
	void enqueueDispatch(std::function<void()> task);
	bool isSubscribed(std::uint64_t id) const noexcept;

	WASM::Store& store_;
	WASM::HostHandleTable gcHandles_;
	NativeHandleTable nativeHandles_;

	mutable std::mutex mutex_;
	std::uint64_t nextSubscriptionId_ = 1u;
	std::unordered_map<std::uint64_t, std::function<void()>> subscriptions_;
	std::deque<std::function<void()>> dispatchQueue_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_HOSTOBJECTREGISTRY_HPP
