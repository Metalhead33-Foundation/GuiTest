#ifndef MH_SCRIPTING_QUICKJS_JSBINDINGRUNTIME_HPP
#define MH_SCRIPTING_QUICKJS_JSBINDINGRUNTIME_HPP
/**
 * @file JsBindingRuntime.hpp
 * @brief Direct QuickJS C API binding runtime with zero dependency on `Compat/JsCompat.hpp`.
 *
 * This header is the target runtime for generated `mh.scripting/1` QuickJS wrappers
 * (`Plugins/Scripting/README.md` §6 Decision #1). It provides:
 * - @ref Mh::Scripting::Qjs::QjsValueCodec for primitives, 64-bit `BigInt`s, strings,
 *   `Uint8Array`/`ArrayBuffer` bytes, `std::optional`, standard containers, `glm` math
 *   types, enums and bitflags;
 * - @ref Mh::Scripting::Qjs::NativeHolder with `Unique`/`Shared`/`Borrowed` ownership,
 *   foreground finalizers, `.dispose()`, `.valid`, and per-context teardown hooked into
 *   `JS::Core::releaseNativeObjects()`;
 * - cycle-safe signal connectors (@ref Mh::Scripting::Qjs::connectQjsSignal) using
 *   @ref Mh::Scripting::Qjs::QjsCallbackRoot and @ref Mh::Scripting::ConnectionBag;
 * - direct `JSCFunction` / getter / setter / options-bag trampolines with optional
 *   @ref Mh::Scripting::LockPolicyLike guards and unified C++→JS exception translation.
 */
#include <quickjs.h>
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/QuickJS/JsBindingCommon.hpp>
#include <Elvavena/Util/Containers/ElvContainerBasic.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Mh::Scripting::Qjs {

// ─── Portable QuickJS C API shims (Bellard & quickjs-ng) ─────────────────────

/**
 * @brief Allocates a QuickJS class ID portably across Bellard QuickJS and `quickjs-ng`.
 * @tparam IdPtr Pointer type matching `JSClassID*`.
 * @param cx Active QuickJS context.
 * @param id Pointer receiving the allocated class ID.
 * @return Allocated class ID.
 */
template <typename IdPtr = JSClassID*>
inline JSClassID qjsNewClassId(JSContext* cx, IdPtr id)
{
	if constexpr (requires(JSRuntime* rt, IdPtr p) { JS_NewClassID(rt, p); }) {
		return JS_NewClassID(JS_GetRuntime(cx), id);
	} else {
		(void)cx;
		return JS_NewClassID(id);
	}
}

/**
 * @brief Checks whether @p value is a BigInt portably across Bellard QuickJS and `quickjs-ng`.
 * @tparam Val Value type matching `JSValueConst`.
 * @param cx Active QuickJS context.
 * @param value Value to inspect.
 * @return True if @p value is a BigInt.
 */
template <typename Val = JSValueConst>
inline bool qjsIsBigInt(JSContext* cx, Val value)
{
	if constexpr (requires(Val v) { JS_IsBigInt(v); }) {
		(void)cx;
		return JS_IsBigInt(value);
	} else {
		return JS_IsBigInt(cx, value);
	}
}

/**
 * @brief Checks whether @p value is an Array portably across Bellard QuickJS and `quickjs-ng`.
 * @tparam Val Value type matching `JSValueConst`.
 * @param cx Active QuickJS context.
 * @param value Value to inspect.
 * @return `1` if array, `0` otherwise, or `-1` on exception.
 */
template <typename Val = JSValueConst>
inline int qjsIsArray(JSContext* cx, Val value)
{
	if constexpr (requires(Val v) { JS_IsArray(v); }) {
		(void)cx;
		return JS_IsArray(value);
	} else {
		return JS_IsArray(cx, value);
	}
}

/**
 * @brief Checks whether @p value is an Error portably across Bellard QuickJS and `quickjs-ng`.
 * @tparam Val Value type matching `JSValueConst`.
 * @param cx Active QuickJS context.
 * @param value Value to inspect.
 * @return True if @p value is an Error object.
 */
template <typename Val = JSValueConst>
inline bool qjsIsError(JSContext* cx, Val value)
{
	if constexpr (requires(Val v) { JS_IsError(v); }) {
		(void)cx;
		return JS_IsError(value);
	} else {
		return JS_IsError(cx, value);
	}
}

/**
 * @brief Converts a QuickJS value to `uint64_t` portably across Bellard QuickJS and `quickjs-ng`.
 * @tparam Val Value type matching `JSValueConst`.
 * @param cx Active QuickJS context.
 * @param out Output integer.
 * @param value Source BigInt or numeric value.
 * @return `0` on success, non-zero on failure.
 */
template <typename Val = JSValueConst>
inline int qjsToBigUint64(JSContext* cx, std::uint64_t* out, Val value)
{
	if constexpr (requires(JSContext* c, std::uint64_t* p, Val v) { JS_ToBigUint64(c, p, v); }) {
		return JS_ToBigUint64(cx, out, value);
	} else {
		std::int64_t tmp = 0;
		const int status = JS_ToBigInt64(cx, &tmp, value);
		if (status == 0) {
			*out = static_cast<std::uint64_t>(tmp);
		}
		return status;
	}
}

// ─── Unified error translation ───────────────────────────────────────────────

/**
 * @brief Translates the currently active C++ exception into a QuickJS exception value.
 * @param cx Active QuickJS context.
 * @return Always `JS_EXCEPTION`.
 *
 * Mapping:
 * - `std::invalid_argument` → `TypeError`
 * - `std::out_of_range` / `std::range_error` → `RangeError`
 * - `std::bad_alloc` → `OutOfMemory`
 * - `std::exception` → `InternalError`
 * - unknown exception → `InternalError`
 */
MH_SCRIPTING_QUICKJS_API JSValue translateCurrentException(JSContext* cx) noexcept;

/**
 * @brief Formats a QuickJS value (including `Error` message and stack) into a C++ string.
 * @param cx Active QuickJS context.
 * @param value QuickJS value to describe.
 * @return Human-readable description.
 */
MH_SCRIPTING_QUICKJS_API std::string describeJsValue(JSContext* cx, JSValueConst value);

/**
 * @brief Reads and clears the pending QuickJS exception as a formatted C++ string.
 * @param cx Active QuickJS context.
 * @return Formatted exception string, or `"JavaScript error"` when none is pending.
 */
MH_SCRIPTING_QUICKJS_API std::string takePendingExceptionString(JSContext* cx);

/**
 * @brief Throws `std::runtime_error` when @p value is `JS_EXCEPTION`.
 * @param cx Active QuickJS context.
 * @param value Value returned by a QuickJS C API call.
 * @throws std::runtime_error When `JS_IsException(value)` is true.
 */
inline void throwIfException(JSContext* cx, JSValueConst value)
{
	if (JS_IsException(value)) {
		throw std::runtime_error(takePendingExceptionString(cx));
	}
}

// ─── Ownership & holder registry ─────────────────────────────────────────────

/**
 * @brief Ownership mode for a C++ object wrapped by @ref NativeHolder.
 */
enum class NativeOwnership {
	/** @brief Wrapper exclusively owns the object via `std::unique_ptr<T>`. */
	Unique,
	/** @brief Wrapper shares ownership via `std::shared_ptr<T>`. */
	Shared,
	/** @brief Wrapper borrows a non-owning raw `T*` cleared on dispose. */
	Borrowed
};

/**
 * @brief Base class for every direct-QuickJS native wrapper holder.
 *
 * Registered per `JSContext*` so `JS::Core::releaseNativeObjects()` can deterministically
 * disconnect signals, release callback roots and drop native handles while the runtime is
 * still usable — even when a JS wrapper sits in a reference cycle with a C++ signal.
 */
class MH_SCRIPTING_QUICKJS_API BindingHolderBase {
public:
	/** @brief Virtual destructor. */
	virtual ~BindingHolderBase() = default;

	/**
	 * @brief Releases all signal connections, callback roots and the native object.
	 * @param rt QuickJS runtime owning any rooted callback values.
	 * @note Idempotent; safe to call from `.dispose()`, `releaseNativeObjects()` and the finalizer.
	 */
	virtual void dispose(JSRuntime* rt) noexcept = 0;

	/**
	 * @brief Reports whether @ref dispose() has already released the native handle.
	 * @return True after disposal.
	 */
	virtual bool isDisposed() const noexcept = 0;

	/**
	 * @brief Returns the bag owning this wrapper's scoped signal connections.
	 * @return Mutable reference to the connection bag.
	 */
	ConnectionBag& connections() noexcept { return connections_; }

	/**
	 * @brief Returns the context that created this holder.
	 * @return Owning `JSContext*`, or null after release.
	 */
	JSContext* ownerContext() const noexcept { return ownerContext_; }

	/**
	 * @brief Registers @p holder in @p cx's teardown list.
	 * @param cx Context that owns the wrapper.
	 * @param holder Live holder pointer (non-owning).
	 */
	static void registerHolder(JSContext* cx, BindingHolderBase* holder);

	/**
	 * @brief Removes @p holder from its owning context's teardown list.
	 * @param holder Holder being finalized.
	 */
	static void unregisterHolder(BindingHolderBase* holder) noexcept;

	/**
	 * @brief Disposes every registered holder belonging to @p cx without freeing holder memory.
	 * @param cx Context being torn down.
	 */
	static void releaseAllHolders(JSContext* cx) noexcept;

protected:
	/** @brief Scoped signal connections disconnected on disposal. */
	ConnectionBag connections_;
	/** @brief Context this holder is registered under. */
	JSContext* ownerContext_ = nullptr;
};

/**
 * @brief Releases all registered direct-QuickJS holders belonging to @p cx.
 * @param cx Context whose wrappers are being torn down.
 */
MH_SCRIPTING_QUICKJS_API void releaseAllHolders(JSContext* cx) noexcept;

/**
 * @brief Typed wrapper holder storing a `Unique`, `Shared`, or `Borrowed` C++ instance.
 * @tparam T Wrapped C++ type.
 * @tparam Ownership Ownership semantics for @p T.
 */
template <typename T, NativeOwnership Ownership = NativeOwnership::Shared>
class NativeHolder final : public BindingHolderBase {
public:
	/** @brief Wrapped C++ type. */
	using ValueType = T;
	/** @brief Selected ownership mode. */
	static constexpr NativeOwnership ownership = Ownership;

