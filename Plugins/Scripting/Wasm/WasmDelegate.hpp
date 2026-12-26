#ifndef MH_SCRIPTING_WASM_WASMDELEGATE_HPP
#define MH_SCRIPTING_WASM_WASMDELEGATE_HPP
/**
 * @file WasmDelegate.hpp
 * @brief Backend-neutral WasmJIT delegation bridge paralleling `QuickJS/JsDelegate.hpp`.
 *
 * Lets a C++ host class delegate virtual method calls to an instantiated WebAssembly
 * core module (`WASM::ModuleInstance`) or Component Model instance
 * (`WASM::ComponentInstanceHandle`), with optional export name prefixing, an optional
 * opaque `self` handle argument for hosting multiple delegate instances inside a single
 * Wasm module, bounds-checked linear-memory UTF-8/byte helpers, and optional guest
 * allocator/destructor hooks.
 *
 * A missing export is not an error: `callValues()` reports `found = false` and returns
 * `false` (and `tryCall()` returns `std::nullopt`), allowing the C++ adapter to fall
 * back to a safe default. Guest traps propagate as `WASM::Trap` at the host boundary
 * so adapters (such as `WasmItemModel.hpp`) can contain them cleanly.
 *
 * @section wasm_delegate_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Export lookup and ABI-safe invocation | `WASM::ModuleCallCache` / `WASM::ComponentCallCache` | Custom export map or raw `fnPtr` casting |
 * | Bounds-checked linear-memory reads/writes | `WASM::LinearMemory` / `WASM::wasm_memory_size` | Unchecked pointer dereferencing |
 * | Value cells and trap propagation | `WASM::Value` / `WASM::Trap` / `WASM::checkTrap` | Parallel variant or custom error codes |
 * | RAII guest scratch buffer release | `Elv::Util::ScopeGuard` | Manual cleanup across throw paths |
 *
 * This header is separate from `QuickJS/JsDelegate.hpp` because Wasm modules expose
 * flat linear memory and typed function exports rather than garbage-collected objects;
 * it stays strictly inside `Plugins/Scripting/Wasm/` with zero `Lotte` dependency.
 */
#include <Elvavena/Util/Core/ElvScopeGuard.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmCallCache.hpp>
#include <WasmBase/WasmComponentInstance.hpp>
#include <WasmBase/WasmModuleInstance.hpp>
#include <WasmBase/WasmTrap.hpp>
#include <WasmBase/WasmValue.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace Mh::Scripting::Wasm {

/**
 * @brief Packed `(ptr, len)` slice referencing bytes inside guest linear memory.
 *
 * Useful for Wasm data models returning UTF-8 strings from `i64`-returning exports
 * (such as `data(row, col, role) -> i64`) without requiring a multi-value ABI or
 * exposing C++ object layouts across the boundary.
 */
struct DelegateSlice {
	std::uint32_t ptr = 0; //!< Byte offset in guest linear memory.
	std::uint32_t len = 0; //!< Byte length in guest linear memory.

	/**
	 * @brief Packs a 32-bit pointer and 32-bit length into one `uint64_t`.
	 * @param ptr Byte offset in guest linear memory (low 32 bits).
	 * @param len Byte length in guest linear memory (high 32 bits).
	 * @return Packed 64-bit slice representation.
	 */
	static constexpr std::uint64_t pack(std::uint32_t ptr, std::uint32_t len) noexcept
	{
		return (static_cast<std::uint64_t>(len) << 32) | static_cast<std::uint64_t>(ptr);
	}

	/**
	 * @brief Unpacks a 64-bit slice value produced by @ref pack().
	 * @param packed Packed `(len << 32) | ptr` value.
	 * @return Unpacked pointer and length pair.
	 */
	static constexpr DelegateSlice unpack(std::uint64_t packed) noexcept
	{
		return DelegateSlice{
			static_cast<std::uint32_t>(packed & 0xFFFFFFFFu),
			static_cast<std::uint32_t>(packed >> 32)
		};
	}
};

/**
 * @brief Optional opaque guest instance handle prepended as argument 0.
 *
 * When set to `std::int32_t` or `std::int64_t`, one `WASM::ModuleInstance` can host
 * multiple independent delegate instances (for example, multiple list/table models)
 * sharing the same compiled Wasm exports.
 */
using DelegateSelfHandle = std::variant<std::monostate, std::int32_t, std::int64_t>;

/**
 * @brief Configuration controlling export resolution, `self` binding, memory, and hooks.
 */