	/**
	 * @brief Constructs a `Unique`-owned holder.
	 * @param cx Owning QuickJS context.
	 * @param ptr Owned native object.
	 */
	NativeHolder(JSContext* cx, std::unique_ptr<T> ptr)
		requires (Ownership == NativeOwnership::Unique)
		: unique_(std::move(ptr))
	{
		registerHolder(cx, this);
	}

	/**
	 * @brief Constructs a `Shared`-owned holder.
	 * @param cx Owning QuickJS context.
	 * @param ptr Shared native object.
	 */
	NativeHolder(JSContext* cx, std::shared_ptr<T> ptr)
		requires (Ownership == NativeOwnership::Shared)
		: shared_(std::move(ptr))
	{
		registerHolder(cx, this);
	}

	/**
	 * @brief Constructs a `Borrowed` holder.
	 * @param cx Owning QuickJS context.
	 * @param ptr Non-owning native pointer.
	 */
	NativeHolder(JSContext* cx, T* ptr)
		requires (Ownership == NativeOwnership::Borrowed)
		: borrowed_(ptr)
	{
		registerHolder(cx, this);
	}

	/** @brief Unregisters this holder after ensuring connections are released. */
	~NativeHolder() override
	{
		connections_.disconnectAll();
		unregisterHolder(this);
	}

	NativeHolder(const NativeHolder&) = delete;
	NativeHolder& operator=(const NativeHolder&) = delete;

	/**
	 * @brief Returns the raw native pointer, or null when disposed.
	 * @return Pointer to the wrapped C++ object, or `nullptr`.
	 */
	T* raw() const noexcept
	{
		if constexpr (Ownership == NativeOwnership::Unique) {
			return unique_.get();
		} else if constexpr (Ownership == NativeOwnership::Shared) {
			return shared_.get();
		} else {
			return borrowed_;
		}
	}

	/**
	 * @brief Returns a copy of the `std::shared_ptr<T>` for `Shared` holders.
	 * @return Shared pointer, empty when disposed.
	 */
	std::shared_ptr<T> shared() const noexcept
		requires (Ownership == NativeOwnership::Shared)
	{
		return shared_;
	}

	/**
	 * @brief Reports whether the wrapped object has been disposed or is null.
	 * @return True when no live native pointer remains.
	 */
	bool isDisposed() const noexcept override { return raw() == nullptr; }

	/**
	 * @brief Disconnects all signals/roots and drops the native handle idempotently.
	 * @param rt QuickJS runtime (unused directly here; captured inside connection hooks).
	 */
	void dispose(JSRuntime* rt) noexcept override
	{
		(void)rt;
		ConnectionBag localConnections = std::move(connections_);
		std::unique_ptr<T> localUnique;
		std::shared_ptr<T> localShared;
		if constexpr (Ownership == NativeOwnership::Unique) {
			localUnique = std::move(unique_);
		} else if constexpr (Ownership == NativeOwnership::Shared) {
			localShared = std::move(shared_);
		} else {
			borrowed_ = nullptr;
		}
		localConnections.disconnectAll();
	}

private:
	std::unique_ptr<T> unique_{};
	std::shared_ptr<T> shared_{};
	T* borrowed_ = nullptr;
};

/**
 * @brief Foreground QuickJS finalizer that disposes, unregisters and deletes a @ref NativeHolder.
 * @tparam Holder Concrete holder type deriving from @ref BindingHolderBase.
 * @param rt QuickJS runtime performing finalization.
 * @param val JS object whose opaque pointer holds a `Holder*`.
 */
template <typename Holder>
inline void qjsClassFinalizer(JSRuntime* rt, JSValue val)
{
	auto* holder = static_cast<Holder*>(JS_GetOpaque(val, JS_GetClassID(val)));
	if (holder != nullptr) {
		JS_SetOpaque(val, nullptr);
		BindingHolderBase::unregisterHolder(holder);
		holder->dispose(rt);
		delete holder;
	}
}

/**
 * @brief Retrieves a live holder pointer from a QuickJS receiver value.
 * @tparam Holder Concrete holder type.
 * @param cx Active QuickJS context.
 * @param classId Expected QuickJS class ID.
 * @param thisVal Receiver value (`this`).
 * @return Non-null holder pointer whose wrapped object is still valid.
 * @throws std::invalid_argument When the receiver is the wrong class or already disposed.
 */
template <typename Holder>
inline Holder* requireHolder(JSContext* cx, JSClassID classId, JSValueConst thisVal)
{
	auto* holder = static_cast<Holder*>(JS_GetOpaque2(cx, thisVal, classId));
	if (holder == nullptr) {
		throw std::invalid_argument("Invalid native receiver object");
	}
	if (holder->isDisposed()) {
		throw std::invalid_argument("Native object has been disposed");
	}
	return holder;
}

/**
 * @brief Binds an idempotent `.dispose()` method for a @ref NativeHolder class.
 * @tparam Holder Concrete holder type.
 * @param cx Active QuickJS context.
 * @param classId Expected QuickJS class ID.
 * @param thisVal Receiver object.
 * @return `JS_UNDEFINED` on success or `JS_EXCEPTION` on wrong receiver type.
 */
template <typename Holder>
inline JSValue qjsDisposeMethod(JSContext* cx, JSClassID classId, JSValueConst thisVal)
{
	auto* holder = static_cast<Holder*>(JS_GetOpaque2(cx, thisVal, classId));
	if (holder == nullptr) {
		return JS_EXCEPTION;
	}
	holder->dispose(JS_GetRuntime(cx));
	return JS_UNDEFINED;
}

/**
 * @brief Binds a read-only `.valid` getter for a @ref NativeHolder class.
 * @tparam Holder Concrete holder type.
 * @param cx Active QuickJS context.
 * @param classId Expected QuickJS class ID.
 * @param thisVal Receiver object.
 * @return Boolean `true` while live, `false` after `.dispose()`, or `JS_EXCEPTION` on wrong class.
 */
template <typename Holder>
inline JSValue qjsValidGetter(JSContext* cx, JSClassID classId, JSValueConst thisVal)
{
	auto* holder = static_cast<Holder*>(JS_GetOpaque2(cx, thisVal, classId));
	if (holder == nullptr) {
		return JS_EXCEPTION;
	}
	if (holder->isDisposed()) {
		return JS_NewBool(cx, false);
	}
	if constexpr (requires(const typename Holder::ValueType& o) {
		{ o.isValid() } -> std::convertible_to<bool>;
	}) {
		return JS_NewBool(cx, static_cast<bool>(holder->raw()->isValid()));
	} else {
		return JS_NewBool(cx, true);
	}
}

// ─── Direct QuickJS value codec ──────────────────────────────────────────────

namespace detail {

template <typename T>
struct is_qjs_string : std::false_type {};
template <typename CharT, typename Traits, typename Alloc>
struct is_qjs_string<std::basic_string<CharT, Traits, Alloc>> : std::true_type {};

template <typename T>
struct is_qjs_string_view : std::false_type {};
template <typename CharT, typename Traits>
struct is_qjs_string_view<std::basic_string_view<CharT, Traits>> : std::true_type {};

template <typename T>
inline constexpr bool is_qjs_string_like_v = is_qjs_string<T>::value || is_qjs_string_view<T>::value;

template <typename T>
concept QjsSetLike = Elv::Util::ContainerCommon<T> &&
					 !Elv::Util::VectorLike<T> &&
					 !Elv::Util::MapLike<T> &&
					 requires(T container, const typename T::value_type& value) {
						 typename T::key_type;
						 requires std::same_as<typename T::key_type, typename T::value_type>;
						 { container.insert(value) } -> std::same_as<std::pair<typename T::iterator, bool>>;
						 { container.contains(value) } -> std::same_as<bool>;
					 };

inline std::string qjsValueToUtf8(JSContext* cx, JSValueConst value)
{
	std::size_t len = 0;
	const char* text = JS_ToCStringLen(cx, &len, value);
	if (text == nullptr) {
		throw std::runtime_error(takePendingExceptionString(cx));
	}
	std::string result(text, len);
	JS_FreeCString(cx, text);
	return result;
}

inline JSValue qjsSetCall(JSContext* cx, JSValueConst obj, const char* methodName, int argc, JSValueConst* argv)
{
	JSValue method = JS_GetPropertyStr(cx, obj, methodName);
	if (JS_IsException(method)) {
		return JS_EXCEPTION;
	}
	JSValue ret = JS_Call(cx, method, obj, argc, argv);
	JS_FreeValue(cx, method);
	return ret;
}

inline bool qjsIsInstanceOfGlobal(JSContext* cx, JSValueConst value, const char* globalName)
{
	if (!JS_IsObject(value)) {
		return false;
	}
	JSValue global = JS_GetGlobalObject(cx);
	JSValue ctor = JS_GetPropertyStr(cx, global, globalName);
	JS_FreeValue(cx, global);
	if (JS_IsException(ctor) || JS_IsUndefined(ctor)) {
		JS_FreeValue(cx, ctor);
		return false;
	}
	const int status = JS_IsInstanceOf(cx, value, ctor);
	JS_FreeValue(cx, ctor);
	return status > 0;
}

inline JSValue qjsIterableToArray(JSContext* cx, JSValueConst iterable)
{
	JSValue global = JS_GetGlobalObject(cx);
	JSValue arrayCtor = JS_GetPropertyStr(cx, global, "Array");
	JS_FreeValue(cx, global);
	if (JS_IsException(arrayCtor)) {
		return JS_EXCEPTION;
	}
	JSValue fromFn = JS_GetPropertyStr(cx, arrayCtor, "from");
	if (JS_IsException(fromFn)) {
		JS_FreeValue(cx, arrayCtor);
		return JS_EXCEPTION;
	}
	JSValueConst argv[1] = { iterable };
	JSValue arr = JS_Call(cx, fromFn, arrayCtor, 1, argv);
	JS_FreeValue(cx, fromFn);
	JS_FreeValue(cx, arrayCtor);
	return arr;
}

} // namespace detail

/**
 * @brief Primary template for direct QuickJS C API value conversion.
 * @tparam T C++ value type.
 */
template <typename T>
struct QjsValueCodec;

/** @brief Codec specialization for `bool`. */
template <>
struct QjsValueCodec<bool> {
	/** @brief Converts @p value to JS boolean. @param cx Context. @param value Boolean. @return JS boolean value. */
	static JSValue toJs(JSContext* cx, bool value) { return JS_NewBool(cx, value); }
	/** @brief Converts @p value to C++ `bool`. @param cx Context. @param value JS value. @return Boolean result. */
	static bool fromJs(JSContext* cx, JSValueConst value)
	{
		const int b = JS_ToBool(cx, value);
		if (b < 0) throw std::runtime_error(takePendingExceptionString(cx));
		return b != 0;
	}
};

/** @brief Codec specialization for `std::nullptr_t`. */
template <>
struct QjsValueCodec<std::nullptr_t> {
	/** @brief Returns `JS_NULL`. @param cx Context. @return `JS_NULL`. */
	static JSValue toJs(JSContext* cx, std::nullptr_t) { (void)cx; return JS_NULL; }
	/** @brief Returns `nullptr`. @param cx Context. @param value JS value. @return `nullptr`. */
	static std::nullptr_t fromJs(JSContext* cx, JSValueConst value) { (void)cx; (void)value; return nullptr; }
};

/** @brief Codec specialization for integral types (using `BigInt` when 64-bit values exceed safe doubles). */
template <std::integral T>
	requires (!std::same_as<T, bool>)
struct QjsValueCodec<T> {
	/** @brief Converts @p value to JS number or `BigInt`. @param cx Context. @param value Integer. @return JS value. */
	static JSValue toJs(JSContext* cx, T value)
	{
		if constexpr (sizeof(T) < 4 || (sizeof(T) == 4 && std::is_signed_v<T>)) {
			return JS_NewInt32(cx, static_cast<std::int32_t>(value));
		} else if constexpr (sizeof(T) == 4 && std::is_unsigned_v<T>) {
			return JS_NewUint32(cx, static_cast<std::uint32_t>(value));
		} else if constexpr (std::is_signed_v<T>) {
			return JS_NewBigInt64(cx, static_cast<std::int64_t>(value));
		} else {
			return JS_NewBigUint64(cx, static_cast<std::uint64_t>(value));
		}
	}

	/** @brief Converts JS number or `BigInt` to @p T. @param cx Context. @param value JS value. @return Integer result. */
	static T fromJs(JSContext* cx, JSValueConst value)
	{
		if constexpr (sizeof(T) < 4 || (sizeof(T) == 4 && std::is_signed_v<T>)) {
			std::int32_t out = 0;
			if (JS_ToInt32(cx, &out, value) < 0) {
				throw std::invalid_argument("Expected a 32-bit signed integer");
			}
			return static_cast<T>(out);
		} else if constexpr (sizeof(T) == 4 && std::is_unsigned_v<T>) {
			std::uint32_t out = 0;
			if (JS_ToUint32(cx, &out, value) < 0) {
				throw std::invalid_argument("Expected a 32-bit unsigned integer");
			}
			return static_cast<T>(out);
		} else if constexpr (std::is_signed_v<T>) {
			if (qjsIsBigInt(cx, value)) {
				std::int64_t out = 0;
				if (JS_ToBigInt64(cx, &out, value) < 0) {
					throw std::invalid_argument("Expected a 64-bit signed BigInt");
				}
				return static_cast<T>(out);
			}
			std::int64_t out = 0;
			if (JS_ToInt64(cx, &out, value) < 0) {
				throw std::invalid_argument("Expected a 64-bit signed integer");
			}
			return static_cast<T>(out);
		} else {
			if (qjsIsBigInt(cx, value)) {
				std::uint64_t out = 0;
				if (qjsToBigUint64(cx, &out, value) < 0) {
					throw std::invalid_argument("Expected a 64-bit unsigned BigInt");
				}
				return static_cast<T>(out);
			}
			double d = 0.0;
			if (JS_ToFloat64(cx, &d, value) < 0 || d < 0.0) {
				throw std::invalid_argument("Expected a non-negative 64-bit unsigned integer");
			}
			return static_cast<T>(d);
		}
	}
};

/** @brief Codec specialization for floating-point types. */
template <std::floating_point T>
struct QjsValueCodec<T> {
	/** @brief Converts @p value to JS float64. @param cx Context. @param value Float. @return JS number. */
	static JSValue toJs(JSContext* cx, T value) { return JS_NewFloat64(cx, static_cast<double>(value)); }
	/** @brief Converts JS value to @p T. @param cx Context. @param value JS value. @return Float result. */
	static T fromJs(JSContext* cx, JSValueConst value)
	{
		double out = 0.0;
		if (JS_ToFloat64(cx, &out, value) < 0) {
			throw std::invalid_argument("Expected a number");
		}
		return static_cast<T>(out);
	}
};

/** @brief Codec specialization for `std::string`. */
template <>
struct QjsValueCodec<std::string> {
	/** @brief Converts UTF-8 string to JS string. @param cx Context. @param value String. @return JS string. */
	static JSValue toJs(JSContext* cx, const std::string& value)
	{
		return JS_NewStringLen(cx, value.data(), value.size());
	}
	/** @brief Converts JS value to owning UTF-8 `std::string`. @param cx Context. @param value JS value. @return String. */
	static std::string fromJs(JSContext* cx, JSValueConst value)
	{
		return detail::qjsValueToUtf8(cx, value);
	}
};

/** @brief Codec specialization for `std::string_view` (reads into owning `std::string`). */
template <>
struct QjsValueCodec<std::string_view> {
	/** @brief Converts UTF-8 view to JS string. @param cx Context. @param value View. @return JS string. */
	static JSValue toJs(JSContext* cx, std::string_view value)
	{
		return JS_NewStringLen(cx, value.data(), value.size());
	}
	/** @brief Converts JS value to owning UTF-8 `std::string`. @param cx Context. @param value JS value. @return String. */
	static std::string fromJs(JSContext* cx, JSValueConst value)
	{
		return detail::qjsValueToUtf8(cx, value);
	}
};