struct DelegateOptions {
	/** @brief Optional prefix prepended to every method/global name (e.g. `"model_"`). */
	std::string prefix;
	/** @brief Optional guest instance handle passed as argument 0 to delegated methods. */
	DelegateSelfHandle selfHandle{};
	/** @brief Exported linear-memory name; falls back to memory 0 when absent or empty. */
	std::string memoryExportName = "memory";
	/** @brief Optional guest allocator export (`(i32 size) -> i32 ptr`, or `(self, i32) -> i32`). */
	std::string allocMethod;
	/** @brief Optional guest deallocator export (`(i32 ptr, i32 size)` or `(i32 ptr)`, with optional `self`). */
	std::string freeMethod;
	/** @brief Optional guest destructor export invoked during @ref Delegate::release(). */
	std::string disposeMethod;
	/** @brief When true, @ref Delegate::release() invokes @ref disposeMethod if exported. */
	bool invokeDisposeOnRelease = true;
};

namespace Detail {

/**
 * @brief Converts a supported host scalar or pointer into a `WASM::Value`.
 * @tparam T Host argument type.
 * @param value Value to convert.
 * @return Corresponding core `WASM::Value`.
 */
template <typename T>
WASM::Value toWasmValue(T value) noexcept
{
	using Decayed = std::decay_t<T>;
	WASM::Value out{};
	if constexpr (std::is_same_v<Decayed, WASM::Value>) {
		return value;
	} else if constexpr (std::is_same_v<Decayed, float>) {
		out.kind = WASM::ValueTypeCode::F32;
		out.f32 = value;
	} else if constexpr (std::is_same_v<Decayed, double>) {
		out.kind = WASM::ValueTypeCode::F64;
		out.f64 = value;
	} else if constexpr (std::is_same_v<Decayed, bool>) {
		out.kind = WASM::ValueTypeCode::I32;
		out.i32 = value ? 1 : 0;
	} else if constexpr (std::is_pointer_v<Decayed>) {
		out.kind = WASM::ValueTypeCode::ExternRef;
		out.ref = const_cast<void*>(static_cast<const void*>(value));
	} else if constexpr (std::is_enum_v<Decayed>) {
		if constexpr (sizeof(Decayed) > 4) {
			out.kind = WASM::ValueTypeCode::I64;
			out.i64 = static_cast<std::int64_t>(value);
		} else {
			out.kind = WASM::ValueTypeCode::I32;
			out.i32 = static_cast<std::int32_t>(value);
		}
	} else if constexpr (std::is_integral_v<Decayed> && sizeof(Decayed) > 4) {
		out.kind = WASM::ValueTypeCode::I64;
		out.i64 = static_cast<std::int64_t>(value);
	} else {
		static_assert(std::is_integral_v<Decayed>, "Unsupported Wasm delegate argument type");
		out.kind = WASM::ValueTypeCode::I32;
		out.i32 = static_cast<std::int32_t>(value);
	}
	return out;
}

/**
 * @brief Reads a core `WASM::Value` as the requested host scalar or pointer type.
 * @tparam T Desired host return type.
 * @param value Value cell returned by the Wasm call cache.
 * @return Converted host value.
 */
template <typename T>
T fromWasmValue(const WASM::Value& value) noexcept
{
	using Decayed = std::decay_t<T>;
	if constexpr (std::is_same_v<Decayed, WASM::Value>) {
		return value;
	} else if constexpr (std::is_same_v<Decayed, float>) {
		return value.f32;
	} else if constexpr (std::is_same_v<Decayed, double>) {
		return value.f64;
	} else if constexpr (std::is_same_v<Decayed, bool>) {
		return value.i32 != 0;
	} else if constexpr (std::is_pointer_v<Decayed>) {
		return static_cast<Decayed>(value.ref);
	} else if constexpr (std::is_enum_v<Decayed>) {
		if constexpr (sizeof(Decayed) > 4) {
			return static_cast<Decayed>(value.i64);
		} else {
			return static_cast<Decayed>(value.i32);
		}
	} else if constexpr (std::is_integral_v<Decayed> && sizeof(Decayed) > 4) {
		return static_cast<Decayed>(value.i64);
	} else {
		static_assert(std::is_integral_v<Decayed>, "Unsupported Wasm delegate return type");
		return static_cast<Decayed>(value.i32);
	}
}

} // namespace Detail