/** @brief Codec specialization for raw byte buffers (`Uint8Array` / `ArrayBuffer`). */
template <>
struct QjsValueCodec<std::vector<std::byte>> {
	/** @brief Copies bytes into a new JS `Uint8Array`. @param cx Context. @param value Bytes. @return JS `Uint8Array`. */
	static JSValue toJs(JSContext* cx, const std::vector<std::byte>& value)
	{
		return JS_NewUint8ArrayCopy(
			cx, reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
	}
	/** @brief Copies bytes from a JS `TypedArray` or `ArrayBuffer`. @param cx Context. @param value JS buffer/view. @return Byte vector. */
	static std::vector<std::byte> fromJs(JSContext* cx, JSValueConst value)
	{
		std::size_t size = 0;
		std::uint8_t* ptr = JS_GetArrayBuffer(cx, &size, value);
		if (ptr != nullptr) {
			const auto* bytes = reinterpret_cast<const std::byte*>(ptr);
			return std::vector<std::byte>(bytes, bytes + size);
		}
		JS_GetException(cx); // clear non-ArrayBuffer error before trying TypedArray
		std::size_t byteOffset = 0;
		std::size_t byteLength = 0;
		std::size_t bytesPerElem = 0;
		JSValue backing = JS_GetTypedArrayBuffer(cx, value, &byteOffset, &byteLength, &bytesPerElem);
		if (JS_IsException(backing)) {
			JS_GetException(cx);
			throw std::invalid_argument("Expected a Uint8Array, TypedArray, or ArrayBuffer");
		}
		std::size_t backingSize = 0;
		std::uint8_t* backingPtr = JS_GetArrayBuffer(cx, &backingSize, backing);
		std::vector<std::byte> result;
		if (backingPtr != nullptr && byteOffset + byteLength <= backingSize) {
			const auto* bytes = reinterpret_cast<const std::byte*>(backingPtr + byteOffset);
			result.assign(bytes, bytes + byteLength);
		}
		JS_FreeValue(cx, backing);
		return result;
	}
};

/** @brief Codec specialization for `std::optional<T>`. */
template <typename T>
struct QjsValueCodec<std::optional<T>> {
	/** @brief Converts optional to `JS_NULL` or encoded inner value. @param cx Context. @param value Optional. @return JS value. */
	static JSValue toJs(JSContext* cx, const std::optional<T>& value)
	{
		if (!value.has_value()) {
			return JS_NULL;
		}
		return QjsValueCodec<std::decay_t<T>>::toJs(cx, *value);
	}
	/** @brief Converts `null`/`undefined` to `std::nullopt`, else decodes @p T. @param cx Context. @param value JS value. @return Optional. */
	static std::optional<T> fromJs(JSContext* cx, JSValueConst value)
	{
		if (JS_IsNull(value) || JS_IsUndefined(value)) {
			return std::nullopt;
		}
		return QjsValueCodec<std::decay_t<T>>::fromJs(cx, value);
	}
};

/** @brief Codec specialization for opt-in enum types via @ref EnumTraits. */
template <typename E>
	requires (std::is_enum_v<E> && EnumTraits<E>::enabled)
struct QjsValueCodec<E> {
	/** @brief Converts enum to canonical string name. @param cx Context. @param value Enumerator. @return JS string. */
	static JSValue toJs(JSContext* cx, E value)
	{
		const std::string_view name = EnumTraits<E>::descriptor().toString(value);
		return JS_NewStringLen(cx, name.data(), name.size());
	}
	/** @brief Parses string name or integer into validated enum. @param cx Context. @param value JS value. @return Enumerator. */
	static E fromJs(JSContext* cx, JSValueConst value)
	{
		const auto& desc = EnumTraits<E>::descriptor();
		if (JS_IsString(value)) {
			return desc.fromString(detail::qjsValueToUtf8(cx, value));
		}
		if (JS_IsNumber(value)) {
			std::int64_t raw = 0;
			if (JS_ToInt64(cx, &raw, value) < 0) {
				throw std::invalid_argument(std::string("Invalid integer for ") + desc.typeName);
			}
			return desc.fromInteger(raw);
		}
		throw std::invalid_argument(std::string("Expected string or integer for ") + desc.typeName);
	}
};

/** @brief Codec specialization for opt-in bitflag types via @ref FlagsTraits. */
template <typename E>
	requires ((std::is_enum_v<E> || std::is_unsigned_v<E>) && FlagsTraits<E>::enabled)
struct QjsValueCodec<E> {
	/** @brief Converts bitflags to unsigned numeric mask. @param cx Context. @param value Flags. @return JS number. */
	static JSValue toJs(JSContext* cx, E value)
	{
		const std::uint64_t mask = FlagsDescriptor<E>::toMask(value);
		if (mask <= static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
			return JS_NewUint32(cx, static_cast<std::uint32_t>(mask));
		}
		return JS_NewFloat64(cx, static_cast<double>(mask));
	}
	/** @brief Parses numeric mask or array of flag names. @param cx Context. @param value JS value. @return Typed bitflags. */
	static E fromJs(JSContext* cx, JSValueConst value)
	{
		const auto& desc = FlagsTraits<E>::descriptor();
		if (JS_IsNumber(value)) {
			double d = 0.0;
			if (JS_ToFloat64(cx, &d, value) < 0 || d < 0.0) {
				throw std::invalid_argument(std::string("Invalid bitmask for ") + desc.typeName);
			}
			return FlagsDescriptor<E>::fromMask(static_cast<std::uint64_t>(d));
		}
		if (qjsIsArray(cx, value) > 0) {
			JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
			std::uint32_t len = 0;
			if (JS_IsException(lenVal) || JS_ToUint32(cx, &len, lenVal) < 0) {
				JS_FreeValue(cx, lenVal);
				throw std::invalid_argument(std::string("Invalid flag array for ") + desc.typeName);
			}
			JS_FreeValue(cx, lenVal);
			std::vector<std::string> names;
			names.reserve(len);
			for (std::uint32_t i = 0; i < len; ++i) {
				JSValue elem = JS_GetPropertyUint32(cx, value, i);
				if (JS_IsException(elem)) {
					throw std::runtime_error(takePendingExceptionString(cx));
				}
				try {
					names.push_back(detail::qjsValueToUtf8(cx, elem));
				} catch (...) {
					JS_FreeValue(cx, elem);
					throw;
				}
				JS_FreeValue(cx, elem);
			}
			return desc.fromNames(names);
		}
		throw std::invalid_argument(std::string("Expected bitmask number or string array for ") + desc.typeName);
	}
};

/** @brief Codec specialization for `glm::vec<L, T, Q>` (accepts `[...]` or `{ x, y, ... }`). */
template <glm::length_t L, typename T, glm::qualifier Q>
	requires (L >= 2 && L <= 4)
struct QjsValueCodec<glm::vec<L, T, Q>> {
	/** @brief Vector type alias. */
	using Vec = glm::vec<L, T, Q>;
	/** @brief Converts vector to an `L`-element JS array. @param cx Context. @param value Vector. @return JS array. */
	static JSValue toJs(JSContext* cx, const Vec& value)
	{
		JSValue arr = JS_NewArray(cx);
		if (JS_IsException(arr)) return arr;
		for (glm::length_t i = 0; i < L; ++i) {
			JSValue elem = QjsValueCodec<T>::toJs(cx, value[i]);
			if (JS_IsException(elem) || JS_SetPropertyUint32(cx, arr, static_cast<std::uint32_t>(i), elem) < 0) {
				JS_FreeValue(cx, arr);
				return JS_EXCEPTION;
			}
		}
		return arr;
	}
	/** @brief Reads vector from an `L`-element array or `{ x, y, (z), (w) }` object. @param cx Context. @param value JS value. @return Vector. */
	static Vec fromJs(JSContext* cx, JSValueConst value)
	{
		Vec result{};
		if (qjsIsArray(cx, value) > 0) {
			JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
			std::uint32_t len = 0;
			const bool ok = !JS_IsException(lenVal) && JS_ToUint32(cx, &len, lenVal) >= 0;
			JS_FreeValue(cx, lenVal);
			if (!ok || len < static_cast<std::uint32_t>(L)) {
				throw std::invalid_argument("GLM vector array has fewer elements than required");
			}
			for (glm::length_t i = 0; i < L; ++i) {
				JSValue elem = JS_GetPropertyUint32(cx, value, static_cast<std::uint32_t>(i));
				if (JS_IsException(elem)) throw std::runtime_error(takePendingExceptionString(cx));
				try {
					result[i] = QjsValueCodec<T>::fromJs(cx, elem);
				} catch (...) {
					JS_FreeValue(cx, elem);
					throw;
				}
				JS_FreeValue(cx, elem);
			}
			return result;
		}
		if (JS_IsObject(value)) {
			static constexpr const char* kAxes[4] = { "x", "y", "z", "w" };
			for (glm::length_t i = 0; i < L; ++i) {
				JSValue elem = JS_GetPropertyStr(cx, value, kAxes[i]);
				if (JS_IsException(elem) || JS_IsUndefined(elem)) {
					JS_FreeValue(cx, elem);
					throw std::invalid_argument(std::string("Missing vector component '") + kAxes[i] + "'");
				}
				try {
					result[i] = QjsValueCodec<T>::fromJs(cx, elem);
				} catch (...) {
					JS_FreeValue(cx, elem);
					throw;
				}
				JS_FreeValue(cx, elem);
			}
			return result;
		}
		throw std::invalid_argument("Expected a numeric array or {x,y,...} object for GLM vector");
	}
};

/** @brief Codec specialization for `glm::qua<T, Q>` (`[x, y, z, w]` or `{ x, y, z, w }`). */
template <typename T, glm::qualifier Q>
struct QjsValueCodec<glm::qua<T, Q>> {
	/** @brief Quaternion type alias. */
	using Quat = glm::qua<T, Q>;
	/** @brief Converts quaternion to `[x, y, z, w]`. @param cx Context. @param q Quaternion. @return JS array. */
	static JSValue toJs(JSContext* cx, const Quat& q)
	{
		return QjsValueCodec<glm::vec<4, T, Q>>::toJs(cx, glm::vec<4, T, Q>(q.x, q.y, q.z, q.w));
	}
	/** @brief Reads quaternion from `[x, y, z, w]` or `{ x, y, z, w }`. @param cx Context. @param value JS value. @return Quaternion. */
	static Quat fromJs(JSContext* cx, JSValueConst value)
	{
		const auto v = QjsValueCodec<glm::vec<4, T, Q>>::fromJs(cx, value);
		return Quat(v.w, v.x, v.y, v.z);
	}
};

/** @brief Codec specialization for `glm::mat<4, 4, T, Q>` (column-major 16-element array). */
template <typename T, glm::qualifier Q>
struct QjsValueCodec<glm::mat<4, 4, T, Q>> {
	/** @brief Matrix type alias. */
	using Mat4 = glm::mat<4, 4, T, Q>;
	/** @brief Converts matrix to 16-element column-major JS array. @param cx Context. @param m Matrix. @return JS array. */
	static JSValue toJs(JSContext* cx, const Mat4& m)
	{
		const T* data = glm::value_ptr(m);
		JSValue arr = JS_NewArray(cx);
		if (JS_IsException(arr)) return arr;
		for (std::uint32_t i = 0; i < 16; ++i) {
			JSValue elem = QjsValueCodec<T>::toJs(cx, data[i]);
			if (JS_IsException(elem) || JS_SetPropertyUint32(cx, arr, i, elem) < 0) {
				JS_FreeValue(cx, arr);
				return JS_EXCEPTION;
			}
		}
		return arr;
	}
	/** @brief Reads 16-element column-major JS array into matrix. @param cx Context. @param value JS array. @return Matrix. */
	static Mat4 fromJs(JSContext* cx, JSValueConst value)
	{
		if (qjsIsArray(cx, value) <= 0) {
			throw std::invalid_argument("Expected a 16-element array for mat4");
		}
		JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
		std::uint32_t len = 0;
		const bool ok = !JS_IsException(lenVal) && JS_ToUint32(cx, &len, lenVal) >= 0;
		JS_FreeValue(cx, lenVal);
		if (!ok || len != 16) {
			throw std::invalid_argument("mat4 array must have exactly 16 elements");
		}
		Mat4 m{};
		T* data = glm::value_ptr(m);
		for (std::uint32_t i = 0; i < 16; ++i) {
			JSValue elem = JS_GetPropertyUint32(cx, value, i);
			if (JS_IsException(elem)) throw std::runtime_error(takePendingExceptionString(cx));
			try {
				data[i] = QjsValueCodec<T>::fromJs(cx, elem);
			} catch (...) {
				JS_FreeValue(cx, elem);
				throw;
			}
			JS_FreeValue(cx, elem);
		}
		return m;
	}
};

/** @brief Codec specialization for `std::array<T, N>`. */
template <typename T, std::size_t N>
struct QjsValueCodec<std::array<T, N>> {
	/** @brief Converts fixed array to JS array. @param cx Context. @param value Array. @return JS array. */
	static JSValue toJs(JSContext* cx, const std::array<T, N>& value)
	{
		JSValue arr = JS_NewArray(cx);
		if (JS_IsException(arr)) return arr;
		for (std::size_t i = 0; i < N; ++i) {
			JSValue elem = QjsValueCodec<std::decay_t<T>>::toJs(cx, value[i]);
			if (JS_IsException(elem) || JS_SetPropertyUint32(cx, arr, static_cast<std::uint32_t>(i), elem) < 0) {
				JS_FreeValue(cx, arr);
				return JS_EXCEPTION;
			}
		}
		return arr;
	}
	/** @brief Reads fixed-size JS array. @param cx Context. @param value JS array. @return Fixed array. */
	static std::array<T, N> fromJs(JSContext* cx, JSValueConst value)
	{
		if (qjsIsArray(cx, value) <= 0) {
			throw std::invalid_argument("Expected an array");
		}
		std::array<T, N> result{};
		for (std::size_t i = 0; i < N; ++i) {
			JSValue elem = JS_GetPropertyUint32(cx, value, static_cast<std::uint32_t>(i));
			if (JS_IsException(elem)) throw std::runtime_error(takePendingExceptionString(cx));
			try {
				result[i] = QjsValueCodec<std::decay_t<T>>::fromJs(cx, elem);
			} catch (...) {
				JS_FreeValue(cx, elem);
				throw;
			}
			JS_FreeValue(cx, elem);
		}
		return result;
	}
};

/** @brief Codec specialization for `Elv::Util::VectorLike` containers (excluding strings and byte buffers). */
template <Elv::Util::VectorLike T>
	requires (!detail::is_qjs_string_like_v<T> && !std::same_as<T, std::vector<std::byte>>)
struct QjsValueCodec<T> {
	/** @brief Element type. */
	using ValueType = typename T::value_type;
	/** @brief Converts vector to JS array. @param cx Context. @param value Vector. @return JS array. */
	static JSValue toJs(JSContext* cx, const T& value)
	{
		JSValue arr = JS_NewArray(cx);
		if (JS_IsException(arr)) return arr;
		for (std::size_t i = 0; i < value.size(); ++i) {
			JSValue elem = QjsValueCodec<std::decay_t<ValueType>>::toJs(cx, value[i]);
			if (JS_IsException(elem) || JS_SetPropertyUint32(cx, arr, static_cast<std::uint32_t>(i), elem) < 0) {
				JS_FreeValue(cx, arr);
				return JS_EXCEPTION;
			}
		}
		return arr;
	}
	/** @brief Reads JS array into vector. @param cx Context. @param value JS array. @return Vector. */
	static T fromJs(JSContext* cx, JSValueConst value)
	{
		if (qjsIsArray(cx, value) <= 0) {
			throw std::invalid_argument("Expected an array");
		}
		JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
		std::uint32_t len = 0;
		const bool ok = !JS_IsException(lenVal) && JS_ToUint32(cx, &len, lenVal) >= 0;
		JS_FreeValue(cx, lenVal);
		if (!ok) throw std::invalid_argument("Failed to read array length");
		T result;
		result.reserve(len);
		for (std::uint32_t i = 0; i < len; ++i) {
			JSValue elem = JS_GetPropertyUint32(cx, value, i);
			if (JS_IsException(elem)) throw std::runtime_error(takePendingExceptionString(cx));
			try {
				result.push_back(QjsValueCodec<std::decay_t<ValueType>>::fromJs(cx, elem));
			} catch (...) {
				JS_FreeValue(cx, elem);
				throw;
			}
			JS_FreeValue(cx, elem);
		}
		return result;
	}
};

/** @brief Codec specialization for `Elv::Util::MapLike` containers (JS `Map`). */
template <Elv::Util::MapLike T>
struct QjsValueCodec<T> {
	/** @brief Key type. */
	using KeyType = typename T::key_type;
	/** @brief Mapped type. */
	using MappedType = typename T::mapped_type;
	/** @brief Converts map to JS `Map`. @param cx Context. @param value Map. @return JS `Map`. */
	static JSValue toJs(JSContext* cx, const T& value)
	{
		JSValue global = JS_GetGlobalObject(cx);
		JSValue mapCtor = JS_GetPropertyStr(cx, global, "Map");
		JS_FreeValue(cx, global);
		if (JS_IsException(mapCtor)) return JS_EXCEPTION;
		JSValue mapObj = JS_CallConstructor(cx, mapCtor, 0, nullptr);
		JS_FreeValue(cx, mapCtor);
		if (JS_IsException(mapObj)) return JS_EXCEPTION;
		for (const auto& [k, v] : value) {
			JSValue jk = QjsValueCodec<std::decay_t<KeyType>>::toJs(cx, k);
			JSValue jv = QjsValueCodec<std::decay_t<MappedType>>::toJs(cx, v);
			if (JS_IsException(jk) || JS_IsException(jv)) {
				JS_FreeValue(cx, jk);
				JS_FreeValue(cx, jv);
				JS_FreeValue(cx, mapObj);
				return JS_EXCEPTION;
			}
			JSValueConst argv[2] = { jk, jv };
			JSValue res = detail::qjsSetCall(cx, mapObj, "set", 2, argv);
			JS_FreeValue(cx, jk);
			JS_FreeValue(cx, jv);
			if (JS_IsException(res)) {
				JS_FreeValue(cx, mapObj);
				return JS_EXCEPTION;
			}
			JS_FreeValue(cx, res);
		}
		return mapObj;
	}
	/** @brief Reads JS `Map` into C++ map. @param cx Context. @param value JS `Map`. @return Map. */
	static T fromJs(JSContext* cx, JSValueConst value)
	{
		if (!detail::qjsIsInstanceOfGlobal(cx, value, "Map")) {
			throw std::invalid_argument("Expected a Map");
		}
		JSValue entriesIter = detail::qjsSetCall(cx, value, "entries", 0, nullptr);
		throwIfException(cx, entriesIter);
		JSValue arr = detail::qjsIterableToArray(cx, entriesIter);
		JS_FreeValue(cx, entriesIter);
		throwIfException(cx, arr);
		JSValue lenVal = JS_GetPropertyStr(cx, arr, "length");
		std::uint32_t len = 0;
		const bool ok = !JS_IsException(lenVal) && JS_ToUint32(cx, &len, lenVal) >= 0;
		JS_FreeValue(cx, lenVal);
		if (!ok) {
			JS_FreeValue(cx, arr);
			throw std::invalid_argument("Failed to read Map entries");
		}
		T result;
		for (std::uint32_t i = 0; i < len; ++i) {
			JSValue pair = JS_GetPropertyUint32(cx, arr, i);
			if (JS_IsException(pair)) {
				JS_FreeValue(cx, arr);
				throw std::runtime_error(takePendingExceptionString(cx));
			}
			JSValue jk = JS_GetPropertyUint32(cx, pair, 0);
			JSValue jv = JS_GetPropertyUint32(cx, pair, 1);
			try {
				KeyType k = QjsValueCodec<std::decay_t<KeyType>>::fromJs(cx, jk);
				MappedType v = QjsValueCodec<std::decay_t<MappedType>>::fromJs(cx, jv);
				result.emplace(std::move(k), std::move(v));
			} catch (...) {
				JS_FreeValue(cx, jk);
				JS_FreeValue(cx, jv);
				JS_FreeValue(cx, pair);
				JS_FreeValue(cx, arr);
				throw;
			}
			JS_FreeValue(cx, jk);
			JS_FreeValue(cx, jv);
			JS_FreeValue(cx, pair);
		}
		JS_FreeValue(cx, arr);
		return result;
	}
};

/** @brief Codec specialization for `QjsSetLike` containers (JS `Set`). */
template <detail::QjsSetLike T>
struct QjsValueCodec<T> {
	/** @brief Key type. */
	using KeyType = typename T::key_type;
	/** @brief Converts set to JS `Set`. @param cx Context. @param value Set. @return JS `Set`. */
	static JSValue toJs(JSContext* cx, const T& value)
	{
		JSValue global = JS_GetGlobalObject(cx);
		JSValue setCtor = JS_GetPropertyStr(cx, global, "Set");
		JS_FreeValue(cx, global);
		if (JS_IsException(setCtor)) return JS_EXCEPTION;
		JSValue setObj = JS_CallConstructor(cx, setCtor, 0, nullptr);
		JS_FreeValue(cx, setCtor);
		if (JS_IsException(setObj)) return JS_EXCEPTION;
		for (const auto& item : value) {
			JSValue je = QjsValueCodec<std::decay_t<KeyType>>::toJs(cx, item);
			if (JS_IsException(je)) {
				JS_FreeValue(cx, setObj);
				return JS_EXCEPTION;
			}
			JSValueConst argv[1] = { je };
			JSValue res = detail::qjsSetCall(cx, setObj, "add", 1, argv);
			JS_FreeValue(cx, je);
			if (JS_IsException(res)) {
				JS_FreeValue(cx, setObj);
				return JS_EXCEPTION;
			}
			JS_FreeValue(cx, res);
		}
		return setObj;
	}
	/** @brief Reads JS `Set` into C++ set. @param cx Context. @param value JS `Set`. @return Set. */
	static T fromJs(JSContext* cx, JSValueConst value)
	{
		if (!detail::qjsIsInstanceOfGlobal(cx, value, "Set")) {
			throw std::invalid_argument("Expected a Set");
		}
		JSValue arr = detail::qjsIterableToArray(cx, value);
		throwIfException(cx, arr);
		JSValue lenVal = JS_GetPropertyStr(cx, arr, "length");
		std::uint32_t len = 0;
		const bool ok = !JS_IsException(lenVal) && JS_ToUint32(cx, &len, lenVal) >= 0;
		JS_FreeValue(cx, lenVal);
		if (!ok) {
			JS_FreeValue(cx, arr);
			throw std::invalid_argument("Failed to read Set entries");
		}
		T result;
		for (std::uint32_t i = 0; i < len; ++i) {
			JSValue elem = JS_GetPropertyUint32(cx, arr, i);
			if (JS_IsException(elem)) {
				JS_FreeValue(cx, arr);
				throw std::runtime_error(takePendingExceptionString(cx));
			}
			try {
				result.insert(QjsValueCodec<std::decay_t<KeyType>>::fromJs(cx, elem));
			} catch (...) {
				JS_FreeValue(cx, elem);
				JS_FreeValue(cx, arr);
				throw;
			}
			JS_FreeValue(cx, elem);
		}
		JS_FreeValue(cx, arr);
		return result;
	}
};

// ─── Options-bag reader ──────────────────────────────────────────────────────

/**
 * @brief Lightweight reader for direct-QuickJS options-bag constructor objects.
 *
 * Always frees intermediate property `JSValue`s on every exit path, including exceptions.
 */
class QjsOptionsReader {
public:
	/**
	 * @brief Wraps an options object (may be `undefined`/`null`, treated as empty).
	 * @param cx Active QuickJS context.
	 * @param obj Options object value.
	 */
	QjsOptionsReader(JSContext* cx, JSValueConst obj) noexcept
		: cx_(cx), obj_(obj), isObj_(JS_IsObject(obj))
	{
	}

	/**
	 * @brief Checks whether property @p name is present and not `undefined`.
	 * @param name Property name.
	 * @return True if present and defined.
	 */
	bool has(const char* name) const
	{
		if (!isObj_) return false;
		JSValue prop = JS_GetPropertyStr(cx_, obj_, name);
		throwIfException(cx_, prop);
		const bool present = !JS_IsUndefined(prop);
		JS_FreeValue(cx_, prop);
		return present;
	}

	/**
	 * @brief Reads property @p name as @p T, returning @p fallback when absent or `undefined`.
	 * @tparam T Target C++ type.
	 * @param name Property name.
	 * @param fallback Value returned when missing.
	 * @return Decoded value or @p fallback.
	 */
	template <typename T>
	T get(const char* name, T fallback) const
	{
		if (!isObj_) return fallback;
		JSValue prop = JS_GetPropertyStr(cx_, obj_, name);
		throwIfException(cx_, prop);
		if (JS_IsUndefined(prop)) {
			JS_FreeValue(cx_, prop);
			return fallback;
		}
		try {
			T result = QjsValueCodec<std::decay_t<T>>::fromJs(cx_, prop);
			JS_FreeValue(cx_, prop);
			return result;
		} catch (...) {
			JS_FreeValue(cx_, prop);
			throw;
		}
	}