/**
 * @brief Non-owning delegation bridge over an instantiated core `WASM::ModuleInstance`.
 *
 * Holds a `WASM::ModuleCallCache` for fast name-indexed dispatch and enforces explicit,
 * idempotent teardown via @ref release(). Always call @ref release() (or destroy the
 * delegate) before unloading or destroying the borrowed `WASM::ModuleInstance`.
 */
class MH_SCRIPTING_API Delegate {
public:
	/** @brief Constructs an unbound (dead) delegate. */
	Delegate() noexcept = default;

	/**
	 * @brief Binds to an instantiated core Wasm module.
	 * @param instance Borrowed module instance; must outlive this delegate unless @ref release() runs first.
	 * @param options Prefix, optional `self` handle, memory name, and optional allocator/dispose hooks.
	 */
	explicit Delegate(WASM::ModuleInstance& instance, DelegateOptions options = {});

	/** @brief Releases the call cache (and runs the optional dispose export). */
	~Delegate() noexcept;

	Delegate(const Delegate&) = delete;
	Delegate& operator=(const Delegate&) = delete;

	/** @brief Transfers ownership of the delegate binding. */
	Delegate(Delegate&& other) noexcept;
	/** @brief Releases any current binding and transfers ownership from @p other. */
	Delegate& operator=(Delegate&& other) noexcept;

	/**
	 * @brief Detaches from the module instance (idempotent, trap-safe).
	 *
	 * When `options().invokeDisposeOnRelease` is true and `options().disposeMethod` is
	 * exported, invokes it once before tearing down the cached call table, swallowing any
	 * guest trap or exception.
	 */
	void release() noexcept;

	/** @brief True while bound to a live module instance. */
	bool alive() const noexcept { return instance_ != nullptr && cache_ != nullptr; }

	/** @brief Returns the borrowed module instance, or null after @ref release(). */
	WASM::ModuleInstance* instance() const noexcept { return instance_; }

	/** @brief Returns the configuration options supplied at construction. */
	const DelegateOptions& options() const noexcept { return options_; }

	/**
	 * @brief Resolves a logical method/global name to its full module export name.
	 * @param methodName Unprefixed logical name.
	 * @return `options().prefix + methodName`.
	 */
	std::string resolveExportName(std::string_view methodName) const;

	/**
	 * @brief Tests whether @p methodName resolves to an exported function accepting `self` (if set).
	 * @param methodName Logical method name (without prefix).
	 * @return True when bound and the matching export exists with enough parameters for `self`.
	 */
	bool hasMethod(std::string_view methodName) const noexcept;

	/**
	 * @brief Returns the number of guest-visible parameters excluding an implicit `self` handle.
	 * @param methodName Logical method name (without prefix).
	 * @return Parameter count excluding `self`, or `std::nullopt` when absent or incompatible.
	 */
	std::optional<std::size_t> methodParamCount(std::string_view methodName) const noexcept;

	/**
	 * @brief Invokes a delegated export with dynamic `WASM::Value` arguments.
	 *
	 * Missing exports are not errors: @p found is set to `false` and the function returns
	 * `false`. When the export exists and traps, `WASM::Trap` is thrown.
	 *
	 * @param methodName Logical method name (without prefix).
	 * @param args Positional arguments excluding `selfHandle` (which is prepended automatically).
	 * @param results Optional output vector filled with 0, 1, or multi-value results.
	 * @param found Optional flag set to true when the export existed.
	 * @return True when the export was found and invoked without trapping.
	 * @throws std::runtime_error On parameter count mismatch.
	 * @throws WASM::Trap When guest execution traps.
	 */
	bool callValues(std::string_view methodName,
					std::span<const WASM::Value> args,
					std::vector<WASM::Value>* results = nullptr,
					bool* found = nullptr) const;

	/**
	 * @brief Calls a single-result export with typed arguments.
	 * @tparam Ret Expected scalar/pointer/`WASM::Value` return type.
	 * @tparam Args Argument types convertible via `Detail::toWasmValue`.
	 * @param methodName Logical method name (without prefix).
	 * @param args Positional arguments excluding `selfHandle`.
	 * @return Result value, or `std::nullopt` if dead or export is absent.
	 * @throws std::runtime_error On parameter or return count mismatch.
	 * @throws WASM::Trap When guest execution traps.
	 */
	template <typename Ret, typename... Args>
	std::optional<Ret> tryCall(std::string_view methodName, Args&&... args) const
	{
		if (!alive()) {
			return std::nullopt;
		}
		std::vector<WASM::Value> packedArgs;
		packedArgs.reserve(sizeof...(Args));
		(packedArgs.push_back(Detail::toWasmValue(args)), ...);
		std::vector<WASM::Value> results;
		bool found = false;
		if (!callValues(methodName, packedArgs, &results, &found) || !found) {
			return std::nullopt;
		}
		if (results.size() != 1u) {
			throw std::runtime_error("wasm delegate: export '" + resolveExportName(methodName)
				+ "' did not return a single value");
		}
		return Detail::fromWasmValue<Ret>(results.front());
	}