	/**
	 * @brief Reads property @p name as `std::optional<T>` (`undefined`/`null` → `std::nullopt`).
	 * @tparam T Inner C++ type.
	 * @param name Property name.
	 * @return Decoded optional value.
	 */
	template <typename T>
	std::optional<T> getOptional(const char* name) const
	{
		if (!isObj_) return std::nullopt;
		JSValue prop = JS_GetPropertyStr(cx_, obj_, name);
		throwIfException(cx_, prop);
		if (JS_IsUndefined(prop) || JS_IsNull(prop)) {
			JS_FreeValue(cx_, prop);
			return std::nullopt;
		}
		try {
			std::optional<T> result = QjsValueCodec<std::decay_t<T>>::fromJs(cx_, prop);
			JS_FreeValue(cx_, prop);
			return result;
		} catch (...) {
			JS_FreeValue(cx_, prop);
			throw;
		}
	}

	/**
	 * @brief Reads a required property @p name as @p T.
	 * @tparam T Target C++ type.
	 * @param name Property name.
	 * @return Decoded value.
	 * @throws std::invalid_argument When @p name is absent or `undefined`.
	 */
	template <typename T>
	T require(const char* name) const
	{
		if (!isObj_) {
			throw std::invalid_argument(std::string("Missing required option '") + name + "'");
		}
		JSValue prop = JS_GetPropertyStr(cx_, obj_, name);
		throwIfException(cx_, prop);
		if (JS_IsUndefined(prop)) {
			JS_FreeValue(cx_, prop);
			throw std::invalid_argument(std::string("Missing required option '") + name + "'");
		}
		try {
			T result = QjsValueCodec<std::decay_t<T>>::fromJs(cx_, prop);
			JS_FreeValue(cx_, prop);
			return result;
		} catch (...) {
			JS_FreeValue(cx_, prop);
			throw;
		}
	}

	/**
	 * @brief Reads an enum property using an explicit @ref EnumDescriptor.
	 * @tparam E Enumeration type.
	 * @param name Property name.
	 * @param desc Enum lookup table.
	 * @param fallback Value returned when missing or `undefined`.
	 * @return Validated enumerator or @p fallback.
	 */
	template <typename E>
	E getEnum(const char* name, const EnumDescriptor<E>& desc, E fallback) const
	{
		if (!isObj_) return fallback;
		JSValue prop = JS_GetPropertyStr(cx_, obj_, name);
		throwIfException(cx_, prop);
		if (JS_IsUndefined(prop)) {
			JS_FreeValue(cx_, prop);
			return fallback;
		}
		try {
			E result{};
			if (JS_IsString(prop)) {
				result = desc.fromString(detail::qjsValueToUtf8(cx_, prop));
			} else if (JS_IsNumber(prop)) {
				std::int64_t raw = 0;
				if (JS_ToInt64(cx_, &raw, prop) < 0) {
					throw std::invalid_argument(std::string("Invalid integer for ") + desc.typeName);
				}
				result = desc.fromInteger(raw);
			} else {
				throw std::invalid_argument(std::string("Expected string or integer for ") + desc.typeName);
			}
			JS_FreeValue(cx_, prop);
			return result;
		} catch (...) {
			JS_FreeValue(cx_, prop);
			throw;
		}
	}

private:
	JSContext* cx_ = nullptr;
	JSValueConst obj_ = JS_UNDEFINED;
	bool isObj_ = false;
};

// ─── Cycle-safe direct QuickJS callback roots & signals ──────────────────────

/**
 * @brief Reference-counted root holding a JS object while a signal subscription is live.
 *
 * Calling @ref release() immediately frees the QuickJS reference via `JS_FreeValueRT`,
 * breaking C++-signal ↔ JS-wrapper cycles deterministically during `.dispose()` or
 * `JS::Core::releaseNativeObjects()`.
 */
class QjsCallbackRoot {
public:
	/**
	 * @brief Duplicates and roots @p obj.
	 * @param cx Active QuickJS context.
	 * @param obj Object whose event handler property will be invoked.
	 */
	QjsCallbackRoot(JSContext* cx, JSValueConst obj) noexcept
		: cx_(cx), rt_(cx ? JS_GetRuntime(cx) : nullptr), val_(cx ? JS_DupValue(cx, obj) : JS_UNDEFINED)
	{
	}

	/** @brief Frees the held reference if @ref release() was not already called. */
	~QjsCallbackRoot()
	{
		release(rt_);
	}

	QjsCallbackRoot(const QjsCallbackRoot&) = delete;
	QjsCallbackRoot& operator=(const QjsCallbackRoot&) = delete;

	/**
	 * @brief Releases the rooted JS value immediately (idempotent).
	 * @param rt Runtime owning the value, or null to use the stored runtime.
	 */
	void release(JSRuntime* rt = nullptr) noexcept
	{
		JSRuntime* targetRt = rt ? rt : rt_;
		JSValue val = val_;
		val_ = JS_UNDEFINED;
		cx_ = nullptr;
		rt_ = nullptr;
		if (targetRt != nullptr && !JS_IsUndefined(val)) {
			JS_FreeValueRT(targetRt, val);
		}
	}

	/**
	 * @brief Returns true while the JS object is still rooted.
	 * @return True if live.
	 */
	bool alive() const noexcept { return cx_ != nullptr && !JS_IsUndefined(val_); }

	/**
	 * @brief Returns the owning context (null after release).
	 * @return Context pointer.
	 */
	JSContext* context() const noexcept { return cx_; }

	/**
	 * @brief Returns the rooted value without transferring ownership.
	 * @return Borrowed `JSValueConst`.
	 */
	JSValueConst value() const noexcept { return val_; }

private:
	JSContext* cx_ = nullptr;
	JSRuntime* rt_ = nullptr;
	JSValue val_ = JS_UNDEFINED;
};

namespace detail {

template <typename... Args>
void invokeQjsCallbackProperty(JSContext* cx, JSValueConst target, const char* propertyName, Args&&... args)
{
	if (!JS_IsObject(target)) {
		return;
	}
	JSValue prop = JS_GetPropertyStr(cx, target, propertyName);
	if (JS_IsException(prop)) {
		return;
	}
	if (!JS_IsFunction(cx, prop)) {
		JS_FreeValue(cx, prop);
		return;
	}
	std::array<JSValue, sizeof...(Args) == 0 ? 1 : sizeof...(Args)> jsArgs{};
	for (auto& v : jsArgs) v = JS_UNDEFINED;
	if constexpr (sizeof...(Args) > 0) {
		std::size_t idx = 0;
		auto encode = [&](auto&& arg) {
			jsArgs[idx++] = QjsValueCodec<std::decay_t<decltype(arg)>>::toJs(cx, std::forward<decltype(arg)>(arg));
		};
		(encode(std::forward<Args>(args)), ...);
	}
	JSValue ret = JS_Call(cx, prop, target, static_cast<int>(sizeof...(Args)),
						  sizeof...(Args) == 0 ? nullptr : jsArgs.data());
	for (std::size_t i = 0; i < sizeof...(Args); ++i) {
		JS_FreeValue(cx, jsArgs[i]);
	}
	JS_FreeValue(cx, prop);
	if (JS_IsException(ret)) {
		JS_GetException(cx);
	} else {
		JS_FreeValue(cx, ret);
	}
}

} // namespace detail

/**
 * @brief Connects an `Elv::Util::Signal` to a JS callback property using a cycle-safe root.
 * @tparam SignalArgs Argument types emitted by @p signal.
 * @param cx Active QuickJS context.
 * @param jsObject JS wrapper object owning the callback property.
 * @param propertyName Name of the callback property (e.g. `"onChange"`).
 * @param signal C++ signal to observe.
 * @param holder Wrapper holder whose @ref ConnectionBag owns the subscription and root teardown.
 */
template <typename... SignalArgs>
void connectQjsSignal(JSContext* cx, JSValueConst jsObject, std::string propertyName,
					  Elv::Util::Signal<SignalArgs...>& signal, BindingHolderBase& holder)
{
	auto root = std::make_shared<QjsCallbackRoot>(cx, jsObject);
	auto conn = signal.connect([root, prop = std::move(propertyName)](SignalArgs... args) {
		if (!root || !root->alive()) {
			return;
		}
		try {
			detail::invokeQjsCallbackProperty(root->context(), root->value(), prop.c_str(),
											  std::forward<SignalArgs>(args)...);
		} catch (...) {
			(void)translateCurrentException(root->context());
		}
	});
	holder.connections().add(std::move(conn), [root]() { root->release(); });
}

/**
 * @brief Connects an `Elv::Util::Signal` to a JS callback property after projecting its arguments.
 * @tparam Projector Callable mapping `(SignalArgs...)` to a single projected JS argument or tuple.
 * @tparam SignalArgs Argument types emitted by @p signal.
 * @param cx Active QuickJS context.
 * @param jsObject JS wrapper object owning the callback property.
 * @param propertyName Name of the callback property (e.g. `"onChange"`).
 * @param signal C++ signal to observe.
 * @param projector Transformation callable dropping or reshaping signal arguments.
 * @param holder Wrapper holder whose @ref ConnectionBag owns the subscription and root teardown.
 */
template <typename Projector, typename... SignalArgs>
void connectProjectedQjsSignal(JSContext* cx, JSValueConst jsObject, std::string propertyName,
							   Elv::Util::Signal<SignalArgs...>& signal, Projector projector,
							   BindingHolderBase& holder)
{
	auto root = std::make_shared<QjsCallbackRoot>(cx, jsObject);
	auto conn = signal.connect([root, prop = std::move(propertyName), projector = std::move(projector)](SignalArgs... args) {
		if (!root || !root->alive()) {
			return;
		}
		try {
			detail::invokeQjsCallbackProperty(root->context(), root->value(), prop.c_str(),
											  projector(std::forward<SignalArgs>(args)...));
		} catch (...) {
			(void)translateCurrentException(root->context());
		}
	});
	holder.connections().add(std::move(conn), [root]() { root->release(); });
}

// ─── Direct QuickJS trampolines ──────────────────────────────────────────────

namespace detail {

template <typename... Args, std::size_t... Is>
auto decodeQjsArgsImpl(JSContext* cx, int argc, JSValueConst* argv, std::index_sequence<Is...>)
{
	(void)cx;
	(void)argc;
	(void)argv;
	return std::make_tuple(QjsValueCodec<std::decay_t<Args>>::fromJs(cx, argv[Is])...);
}

template <typename... Args, typename DefaultsTuple, std::size_t... Is>
auto decodeQjsArgsWithDefaultsImpl(JSContext* cx, int argc, JSValueConst* argv,
								   const DefaultsTuple& defaults, std::index_sequence<Is...>)
{
	constexpr std::size_t totalArgs = sizeof...(Args);
	constexpr std::size_t defaultCount = std::tuple_size_v<DefaultsTuple>;
	constexpr std::size_t requiredArgs = totalArgs - defaultCount;
	auto decodeOne = [&](auto indexConstant) {
		constexpr std::size_t I = decltype(indexConstant)::value;
		using ArgT = std::decay_t<std::tuple_element_t<I, std::tuple<Args...>>>;
		if (static_cast<std::size_t>(argc) > I && !JS_IsUndefined(argv[I])) {
			return QjsValueCodec<ArgT>::fromJs(cx, argv[I]);
		}
		if constexpr (I >= requiredArgs) {
			return static_cast<ArgT>(std::get<I - requiredArgs>(defaults));
		} else {
			throw std::invalid_argument("Missing required argument");
		}
	};
	return std::make_tuple(decodeOne(std::integral_constant<std::size_t, Is>{})...);
}

} // namespace detail

/**
 * @brief Direct-QuickJS trampoline for a free function with exact argument count.
 * @tparam LockPolicy Scoped lock policy acquired around the native invocation.
 * @tparam Ret Return type of @p fn.
 * @tparam Args Parameter types of @p fn.
 * @param cx Active QuickJS context.
 * @param argc Argument count passed by QuickJS.
 * @param argv Argument array passed by QuickJS.
 * @param fn Native function pointer to invoke.
 * @return Encoded JS return value, or `JS_EXCEPTION` on error.
 */
template <LockPolicyLike LockPolicy = NoLockPolicy, typename Ret, typename... Args>
JSValue qjsCallFunction(JSContext* cx, int argc, JSValueConst* argv, Ret (*fn)(Args...))
{
	if (argc != static_cast<int>(sizeof...(Args))) {
		return JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu, got %d)", sizeof...(Args), argc);
	}
	try {
		auto nativeArgs = detail::decodeQjsArgsImpl<Args...>(cx, argc, argv, std::index_sequence_for<Args...>{});
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		if constexpr (std::is_void_v<Ret>) {
			std::apply(fn, std::move(nativeArgs));
			return JS_UNDEFINED;
		} else {
			return QjsValueCodec<std::decay_t<Ret>>::toJs(cx, std::apply(fn, std::move(nativeArgs)));
		}
	} catch (...) {
		return translateCurrentException(cx);
	}
}

// noexcept function-pointer overload of qjsCallFunction.
template <LockPolicyLike LockPolicy = NoLockPolicy, typename Ret, typename... Args>
JSValue qjsCallFunction(JSContext* cx, int argc, JSValueConst* argv, Ret (*fn)(Args...) noexcept)
{
	return qjsCallFunction<LockPolicy>(cx, argc, argv, reinterpret_cast<Ret (*)(Args...)>(fn));
}

/**
 * @brief Direct-QuickJS trampoline for a free function with trailing default arguments.
 * @tparam LockPolicy Scoped lock policy acquired around the native invocation.
 * @tparam Ret Return type of @p fn.
 * @tparam Args Parameter types of @p fn.
 * @tparam Defaults Tuple of default values for the trailing parameters.
 * @param cx Active QuickJS context.
 * @param argc Argument count passed by QuickJS.
 * @param argv Argument array passed by QuickJS.
 * @param fn Native function pointer to invoke.
 * @param defaults Default values aligned to the tail of @p Args.
 * @return Encoded JS return value, or `JS_EXCEPTION` on error.
 */
template <LockPolicyLike LockPolicy = NoLockPolicy, typename Ret, typename... Args, typename... Defaults>
JSValue qjsCallFunctionWithDefaults(JSContext* cx, int argc, JSValueConst* argv,
									Ret (*fn)(Args...), const std::tuple<Defaults...>& defaults)
{
	static_assert(sizeof...(Defaults) <= sizeof...(Args), "Too many default arguments");
	constexpr std::size_t requiredArgs = sizeof...(Args) - sizeof...(Defaults);
	if (static_cast<std::size_t>(argc) < requiredArgs || static_cast<std::size_t>(argc) > sizeof...(Args)) {
		return JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu..%zu, got %d)",
								 requiredArgs, sizeof...(Args), argc);
	}
	try {
		auto nativeArgs = detail::decodeQjsArgsWithDefaultsImpl<Args...>(
			cx, argc, argv, defaults, std::index_sequence_for<Args...>{});
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		if constexpr (std::is_void_v<Ret>) {
			std::apply(fn, std::move(nativeArgs));
			return JS_UNDEFINED;
		} else {
			return QjsValueCodec<std::decay_t<Ret>>::toJs(cx, std::apply(fn, std::move(nativeArgs)));
		}
	} catch (...) {
		return translateCurrentException(cx);
	}
}

// noexcept function-pointer overload of qjsCallFunctionWithDefaults.
template <LockPolicyLike LockPolicy = NoLockPolicy, typename Ret, typename... Args, typename... Defaults>
JSValue qjsCallFunctionWithDefaults(JSContext* cx, int argc, JSValueConst* argv,
									Ret (*fn)(Args...) noexcept, const std::tuple<Defaults...>& defaults)
{
	return qjsCallFunctionWithDefaults<LockPolicy>(cx, argc, argv, reinterpret_cast<Ret (*)(Args...)>(fn), defaults);
}

/**
 * @brief Direct-QuickJS trampoline for a mutable or const member method on a @ref NativeHolder.
 * @tparam Holder Concrete holder type (`NativeHolder<T, Ownership>`).
 * @tparam LockPolicy Scoped lock policy acquired around the native invocation.
 * @tparam MethodPtr Member function pointer type.
 * @tparam Ret Return type.
 * @tparam Args Parameter types.
 * @param cx Active QuickJS context.
 * @param classId Expected QuickJS class ID.
 * @param thisVal Receiver value (`this`).
 * @param argc Argument count.
 * @param argv Argument array.
 * @param method Member function pointer to invoke.
 * @return Encoded JS return value, or `JS_EXCEPTION` on error.
 */
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename Ret, typename... Args, typename MethodPtr>
JSValue qjsCallMethodImpl(JSContext* cx, JSClassID classId, JSValueConst thisVal,
						  int argc, JSValueConst* argv, MethodPtr method)
{
	if (argc != static_cast<int>(sizeof...(Args))) {
		return JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu, got %d)", sizeof...(Args), argc);
	}
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		auto* native = holder->raw();
		auto nativeArgs = detail::decodeQjsArgsImpl<Args...>(cx, argc, argv, std::index_sequence_for<Args...>{});
		auto boundArgs = std::tuple_cat(std::make_tuple(native), std::move(nativeArgs));
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		if constexpr (std::is_void_v<Ret>) {
			std::apply(method, std::move(boundArgs));
			return JS_UNDEFINED;
		} else {
			return QjsValueCodec<std::decay_t<Ret>>::toJs(cx, std::apply(method, std::move(boundArgs)));
		}
	} catch (...) {
		return translateCurrentException(cx);
	}
}

/**
 * @brief Calls a non-const member method on a @ref NativeHolder.
 * @tparam Holder Concrete holder type.
 * @tparam LockPolicy Scoped lock policy.
 * @tparam T Native class type.
 * @tparam Ret Return type.
 * @tparam Args Parameter types.
 * @param cx Active QuickJS context.
 * @param classId Expected class ID.
 * @param thisVal Receiver value.
 * @param argc Argument count.
 * @param argv Argument array.
 * @param method Non-const member function pointer.
 * @return Encoded JS return value or `JS_EXCEPTION`.
 */
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args>
JSValue qjsCallMethod(JSContext* cx, JSClassID classId, JSValueConst thisVal,
					  int argc, JSValueConst* argv, Ret (T::*method)(Args...))
{
	return qjsCallMethodImpl<Holder, LockPolicy, Ret, Args...>(cx, classId, thisVal, argc, argv, method);
}

// Const member-function overload of qjsCallMethod.
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args>
JSValue qjsCallMethod(JSContext* cx, JSClassID classId, JSValueConst thisVal,
					  int argc, JSValueConst* argv, Ret (T::*method)(Args...) const)
{
	return qjsCallMethodImpl<Holder, LockPolicy, Ret, Args...>(cx, classId, thisVal, argc, argv, method);
}

// noexcept member-function overloads of qjsCallMethod.
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args>
JSValue qjsCallMethod(JSContext* cx, JSClassID classId, JSValueConst thisVal,
					  int argc, JSValueConst* argv, Ret (T::*method)(Args...) noexcept)
{
	return qjsCallMethodImpl<Holder, LockPolicy, Ret, Args...>(cx, classId, thisVal, argc, argv, method);
}

template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args>
JSValue qjsCallMethod(JSContext* cx, JSClassID classId, JSValueConst thisVal,
					  int argc, JSValueConst* argv, Ret (T::*method)(Args...) const noexcept)
{
	return qjsCallMethodImpl<Holder, LockPolicy, Ret, Args...>(cx, classId, thisVal, argc, argv, method);
}

/**
 * @brief Calls a member method with trailing default arguments on a @ref NativeHolder.
 * @tparam Holder Concrete holder type.
 * @tparam LockPolicy Scoped lock policy.
 * @tparam Ret Return type.
 * @tparam Args Parameter types.
 * @tparam Defaults Default value types for trailing parameters.
 * @tparam MethodPtr Member function pointer type.
 * @param cx Active QuickJS context.
 * @param classId Expected class ID.
 * @param thisVal Receiver value.
 * @param argc Argument count.
 * @param argv Argument array.
 * @param method Member function pointer.
 * @param defaults Default values aligned to the tail of @p Args.
 * @return Encoded JS return value or `JS_EXCEPTION`.
 */
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename Ret, typename... Args, typename... Defaults, typename MethodPtr>
JSValue qjsCallMethodWithDefaultsImpl(JSContext* cx, JSClassID classId, JSValueConst thisVal,
									  int argc, JSValueConst* argv, MethodPtr method,
									  const std::tuple<Defaults...>& defaults)
{
	static_assert(sizeof...(Defaults) <= sizeof...(Args), "Too many default arguments");
	constexpr std::size_t requiredArgs = sizeof...(Args) - sizeof...(Defaults);
	if (static_cast<std::size_t>(argc) < requiredArgs || static_cast<std::size_t>(argc) > sizeof...(Args)) {
		return JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu..%zu, got %d)",
								 requiredArgs, sizeof...(Args), argc);
	}
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		auto* native = holder->raw();
		auto nativeArgs = detail::decodeQjsArgsWithDefaultsImpl<Args...>(
			cx, argc, argv, defaults, std::index_sequence_for<Args...>{});
		auto boundArgs = std::tuple_cat(std::make_tuple(native), std::move(nativeArgs));
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		if constexpr (std::is_void_v<Ret>) {
			std::apply(method, std::move(boundArgs));
			return JS_UNDEFINED;
		} else {
			return QjsValueCodec<std::decay_t<Ret>>::toJs(cx, std::apply(method, std::move(boundArgs)));
		}
	} catch (...) {
		return translateCurrentException(cx);
	}
}