	/**
	 * @brief Calls a void (or ignored-result) export with typed arguments.
	 * @tparam Args Argument types convertible via `Detail::toWasmValue`.
	 * @param methodName Logical method name (without prefix).
	 * @param args Positional arguments excluding `selfHandle`.
	 * @return True if the export existed and ran; false if dead or absent.
	 * @throws std::runtime_error On parameter count mismatch.
	 * @throws WASM::Trap When guest execution traps.
	 */
	template <typename... Args>
	bool tryCallVoid(std::string_view methodName, Args&&... args) const
	{
		if (!alive()) {
			return false;
		}
		std::vector<WASM::Value> packedArgs;
		packedArgs.reserve(sizeof...(Args));
		(packedArgs.push_back(Detail::toWasmValue(args)), ...);
		bool found = false;
		return callValues(methodName, packedArgs, nullptr, &found) && found;
	}

	/**
	 * @brief Calls a single-result export or returns @p fallback when absent/unbound.
	 * @tparam Ret Expected return type.
	 * @tparam Args Argument types convertible via `Detail::toWasmValue`.
	 * @param methodName Logical method name (without prefix).
	 * @param fallback Value returned when dead or export is absent.
	 * @param args Positional arguments excluding `selfHandle`.
	 * @return Export result or @p fallback.
	 */
	template <typename Ret, typename... Args>
	Ret callOr(std::string_view methodName, Ret fallback, Args&&... args) const
	{
		if (auto result = tryCall<Ret>(methodName, std::forward<Args>(args)...)) {
			return *result;
		}
		return fallback;
	}

	/**
	 * @brief Reads an exported global by logical name (parallels `JS::Delegate::get`).
	 * @param name Logical global name (without prefix).
	 * @param out Receives the global's current value cell on success.
	 * @return True when bound and the global export exists.
	 */
	bool readGlobal(std::string_view name, WASM::Value& out) const noexcept;

	/**
	 * @brief Writes a mutable exported global by logical name (parallels `JS::Delegate::set`).
	 * @param name Logical global name (without prefix).
	 * @param value Value to store.
	 * @return True when bound, the global exists, and it is declared `(mut ...)`.
	 */
	bool writeGlobal(std::string_view name, const WASM::Value& value) const noexcept;

	/**
	 * @brief Returns the configured guest linear memory (or memory 0 fallback), or null.
	 * @return Borrowed `WASM::LinearMemory*`, or null when unbound or no memory exists.
	 */
	WASM::LinearMemory* memory() const noexcept;

	/**
	 * @brief Copies a bounds-checked byte range from guest linear memory.
	 * @param ptr Start byte offset in guest memory.
	 * @param len Number of bytes to read.
	 * @return Copied byte vector, or `std::nullopt` if memory is absent or out of bounds.
	 */
	std::optional<std::vector<std::byte>> readBytes(std::uint32_t ptr, std::uint32_t len) const;

	/**
	 * @brief Reads a bounds-checked UTF-8 string from guest linear memory.
	 * @param ptr Start byte offset in guest memory.
	 * @param len Number of bytes to read.
	 * @return Copied UTF-8 string, or `std::nullopt` if memory is absent or out of bounds.
	 */
	std::optional<std::string> readUtf8(std::uint32_t ptr, std::uint32_t len) const;

	/**
	 * @brief Reads a UTF-8 string from a packed `DelegateSlice` (`(len << 32) | ptr`).
	 * @param packedSlice Packed slice value; `0` represents "no string / nullopt".
	 * @return Copied UTF-8 string, or `std::nullopt` when zero or out of bounds.
	 */
	std::optional<std::string> readPackedUtf8(std::uint64_t packedSlice) const;

	/**
	 * @brief Copies bytes into guest linear memory after overflow-free bounds checking.
	 * @param ptr Destination byte offset in guest memory.
	 * @param data Source bytes to write.
	 * @return True on success; false when memory is absent or the range does not fit.
	 */
	bool writeBytes(std::uint32_t ptr, std::span<const std::byte> data) const noexcept;

	/**
	 * @brief Copies UTF-8 text into a guest buffer of size @p capacity.
	 * @param ptr Destination byte offset in guest memory.
	 * @param capacity Maximum bytes available at @p ptr.
	 * @param text Source UTF-8 text.
	 * @param writtenOut Optional out-parameter receiving byte count written.
	 * @return True on success; false when memory is absent or @p text exceeds @p capacity or bounds.
	 */
	bool writeUtf8(std::uint32_t ptr,
				   std::uint32_t capacity,
				   std::string_view text,
				   std::uint32_t* writtenOut = nullptr) const noexcept;

	/**
	 * @brief Allocates @p size bytes in guest linear memory via `options().allocMethod`.
	 * @param size Requested allocation size in bytes.
	 * @return Guest pointer offset, or `std::nullopt` if allocator is absent or returned null.
	 */
	std::optional<std::uint32_t> allocGuestBuffer(std::uint32_t size) const;

	/**
	 * @brief Releases a guest buffer previously returned by @ref allocGuestBuffer().
	 * @param ptr Guest pointer offset.
	 * @param size Allocation size in bytes (passed to 2-arg `free(ptr, size)` exports).
	 */
	void freeGuestBuffer(std::uint32_t ptr, std::uint32_t size) const noexcept;

	/**
	 * @brief Allocates a temporary guest buffer containing @p text, invokes @p fn(ptr, len), and frees it.
	 * @tparam Fn Callable taking `(std::uint32_t ptr, std::uint32_t len)`.
	 * @param text UTF-8 string to stage in guest memory.
	 * @param fn Callback executed while the temporary buffer is valid.
	 * @return True if staging succeeded and @p fn ran; false if allocation or copy failed.
	 */
	template <typename Fn>
	bool withGuestUtf8(std::string_view text, Fn&& fn) const
	{
		if (!alive() || options_.allocMethod.empty()) {
			return false;
		}
		if (text.size() > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
			return false;
		}
		const std::uint32_t len = static_cast<std::uint32_t>(text.size());
		if (len == 0u) {
			fn(std::uint32_t{ 0 }, std::uint32_t{ 0 });
			return true;
		}
		const auto ptr = allocGuestBuffer(len);
		if (!ptr.has_value()) {
			return false;
		}
		const auto guard = Elv::Util::ScopeGuard(
			[this, p = *ptr, len]() noexcept { freeGuestBuffer(p, len); },
			Elv::Util::ScopeExitMode::Always);
		(void)guard;
		if (!writeUtf8(*ptr, len, text)) {
			return false;
		}
		fn(*ptr, len);
		return true;
	}

private:
	std::size_t selfArgCount() const noexcept;
	bool invokeRawExport(std::string_view rawExportName,
						 std::span<const WASM::Value> args,
						 std::vector<WASM::Value>* results,
						 bool* found) const;
	bool hasRawExport(std::string_view rawExportName) const noexcept;

	WASM::ModuleInstance* instance_ = nullptr;
	std::unique_ptr<WASM::ModuleCallCache> cache_;
	DelegateOptions options_{};
};

/**
 * @brief Non-owning delegation bridge over an instantiated `WASM::ComponentInstanceHandle`.
 *
 * Mirrors @ref Delegate for Component Model flat-value exports using
 * `WASM::ComponentCallCache`.
 */
class MH_SCRIPTING_API ComponentDelegate {
public:
	/** @brief Constructs an unbound (dead) component delegate. */
	ComponentDelegate() noexcept = default;

	/**
	 * @brief Binds to an instantiated Component Model instance.
	 * @param instance Borrowed component instance; must outlive this delegate unless @ref release() runs first.
	 * @param prefix Optional prefix prepended to every logical method name.
	 */
	explicit ComponentDelegate(WASM::ComponentInstanceHandle& instance,
							   std::string prefix = {});

	/** @brief Releases the cached component call table. */
	~ComponentDelegate() noexcept;

	ComponentDelegate(const ComponentDelegate&) = delete;
	ComponentDelegate& operator=(const ComponentDelegate&) = delete;

	/** @brief Transfers ownership of the component delegate binding. */
	ComponentDelegate(ComponentDelegate&& other) noexcept;
	/** @brief Releases any current binding and transfers ownership from @p other. */
	ComponentDelegate& operator=(ComponentDelegate&& other) noexcept;