/**
 * @brief Calls a non-const member method with trailing defaults on a @ref NativeHolder.
 * @tparam Holder Concrete holder type.
 * @tparam LockPolicy Scoped lock policy.
 * @tparam T Native class type.
 * @tparam Ret Return type.
 * @tparam Args Parameter types.
 * @tparam Defaults Default value types.
 * @param cx Active QuickJS context.
 * @param classId Expected class ID.
 * @param thisVal Receiver value.
 * @param argc Argument count.
 * @param argv Argument array.
 * @param method Non-const member function pointer.
 * @param defaults Default values aligned to the tail of @p Args.
 * @return Encoded JS return value or `JS_EXCEPTION`.
 */
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args, typename... Defaults>
JSValue qjsCallMethodWithDefaults(JSContext* cx, JSClassID classId, JSValueConst thisVal,
								  int argc, JSValueConst* argv, Ret (T::*method)(Args...),
								  const std::tuple<Defaults...>& defaults)
{
	return qjsCallMethodWithDefaultsImpl<Holder, LockPolicy, Ret, Args...>(
		cx, classId, thisVal, argc, argv, method, defaults);
}

// Const member-function overload of qjsCallMethodWithDefaults.
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args, typename... Defaults>
JSValue qjsCallMethodWithDefaults(JSContext* cx, JSClassID classId, JSValueConst thisVal,
								  int argc, JSValueConst* argv, Ret (T::*method)(Args...) const,
								  const std::tuple<Defaults...>& defaults)
{
	return qjsCallMethodWithDefaultsImpl<Holder, LockPolicy, Ret, Args...>(
		cx, classId, thisVal, argc, argv, method, defaults);
}

// noexcept member-function overloads of qjsCallMethodWithDefaults.
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args, typename... Defaults>
JSValue qjsCallMethodWithDefaults(JSContext* cx, JSClassID classId, JSValueConst thisVal,
								  int argc, JSValueConst* argv, Ret (T::*method)(Args...) noexcept,
								  const std::tuple<Defaults...>& defaults)
{
	return qjsCallMethodWithDefaultsImpl<Holder, LockPolicy, Ret, Args...>(
		cx, classId, thisVal, argc, argv, method, defaults);
}

template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args, typename... Defaults>
JSValue qjsCallMethodWithDefaults(JSContext* cx, JSClassID classId, JSValueConst thisVal,
								  int argc, JSValueConst* argv, Ret (T::*method)(Args...) const noexcept,
								  const std::tuple<Defaults...>& defaults)
{
	return qjsCallMethodWithDefaultsImpl<Holder, LockPolicy, Ret, Args...>(
		cx, classId, thisVal, argc, argv, method, defaults);
}

/**
 * @brief Calls a const property getter method on a @ref NativeHolder.
 * @tparam Holder Concrete holder type.
 * @tparam LockPolicy Scoped lock policy.
 * @tparam T Native class type.
 * @tparam Ret Property type.
 * @param cx Active QuickJS context.
 * @param classId Expected class ID.
 * @param thisVal Receiver value.
 * @param getter Const getter member pointer.
 * @return Encoded property value or `JS_EXCEPTION`.
 */
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret>
JSValue qjsCallGetter(JSContext* cx, JSClassID classId, JSValueConst thisVal, Ret (T::*getter)() const)
{
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		return QjsValueCodec<std::decay_t<Ret>>::toJs(cx, (holder->raw()->*getter)());
	} catch (...) {
		return translateCurrentException(cx);
	}
}

// Non-const and noexcept member-function overloads of qjsCallGetter.
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret>
JSValue qjsCallGetter(JSContext* cx, JSClassID classId, JSValueConst thisVal, Ret (T::*getter)())
{
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		return QjsValueCodec<std::decay_t<Ret>>::toJs(cx, (holder->raw()->*getter)());
	} catch (...) {
		return translateCurrentException(cx);
	}
}

template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret>
JSValue qjsCallGetter(JSContext* cx, JSClassID classId, JSValueConst thisVal, Ret (T::*getter)() const noexcept)
{
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		return QjsValueCodec<std::decay_t<Ret>>::toJs(cx, (holder->raw()->*getter)());
	} catch (...) {
		return translateCurrentException(cx);
	}
}

template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret>
JSValue qjsCallGetter(JSContext* cx, JSClassID classId, JSValueConst thisVal, Ret (T::*getter)() noexcept)
{
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		return QjsValueCodec<std::decay_t<Ret>>::toJs(cx, (holder->raw()->*getter)());
	} catch (...) {
		return translateCurrentException(cx);
	}
}

/**
 * @brief Reads a data member property on a @ref NativeHolder.
 * @tparam Holder Concrete holder type.
 * @tparam LockPolicy Scoped lock policy.
 * @tparam T Native class type.
 * @tparam Field Field type.
 * @param cx Active QuickJS context.
 * @param classId Expected class ID.
 * @param thisVal Receiver value.
 * @param field Data member pointer.
 * @return Encoded field value or `JS_EXCEPTION`.
 */
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Field>
	requires (!std::is_member_function_pointer_v<Field T::*>)
JSValue qjsCallGetter(JSContext* cx, JSClassID classId, JSValueConst thisVal, Field T::*field)
{
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		return QjsValueCodec<std::decay_t<Field>>::toJs(cx, holder->raw()->*field);
	} catch (...) {
		return translateCurrentException(cx);
	}
}

/**
 * @brief Calls a property setter method on a @ref NativeHolder.
 * @tparam Holder Concrete holder type.
 * @tparam LockPolicy Scoped lock policy.
 * @tparam T Native class type.
 * @tparam Arg Setter parameter type.
 * @param cx Active QuickJS context.
 * @param classId Expected class ID.
 * @param thisVal Receiver value.
 * @param val Assigned JS value.
 * @param setter Setter member pointer.
 * @return `JS_UNDEFINED` on success or `JS_EXCEPTION` on error.
 */
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Arg>
JSValue qjsCallSetter(JSContext* cx, JSClassID classId, JSValueConst thisVal, JSValueConst val,
					  void (T::*setter)(Arg))
{
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		auto nativeArg = QjsValueCodec<std::decay_t<Arg>>::fromJs(cx, val);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		(holder->raw()->*setter)(std::move(nativeArg));
		return JS_UNDEFINED;
	} catch (...) {
		return translateCurrentException(cx);
	}
}

// noexcept member-function overload of qjsCallSetter.
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Arg>
JSValue qjsCallSetter(JSContext* cx, JSClassID classId, JSValueConst thisVal, JSValueConst val,
					  void (T::*setter)(Arg) noexcept)
{
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		auto nativeArg = QjsValueCodec<std::decay_t<Arg>>::fromJs(cx, val);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		(holder->raw()->*setter)(std::move(nativeArg));
		return JS_UNDEFINED;
	} catch (...) {
		return translateCurrentException(cx);
	}
}

/**
 * @brief Writes a data member property on a @ref NativeHolder.
 * @tparam Holder Concrete holder type.
 * @tparam LockPolicy Scoped lock policy.
 * @tparam T Native class type.
 * @tparam Field Field type.
 * @param cx Active QuickJS context.
 * @param classId Expected class ID.
 * @param thisVal Receiver value.
 * @param val Assigned JS value.
 * @param field Data member pointer.
 * @return `JS_UNDEFINED` on success or `JS_EXCEPTION` on error.
 */
template <typename Holder, LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Field>
	requires (!std::is_member_function_pointer_v<Field T::*>)
JSValue qjsCallSetter(JSContext* cx, JSClassID classId, JSValueConst thisVal, JSValueConst val,
					  Field T::*field)
{
	try {
		Holder* holder = requireHolder<Holder>(cx, classId, thisVal);
		auto nativeArg = QjsValueCodec<std::decay_t<Field>>::fromJs(cx, val);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		holder->raw()->*field = std::move(nativeArg);
		return JS_UNDEFINED;
	} catch (...) {
		return translateCurrentException(cx);
	}
}

/**
 * @brief Optional customization hooks invoked by generated `ScriptingGen` QuickJS classes.
 *
 * Specialize for a host handle type @p T to provide any subset of:
 * - `static void onRegistered(JSContext*, JSClassID)`
 * - `static void onPrototypeCreated(JSContext*, JSValueConst proto, JSClassID)`
 * - `static void onCreated(JSContext*, JSValueConst obj, Holder& holder, int argc, JSValueConst* argv)`
 *
 * @tparam T Wrapped C++ host handle type.
 */
template <typename T>
struct QjsClassHooks {};

/** @brief Invokes `QjsClassHooks<T>::onRegistered` when specialized. */
template <typename T>
inline void invokeQjsHookOnRegistered(JSContext* cx, JSClassID classId)
{
	if constexpr (requires { QjsClassHooks<T>::onRegistered(cx, classId); }) {
		QjsClassHooks<T>::onRegistered(cx, classId);
	} else {
		(void)cx;
		(void)classId;
	}
}

/** @brief Invokes `QjsClassHooks<T>::onPrototypeCreated` when specialized. */
template <typename T>
inline void invokeQjsHookOnPrototypeCreated(JSContext* cx, JSValueConst proto, JSClassID classId)
{
	if constexpr (requires { QjsClassHooks<T>::onPrototypeCreated(cx, proto, classId); }) {
		QjsClassHooks<T>::onPrototypeCreated(cx, proto, classId);
	} else {
		(void)cx;
		(void)proto;
		(void)classId;
	}
}

/** @brief Invokes `QjsClassHooks<T>::onCreated` when specialized. */
template <typename T, typename Holder>
inline void invokeQjsHookOnCreated(JSContext* cx, JSValueConst obj, Holder& holder,
								   int argc, JSValueConst* argv)
{
	if constexpr (requires { QjsClassHooks<T>::onCreated(cx, obj, holder, argc, argv); }) {
		QjsClassHooks<T>::onCreated(cx, obj, holder, argc, argv);
	} else {
		(void)cx;
		(void)obj;
		(void)holder;
		(void)argc;
		(void)argv;
	}
}

} // namespace Mh::Scripting::Qjs

#endif // MH_SCRIPTING_QUICKJS_JSBINDINGRUNTIME_HPP