	/** @brief Detaches from the component instance (idempotent). */
	void release() noexcept;

	/** @brief True while bound to a live component instance. */
	bool alive() const noexcept { return instance_ != nullptr && cache_ != nullptr; }

	/** @brief Returns the borrowed component instance, or null after @ref release(). */
	WASM::ComponentInstanceHandle* instance() const noexcept { return instance_; }

	/** @brief Returns the export name prefix. */
	const std::string& prefix() const noexcept { return prefix_; }

	/**
	 * @brief Resolves a logical method name to its full component export name.
	 * @param methodName Unprefixed logical name.
	 * @return `prefix() + methodName`.
	 */
	std::string resolveExportName(std::string_view methodName) const;

	/**
	 * @brief Tests whether @p methodName resolves to a cached component export.
	 * @param methodName Logical method name (without prefix).
	 * @return True when bound and the export exists.
	 */
	bool hasMethod(std::string_view methodName) const noexcept;

	/**
	 * @brief Invokes a component export with flat `WASM::Value` arguments.
	 * @param methodName Logical method name (without prefix).
	 * @param args Positional flat core arguments.
	 * @param results Optional output vector filled with component results.
	 * @param found Optional flag set to true when the export existed.
	 * @return True when the export was found and invoked without trapping.
	 * @throws std::runtime_error On parameter count mismatch.
	 * @throws WASM::Trap When guest execution traps.
	 */
	bool callValues(std::string_view methodName,
					std::span<const WASM::Value> args,
					std::vector<WASM::Value>* results = nullptr,
					bool* found = nullptr) const;

	/**
	 * @brief Calls a single-result component export with typed arguments.
	 * @tparam Ret Expected scalar/pointer/`WASM::Value` return type.
	 * @tparam Args Argument types convertible via `Detail::toWasmValue`.
	 * @param methodName Logical method name (without prefix).
	 * @param args Positional arguments.
	 * @return Result value, or `std::nullopt` if dead or export is absent.
	 */
	template <typename Ret, typename... Args>
	std::optional<Ret> tryCall(std::string_view methodName, Args&&... args) const
	{
		if (!alive()) {
			return std::nullopt;
		}
		std::vector<WASM::Value> packedArgs;
		packedArgs.reserve(sizeof...(Args));
		(packedArgs.push_back(Detail::toWasmValue(args)), ...);
		std::vector<WASM::Value> results;
		bool found = false;
		if (!callValues(methodName, packedArgs, &results, &found) || !found) {
			return std::nullopt;
		}
		if (results.size() != 1u) {
			throw std::runtime_error("wasm component delegate: export '" + resolveExportName(methodName)
				+ "' did not return a single value");
		}
		return Detail::fromWasmValue<Ret>(results.front());
	}

	/**
	 * @brief Calls a void (or ignored-result) component export.
	 * @tparam Args Argument types convertible via `Detail::toWasmValue`.
	 * @param methodName Logical method name (without prefix).
	 * @param args Positional arguments.
	 * @return True when found and invoked; false if dead or absent.
	 */
	template <typename... Args>
	bool tryCallVoid(std::string_view methodName, Args&&... args) const
	{
		if (!alive()) {
			return false;
		}
		std::vector<WASM::Value> packedArgs;
		packedArgs.reserve(sizeof...(Args));
		(packedArgs.push_back(Detail::toWasmValue(args)), ...);
		bool found = false;
		return callValues(methodName, packedArgs, nullptr, &found) && found;
	}

	/**
	 * @brief Calls a single-result component export or returns @p fallback when absent.
	 * @tparam Ret Expected return type.
	 * @tparam Args Argument types convertible via `Detail::toWasmValue`.
	 * @param methodName Logical method name (without prefix).
	 * @param fallback Value returned when dead or absent.
	 * @param args Positional arguments.
	 * @return Export result or @p fallback.
	 */
	template <typename Ret, typename... Args>
	Ret callOr(std::string_view methodName, Ret fallback, Args&&... args) const
	{
		if (auto result = tryCall<Ret>(methodName, std::forward<Args>(args)...)) {
			return *result;
		}
		return fallback;
	}

private:
	WASM::ComponentInstanceHandle* instance_ = nullptr;
	std::unique_ptr<WASM::ComponentCallCache> cache_;
	std::string prefix_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_WASMDELEGATE_HPP
