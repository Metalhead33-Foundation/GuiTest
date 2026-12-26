#ifndef MH_SCRIPTING_QUICKJS_JSUTIL_HPP
#define MH_SCRIPTING_QUICKJS_JSUTIL_HPP
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/QuickJS/Compat/JsCompat.hpp>
#include <Scripting/QuickJS/JsBindingCommon.hpp>
#include <concepts>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <variant>
#include <vector>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <set>
#include <functional>
#include <memory>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <Elvavena/Util/Containers/ElvIntegralIterator.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <Elvavena/Util/Containers/ElvContainerBasic.hpp>

namespace JS {

using Mh::Scripting::AnyScopedConnection;
using Mh::Scripting::ConnectionBag;
using Mh::Scripting::EnumDescriptor;
using Mh::Scripting::EnumEntry;
using Mh::Scripting::EnumTraits;
using Mh::Scripting::FlagEntry;
using Mh::Scripting::FlagsDescriptor;
using Mh::Scripting::FlagsTraits;
using Mh::Scripting::LockPolicyLike;
using Mh::Scripting::NoLockPolicy;

/**
 * @brief Translates the active C++ exception into a typed QuickJS exception.
 * @param cx Active QuickJS context.
 * @return Always `JS_EXCEPTION`.
 */
MH_SCRIPTING_API JSValue translateCurrentExceptionToJs(JSContext* cx) noexcept;

MH_SCRIPTING_API std::string JsToNativeString(JSContext* cx, JSString* jsstring);

struct MH_SCRIPTING_API ClassCreator {
	/** @brief Registers the instance so shutdown can drop its prototype root. */
	ClassCreator();
	/** @brief Unregisters the instance. */
	~ClassCreator();
	ClassCreator(const ClassCreator&) = delete;
	ClassCreator& operator=(const ClassCreator&) = delete;

	JSClassOps ops;
	JSClass protoClass;
	std::string name;
	JSNative constructor;
	unsigned nargs;
	/**
	 * @brief The class prototype, rooted for the lifetime of the session.
	 *
	 * A creator is a file-static object in every wrapper translation unit, so this
	 * `RootedObject` would be destroyed *after* `JS_ShutDown()` - at which point
	 * unrooting touches a runtime that no longer exists (glibc reports the resulting
	 * heap damage as "corrupted double-linked list"). @ref clearAllClassPrototypes()
	 * exists so the sandbox can drop every root while the runtime is still alive.
	 */
	std::unique_ptr<JS::RootedObject> prototype;
	std::vector<JSPropertySpec> ps;
	std::vector<JSFunctionSpec> fs;
	std::vector<JSPropertySpec> static_ps;
	std::vector<JSFunctionSpec> static_fs;
	JSObject* registerToJS(JSContext* cx, JS::HandleObject obj);
	JSObject* registerToJS(JSContext* cx, JS::HandleObject obj, JS::HandleObject prototype);
};

/**
 * @brief Drops the prototype root of every live @ref ClassCreator.
 *
 * Must be called while the JS runtime is still usable (i.e. before `JS_ShutDown()`,
 * which `JS::Core::shutdownJs()` does). After it, the creators describe classes whose
 * context is gone; a later `registerToJS()` would re-root against a fresh context.
 */
MH_SCRIPTING_API void clearAllClassPrototypes();

typedef std::function<bool(JSContext* cx, unsigned argc, JS::Value* vp)> JSNativeFunctionWrapper;
MH_SCRIPTING_API bool executeJSNative(const JSNativeFunctionWrapper& fun, JSContext* cx, unsigned argc, JS::Value* vp);

/**
 * @brief Stores a native object in a reserved slot of its JavaScript wrapper.
 * @tparam T Native type the wrapper owns.
 * @param obj Wrapper object; its class must have at least @p slot + 1 reserved slots.
 * @param native Heap allocation that @ref finalizeNative will delete; may be null.
 * @param slot Reserved slot to write.
 *
 * A wrapper declares `JSCLASS_HAS_RESERVED_SLOTS(n)` and keeps its native half in
 * slot 0 as a private pointer whose static type the class itself names. There is no
 * runtime type tag, no global id table and no `shared_ptr<void>` round-trip: the
 * class's own finalizer knows exactly what to delete.
 */
template <typename T>
void setNativePointer(JSObject* obj, T* native, std::size_t slot = 0)
{
	JS_SetReservedSlot(obj, slot, JS::PrivateValue(static_cast<void*>(native)));
}

/**
 * @brief Reads back a pointer stored by @ref setNativePointer.
 * @tparam T Native type the wrapper owns.
 * @param obj Wrapper object; may be null, in which case null is returned.
 * @param slot Reserved slot to read.
 * @return The stored pointer, or null when the slot is empty.
 */
template <typename T>
T* getNativePointer(JSObject* obj, std::size_t slot = 0)
{
	if (!obj) return nullptr;
	return static_cast<T*>(JS::GetMaybePtrFromReservedSlot<void>(obj, slot));
}

/**
 * @brief Reads a `std::shared_ptr<T>` stored by `setNativePointer(obj, new std::shared_ptr<T>(...))`.
 * @tparam T Native type owned via shared pointer.
 * @param obj Wrapper object; may be null.
 * @param slot Reserved slot containing the `std::shared_ptr<T>*`.
 * @return Copy of the shared pointer, or empty when absent or released.
 */
template <typename T>
std::shared_ptr<T> getSharedNativePointer(JSObject* obj, std::size_t slot = 0)
{
	auto* holder = getNativePointer<std::shared_ptr<T>>(obj, slot);
	return holder ? *holder : std::shared_ptr<T>{};
}

/**
 * @brief Finalizer for a wrapper class that owns a `new`-allocated native object.
 * @tparam T Native type; `delete` must be able to release it.
 * @param gcx Unused GC context.
 * @param obj Wrapper being collected; null is tolerated.
 * @warning A class that mutates engine state from its finalizer (a mixer, an I/O
 *          device, a GUI scene) must **not** set `JSCLASS_BACKGROUND_FINALIZE`:
 *          background finalization runs on a GC helper thread and would race the
 *          audio callback or the resource factory.
 */
template <typename T>
void finalizeNative(JS::GCContext* gcx, JSObject* obj)
{
	(void)gcx;
	if (!obj) return;
	delete getNativePointer<T>(obj, 0);
}

// Other wrappers
namespace detail {

template <typename T>
struct is_basic_string : std::false_type {};
template <typename CharT, typename Traits, typename Alloc>
struct is_basic_string<std::basic_string<CharT, Traits, Alloc>> : std::true_type {};

template <typename T>
struct is_basic_string_view : std::false_type {};
template <typename CharT, typename Traits>
struct is_basic_string_view<std::basic_string_view<CharT, Traits>> : std::true_type {};

template <typename T>
inline constexpr bool is_string_like_v = is_basic_string<T>::value || is_basic_string_view<T>::value;

// Distinguishes std::set / std::unordered_set from SequentialContainer (std::list, std::deque)
template <typename T>
concept SetLike = Elv::Util::ContainerCommon<T> &&
				  !Elv::Util::VectorLike<T> &&
				  !Elv::Util::MapLike<T> &&
				  requires(T container, const typename T::value_type& value) {
					  typename T::key_type;
					  requires std::same_as<typename T::key_type, typename T::value_type>;
					  { container.insert(value) } -> std::same_as<std::pair<typename T::iterator, bool>>;
					  { container.contains(value) } -> std::same_as<bool>;
				  };

template <typename CharT>
JSString* createJSString(JSContext* cx, const CharT* data, size_t size) {
	if constexpr (sizeof(CharT) == 1) {
		JS::UTF8Chars uchars(reinterpret_cast<const char*>(data), size);
		return JS_NewStringCopyUTF8N(cx, uchars);
	} else if constexpr (sizeof(CharT) == 2) {
		return JS_NewUCStringCopyN(cx, reinterpret_cast<const char16_t*>(data), size);
	} else {
		// Fallback for 32-bit wchar_t / char32_t -> UTF-16
		std::u16string utf16;
		utf16.reserve(size);
		for (size_t i = 0; i < size; ++i) {
			uint32_t cp = static_cast<uint32_t>(data[i]);
			if (cp <= 0xFFFF) {
				utf16.push_back(static_cast<char16_t>(cp));
			} else {
				cp -= 0x10000;
				utf16.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
				utf16.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
			}
		}
		return JS_NewUCStringCopyN(cx, utf16.data(), utf16.size());
	}
}

template <typename CharT, typename Traits, typename Alloc = std::allocator<CharT>>
std::basic_string<CharT, Traits, Alloc> jsStringToNative(JSContext* cx, JSString* str) {
	if constexpr (std::is_same_v<CharT, char> && std::is_same_v<Traits, std::char_traits<char>>) {
		auto native = JsToNativeString(cx, str);
		return std::basic_string<CharT, Traits, Alloc>(native.begin(), native.end());
	} else {
		std::string utf8 = JsToNativeString(cx, str);
		std::basic_string<CharT, Traits, Alloc> result;
		result.reserve(utf8.size());
		for (unsigned char c : utf8) {
			result.push_back(static_cast<CharT>(c));
		}
		return result;
	}
}

} // namespace detail

// Primary template
template <typename T>
struct ReturnValueWrapper {
	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const T& value) {
		(void)cx;
		(void)value;
		rval.setUndefined();
	}
	static T fromValue(JSContext* cx, JS::HandleValue arg) {
		(void)cx;
		(void)arg;
		throw std::runtime_error("Unsupported type in ReturnValueWrapper!");
	}
};

// std::optional<T>
template <typename T>
struct ReturnValueWrapper<std::optional<T>> {
	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const std::optional<T>& value) {
		if (!value.has_value()) {
			rval.setNull();
			return;
		}
		ReturnValueWrapper<std::decay_t<T>>::setReturnValue(cx, rval, *value);
	}

	static std::optional<T> fromValue(JSContext* cx, JS::HandleValue arg) {
		if (arg.isNullOrUndefined()) {
			return std::nullopt;
		}
		return ReturnValueWrapper<std::decay_t<T>>::fromValue(cx, arg);
	}
};

// Custom Elv::Util types
template <typename T>
struct ReturnValueWrapper<Elv::Util::IntegralIterable<T>> {
	static void setReturnValue(JSContext*, JS::MutableHandleValue rval, const Elv::Util::IntegralIterable<T>& value) {
		rval.setInt32(static_cast<int32_t>(value.var));
	}
	static Elv::Util::IntegralIterable<T> fromValue(JSContext*, JS::HandleValue arg) {
		return Elv::Util::IntegralIterable<T>(static_cast<T>(arg.toInt32()));
	}
};

template <typename T>
struct ReturnValueWrapper<Elv::Util::IntegralIterator<T>> {
	static void setReturnValue(JSContext*, JS::MutableHandleValue rval, const Elv::Util::IntegralIterator<T>& value) {
		rval.setInt32(static_cast<int32_t>(value.var));
	}
	static Elv::Util::IntegralIterator<T> fromValue(JSContext*, JS::HandleValue arg) {
		return Elv::Util::IntegralIterator<T>(static_cast<T>(arg.toInt32()));
	}
};

// Primitives
template <>
struct ReturnValueWrapper<bool> {
	static void setReturnValue(JSContext*, JS::MutableHandleValue rval, bool value) {
		rval.setBoolean(value);
	}
	static bool fromValue(JSContext*, JS::HandleValue arg) {
		return arg.toBoolean();
	}
};

template <>
struct ReturnValueWrapper<std::nullptr_t> {
	static void setReturnValue(JSContext*, JS::MutableHandleValue rval, std::nullptr_t) {
		rval.setNull();
	}
	static std::nullptr_t fromValue(JSContext*, JS::HandleValue) {
		return nullptr;
	}
};

template <>
struct ReturnValueWrapper<std::monostate> {
	static void setReturnValue(JSContext*, JS::MutableHandleValue rval, std::monostate) {
		rval.setNull();
	}
	static std::nullptr_t fromValue(JSContext*, JS::HandleValue) {
		return nullptr;
	}
};

template <>
struct ReturnValueWrapper<std::nullopt_t> {
	static void setReturnValue(JSContext*, JS::MutableHandleValue rval, std::nullopt_t) {
		rval.setNull();
	}
	static std::nullptr_t fromValue(JSContext*, JS::HandleValue) {
		return nullptr;
	}
};

template <std::integral T>
	requires (!std::same_as<T, bool>)
struct ReturnValueWrapper<T> {
	static void setReturnValue(JSContext*, JS::MutableHandleValue rval, T value) {
		if constexpr (sizeof(T) < 4 || (sizeof(T) == 4 && std::is_signed_v<T>)) {
			rval.setInt32(static_cast<int32_t>(value));
		} else if constexpr (sizeof(T) == 4 && std::is_unsigned_v<T>) {
			rval.setNumber(static_cast<uint32_t>(value));
		} else {
			rval.setNumber(static_cast<double>(value));
		}
	}

	static T fromValue(JSContext*, JS::HandleValue arg) {
		if constexpr (sizeof(T) < 4 || (sizeof(T) == 4 && std::is_signed_v<T>)) {
			return static_cast<T>(arg.toInt32());
		} else {
			return static_cast<T>(arg.toNumber());
		}
	}
};

template <std::floating_point T>
struct ReturnValueWrapper<T> {
	static void setReturnValue(JSContext*, JS::MutableHandleValue rval, T value) {
		rval.setDouble(static_cast<double>(value));
	}
	static T fromValue(JSContext*, JS::HandleValue arg) {
		return static_cast<T>(arg.toDouble());
	}
};

// Generic std::basic_string
template <typename CharT, typename Traits, typename Allocator>
struct ReturnValueWrapper<std::basic_string<CharT, Traits, Allocator>> {
	using DataType = std::basic_string<CharT, Traits, Allocator>;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const DataType& value) {
		JS::RootedString rstr(cx, detail::createJSString(cx, value.data(), value.size()));
		rval.setString(rstr);
	}

	static DataType fromValue(JSContext* cx, JS::HandleValue arg) {
		return detail::jsStringToNative<CharT, Traits, Allocator>(cx, arg.toString());
	}
};

// Generic std::basic_string_view
template <typename CharT, typename Traits>
struct ReturnValueWrapper<std::basic_string_view<CharT, Traits>> {
	using ViewType = std::basic_string_view<CharT, Traits>;
	using OwnedType = std::basic_string<CharT, Traits>;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, ViewType value) {
		JS::RootedString rstr(cx, detail::createJSString(cx, value.data(), value.size()));
		rval.setString(rstr);
	}

	// Returns an owning basic_string (implicitly convertible to basic_string_view)
	// so the underlying JS string data cannot dangle after GC.
	static OwnedType fromValue(JSContext* cx, JS::HandleValue arg) {
		return detail::jsStringToNative<CharT, Traits>(cx, arg.toString());
	}
};

// Fixed-size std::array
template <typename T, size_t Size>
struct ReturnValueWrapper<std::array<T, Size>> {
	using DataType = std::array<T, Size>;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const DataType& value) {
		JS::RootedObject robj(cx, JS::NewArrayObject(cx, Size));
		for (size_t i = 0; i < Size; ++i) {
			JS::RootedValue elem(cx);
			ReturnValueWrapper<std::decay_t<T>>::setReturnValue(cx, &elem, value[i]);
			JS_SetElement(cx, robj, i, elem);
		}
		rval.setObjectOrNull(robj);
	}

	static DataType fromValue(JSContext* cx, JS::HandleValue arg) {
		bool isArray = false;
		JS::IsArrayObject(cx, arg, &isArray);
		if (!isArray) {
			throw std::runtime_error("Argument is not an array!");
		}

		JS::RootedObject jsArray(cx, &arg.toObject());
		DataType nativeData{};
		for (size_t i = 0; i < Size; ++i) {
			JS::RootedValue elem(cx);
			JS_GetElement(cx, jsArray, i, &elem);
			nativeData[i] = ReturnValueWrapper<std::decay_t<T>>::fromValue(cx, elem);
		}
		return nativeData;
	}
};

// Concept-constrained VectorLike containers (std::vector, custom random-access vectors, etc.)
template <Elv::Util::VectorLike T>
	requires (!detail::is_string_like_v<T>)
struct ReturnValueWrapper<T> {
	using ValueType = typename T::value_type;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const T& value) {
		JS::RootedObject robj(cx, JS::NewArrayObject(cx, value.size()));
		for (size_t i = 0; i < value.size(); ++i) {
			JS::RootedValue elem(cx);
			ReturnValueWrapper<std::decay_t<ValueType>>::setReturnValue(cx, &elem, value[i]);
			JS_SetElement(cx, robj, i, elem);
		}
		rval.setObjectOrNull(robj);
	}

	static T fromValue(JSContext* cx, JS::HandleValue arg) {
		bool isArray = false;
		JS::IsArrayObject(cx, arg, &isArray);
		if (!isArray) {
			throw std::runtime_error("Argument is not an array!");
		}

		JS::RootedObject jsArray(cx, &arg.toObject());
		uint32_t jsArrLength = 0;
		JS::GetArrayLength(cx, jsArray, &jsArrLength);

		T nativeData;
		nativeData.reserve(jsArrLength);
		for (uint32_t i = 0; i < jsArrLength; ++i) {
			JS::RootedValue elem(cx);
			JS_GetElement(cx, jsArray, i, &elem);
			nativeData.push_back(ReturnValueWrapper<std::decay_t<ValueType>>::fromValue(cx, elem));
		}
		return nativeData;
	}
};

// Concept-constrained SequentialContainer (std::list, std::deque, etc.)
template <Elv::Util::SequentialContainer T>
	requires (!detail::SetLike<T> && !detail::is_string_like_v<T>)
struct ReturnValueWrapper<T> {
	using ValueType = typename T::value_type;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const T& value) {
		JS::RootedObject robj(cx, JS::NewArrayObject(cx, value.size()));
		size_t i = 0;
		for (const auto& item : value) {
			JS::RootedValue elem(cx);
			ReturnValueWrapper<std::decay_t<ValueType>>::setReturnValue(cx, &elem, item);
			JS_SetElement(cx, robj, i++, elem);
		}
		rval.setObjectOrNull(robj);
	}

	static T fromValue(JSContext* cx, JS::HandleValue arg) {
		bool isArray = false;
		JS::IsArrayObject(cx, arg, &isArray);
		if (!isArray) {
			throw std::runtime_error("Argument is not an array!");
		}

		JS::RootedObject jsArray(cx, &arg.toObject());
		uint32_t jsArrLength = 0;
		JS::GetArrayLength(cx, jsArray, &jsArrLength);

		T nativeData;
		for (uint32_t i = 0; i < jsArrLength; ++i) {
			JS::RootedValue elem(cx);
			JS_GetElement(cx, jsArray, i, &elem);
			nativeData.insert(nativeData.end(), ReturnValueWrapper<std::decay_t<ValueType>>::fromValue(cx, elem));
		}
		return nativeData;
	}
};

// Concept-constrained SetLike containers (std::set, std::unordered_set, etc.)
template <detail::SetLike T>
struct ReturnValueWrapper<T> {
	using KeyType = typename T::key_type;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const T& value) {
		JS::RootedObject robj(cx, JS::NewSetObject(cx));
		for (const auto& item : value) {
			JS::RootedValue elem(cx);
			ReturnValueWrapper<std::decay_t<KeyType>>::setReturnValue(cx, &elem, item);
			JS::SetAdd(cx, robj, elem);
		}
		rval.setObjectOrNull(robj);
	}

	static T fromValue(JSContext* cx, JS::HandleValue arg) {
		if (!arg.isObject()) {
			throw std::runtime_error("Argument is not a Set object!");
		}

		bool isSet = false;
		JS::RootedObject jsSet(cx, &arg.toObject());
		JS::IsSetObject(cx, jsSet, &isSet);
		if (!isSet) {
			throw std::runtime_error("Argument is not a Set!");
		}

		JS::RootedValue keysVal(cx);
		JS::SetKeys(cx, jsSet, &keysVal);
		JS::RootedObject keysObj(cx, &keysVal.toObject());

		uint32_t length = 0;
		JS::GetArrayLength(cx, keysObj, &length);

		T nativeData;
		for (uint32_t i = 0; i < length; ++i) {
			JS::RootedValue elem(cx);
			JS_GetElement(cx, keysObj, i, &elem);
			nativeData.insert(ReturnValueWrapper<std::decay_t<KeyType>>::fromValue(cx, elem));
		}
		return nativeData;
	}
};

// Concept-constrained MapLike containers (std::map, std::unordered_map, etc.)
template <Elv::Util::MapLike T>
struct ReturnValueWrapper<T> {
	using KeyType = typename T::key_type;
	using MappedType = typename T::mapped_type;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const T& value) {
		JS::RootedObject robj(cx, JS::NewMapObject(cx));
		for (const auto& [k, v] : value) {
			JS::RootedValue jsKey(cx);
			JS::RootedValue jsVal(cx);
			ReturnValueWrapper<std::decay_t<KeyType>>::setReturnValue(cx, &jsKey, k);
			ReturnValueWrapper<std::decay_t<MappedType>>::setReturnValue(cx, &jsVal, v);
			JS::MapSet(cx, robj, jsKey, jsVal);
		}
		rval.setObjectOrNull(robj);
	}

	static T fromValue(JSContext* cx, JS::HandleValue arg) {
		if (!arg.isObject()) {
			throw std::runtime_error("Argument is not a Map object!");
		}

		bool isMap = false;
		JS::RootedObject jsMap(cx, &arg.toObject());
		JS::IsMapObject(cx, jsMap, &isMap);
		if (!isMap) {
			throw std::runtime_error("Argument is not a Map!");
		}

		JS::RootedValue keysVal(cx);
		if (!JS::MapKeys(cx, jsMap, &keysVal)) {
			throw std::runtime_error("Failed to get keys from the Map");
		}

		JS::RootedObject keysObj(cx, &keysVal.toObject());
		uint32_t mapSize = JS::MapSize(cx, jsMap);

		T nativeData;
		for (uint32_t i = 0; i < mapSize; ++i) {
			JS::RootedValue jsKey(cx);
			JS::RootedValue jsVal(cx);
			JS_GetElement(cx, keysObj, i, &jsKey);
			JS::MapGet(cx, jsMap, jsKey, &jsVal);

			KeyType nativeKey = ReturnValueWrapper<std::decay_t<KeyType>>::fromValue(cx, jsKey);
			MappedType nativeValue = ReturnValueWrapper<std::decay_t<MappedType>>::fromValue(cx, jsVal);
			nativeData.emplace(std::move(nativeKey), std::move(nativeValue));
		}
		return nativeData;
	}
};

// Enum descriptor helpers and opt-in ReturnValueWrapper
template <typename E>
void setEnumReturnValue(JSContext* cx, JS::MutableHandleValue rval, E value, const EnumDescriptor<E>& desc) {
	const std::string_view name = desc.toString(value);
	JS::RootedString rstr(cx, detail::createJSString(cx, name.data(), name.size()));
	rval.setString(rstr);
}

template <typename E>
E enumFromValue(JSContext* cx, JS::HandleValue arg, const EnumDescriptor<E>& desc) {
	if (arg.isString()) {
		return desc.fromString(JsToNativeString(cx, arg.toString()));
	}
	if (arg.isNumber()) {
		return desc.fromInteger(static_cast<std::int64_t>(arg.toNumber()));
	}
	throw std::invalid_argument(std::string("Expected string or integer for ") + desc.typeName);
}

template <typename E>
void setFlagsReturnValue(JSContext* cx, JS::MutableHandleValue rval, E value, const FlagsDescriptor<E>& desc) {
	(void)cx;
	(void)desc;
	rval.setNumber(static_cast<double>(FlagsDescriptor<E>::toMask(value)));
}

template <typename E>
E flagsFromValue(JSContext* cx, JS::HandleValue arg, const FlagsDescriptor<E>& desc) {
	if (arg.isNumber()) {
		const double raw = arg.toNumber();
		if (raw < 0.0) {
			throw std::invalid_argument(std::string("Negative bitmask for ") + desc.typeName);
		}
		return FlagsDescriptor<E>::fromMask(static_cast<std::uint64_t>(raw));
	}
	bool isArray = false;
	if (arg.isObject() && JS::IsArrayObject(cx, arg, &isArray) && isArray) {
		const auto names = ReturnValueWrapper<std::vector<std::string>>::fromValue(cx, arg);
		return desc.fromNames(names);
	}
	throw std::invalid_argument(std::string("Expected bitmask number or string array for ") + desc.typeName);
}

template <typename E>
	requires (std::is_enum_v<E> && EnumTraits<E>::enabled)
struct ReturnValueWrapper<E> {
	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, E value) {
		setEnumReturnValue(cx, rval, value, EnumTraits<E>::descriptor());
	}
	static E fromValue(JSContext* cx, JS::HandleValue arg) {
		return enumFromValue(cx, arg, EnumTraits<E>::descriptor());
	}
};

template <typename E>
	requires ((std::is_enum_v<E> || std::is_unsigned_v<E>) && FlagsTraits<E>::enabled)
struct ReturnValueWrapper<E> {
	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, E value) {
		setFlagsReturnValue(cx, rval, value, FlagsTraits<E>::descriptor());
	}
	static E fromValue(JSContext* cx, JS::HandleValue arg) {
		return flagsFromValue(cx, arg, FlagsTraits<E>::descriptor());
	}
};

// GLM math specializations (accepts array `[x, y, ...]` or object `{ x, y, ... }`)
template <glm::length_t L, typename T, glm::qualifier Q>
	requires (L >= 2 && L <= 4)
struct ReturnValueWrapper<glm::vec<L, T, Q>> {
	using Vec = glm::vec<L, T, Q>;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const Vec& value) {
		JS::RootedObject robj(cx, JS::NewArrayObject(cx, static_cast<std::size_t>(L)));
		for (glm::length_t i = 0; i < L; ++i) {
			JS::RootedValue elem(cx);
			ReturnValueWrapper<std::decay_t<T>>::setReturnValue(cx, &elem, value[i]);
			JS_SetElement(cx, robj, static_cast<std::uint32_t>(i), elem);
		}
		rval.setObjectOrNull(robj);
	}

	static Vec fromValue(JSContext* cx, JS::HandleValue arg) {
		Vec result{};
		bool isArray = false;
		if (arg.isObject() && JS::IsArrayObject(cx, arg, &isArray) && isArray) {
			JS::RootedObject jsArray(cx, &arg.toObject());
			uint32_t len = 0;
			JS::GetArrayLength(cx, jsArray, &len);
			if (len < static_cast<uint32_t>(L)) {
				throw std::invalid_argument("GLM vector array has fewer elements than required");
			}
			for (glm::length_t i = 0; i < L; ++i) {
				JS::RootedValue elem(cx);
				JS_GetElement(cx, jsArray, static_cast<uint32_t>(i), &elem);
				result[i] = ReturnValueWrapper<std::decay_t<T>>::fromValue(cx, elem);
			}
			return result;
		}
		if (arg.isObject()) {
			static constexpr const char* kAxes[4] = { "x", "y", "z", "w" };
			JS::RootedObject obj(cx, &arg.toObject());
			for (glm::length_t i = 0; i < L; ++i) {
				JS::RootedValue elem(cx);
				if (!JS_GetProperty(cx, obj, kAxes[i], &elem) || elem.isUndefined()) {
					throw std::invalid_argument(std::string("Missing vector component '") + kAxes[i] + "'");
				}
				result[i] = ReturnValueWrapper<std::decay_t<T>>::fromValue(cx, elem);
			}
			return result;
		}
		throw std::invalid_argument("Expected an array or {x,y,...} object for GLM vector");
	}
};

template <typename T, glm::qualifier Q>
struct ReturnValueWrapper<glm::qua<T, Q>> {
	using Quat = glm::qua<T, Q>;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const Quat& q) {
		ReturnValueWrapper<glm::vec<4, T, Q>>::setReturnValue(cx, rval, glm::vec<4, T, Q>(q.x, q.y, q.z, q.w));
	}

	static Quat fromValue(JSContext* cx, JS::HandleValue arg) {
		const auto v = ReturnValueWrapper<glm::vec<4, T, Q>>::fromValue(cx, arg);
		return Quat(v.w, v.x, v.y, v.z);
	}
};

template <typename T, glm::qualifier Q>
struct ReturnValueWrapper<glm::mat<4, 4, T, Q>> {
	using Mat4 = glm::mat<4, 4, T, Q>;

	static void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const Mat4& m) {
		const T* data = glm::value_ptr(m);
		JS::RootedObject robj(cx, JS::NewArrayObject(cx, 16));
		for (uint32_t i = 0; i < 16; ++i) {
			JS::RootedValue elem(cx);
			ReturnValueWrapper<std::decay_t<T>>::setReturnValue(cx, &elem, data[i]);
			JS_SetElement(cx, robj, i, elem);
		}
		rval.setObjectOrNull(robj);
	}

	static Mat4 fromValue(JSContext* cx, JS::HandleValue arg) {
		bool isArray = false;
		if (!arg.isObject() || !JS::IsArrayObject(cx, arg, &isArray) || !isArray) {
			throw std::invalid_argument("Expected a 16-element array for mat4");
		}
		JS::RootedObject jsArray(cx, &arg.toObject());
		uint32_t len = 0;
		JS::GetArrayLength(cx, jsArray, &len);
		if (len != 16) {
			throw std::invalid_argument("mat4 array must have exactly 16 elements");
		}
		Mat4 m{};
		T* data = glm::value_ptr(m);
		for (uint32_t i = 0; i < 16; ++i) {
			JS::RootedValue elem(cx);
			JS_GetElement(cx, jsArray, i, &elem);
			data[i] = ReturnValueWrapper<std::decay_t<T>>::fromValue(cx, elem);
		}
		return m;
	}
};

// Convenience dispatch
template <typename T>
void setReturnValue(JSContext* cx, JS::MutableHandleValue rval, const T& value) {
	ReturnValueWrapper<std::decay_t<T>>::setReturnValue(cx, rval, value);
}

template <typename T>
void setReturnValue(JSContext* cx, JS::Value& rval, const T& value) {
	setReturnValue(cx, JS::MutableHandleValue(&rval), value);
}

// Argument extraction
template <typename... Args, std::size_t... Is>
auto getNativeArgumentsImpl(JSContext* cx, const JS::CallArgs& args, std::index_sequence<Is...>) {
	(void)cx;
	(void)args;
	return std::make_tuple(ReturnValueWrapper<std::decay_t<Args>>::fromValue(cx, args.get(Is))...);
}

template <typename... Args>
auto getNativeArguments(JSContext* cx, const JS::CallArgs& args) {
	return getNativeArgumentsImpl<Args...>(cx, args, std::index_sequence_for<Args...>{});
}

// Convert C++ arguments into a JS::RootedValueVector in forward order (0 .. N-1)
template <typename... Args, std::size_t... Is>
void setJSValuesImpl(JSContext* cx, JS::RootedValueVector& valarr, std::index_sequence<Is...>, Args&&... args) {
	(void)cx;
	(setReturnValue(cx, valarr[Is], std::forward<Args>(args)), ...);
}

template <typename... Args>
void setJSValues(JSContext* cx, JS::RootedValueVector& valarr, Args&&... args) {
	setJSValuesImpl(cx, valarr, std::index_sequence_for<Args...>{}, std::forward<Args>(args)...);
}

template <typename... Args, typename DefaultsTuple, std::size_t... Is>
auto getNativeArgumentsWithDefaultsImpl(JSContext* cx, const JS::CallArgs& args,
										const DefaultsTuple& defaults, std::index_sequence<Is...>) {
	constexpr std::size_t totalArgs = sizeof...(Args);
	constexpr std::size_t defaultCount = std::tuple_size_v<DefaultsTuple>;
	constexpr std::size_t requiredArgs = totalArgs - defaultCount;
	auto decodeOne = [&](auto indexConstant) {
		constexpr std::size_t I = decltype(indexConstant)::value;
		using ArgT = std::decay_t<std::tuple_element_t<I, std::tuple<Args...>>>;
		if (args.length() > I && !args.get(static_cast<unsigned>(I)).isUndefined()) {
			return ReturnValueWrapper<ArgT>::fromValue(cx, args.get(static_cast<unsigned>(I)));
		}
		if constexpr (I >= requiredArgs) {
			return static_cast<ArgT>(std::get<I - requiredArgs>(defaults));
		} else {
			throw std::invalid_argument("Missing required argument");
		}
	};
	return std::make_tuple(decodeOne(std::integral_constant<std::size_t, Is>{})...);
}

/**
 * @brief Lightweight reader for options-bag constructor objects over `Compat/JsCompat.hpp`.
 */
class OptionsBagReader {
public:
	/**
	 * @brief Wraps an options object (may be null, treated as empty).
	 * @param cx Active QuickJS context.
	 * @param object Options object handle.
	 */
	OptionsBagReader(JSContext* cx, JS::HandleObject object) noexcept
		: cx_(cx), object_(object) {}

	/**
	 * @brief Checks whether property @p name is present and not `undefined`.
	 * @param name Property name.
	 * @return True if present and defined.
	 */
	bool has(const char* name) const {
		if (!object_) return false;
		JS::RootedValue value(cx_);
		return JS_GetProperty(cx_, object_, name, &value) && !value.isUndefined();
	}

	/**
	 * @brief Reads property @p name strictly as @p T, falling back when absent or `undefined`.
	 * @tparam T Target C++ type.
	 * @param name Property name.
	 * @param fallback Value returned when absent.
	 * @return Decoded value or @p fallback.
	 */
	template <typename T>
	T get(const char* name, T fallback) const {
		if (!object_) return fallback;
		JS::RootedValue value(cx_);
		if (!JS_GetProperty(cx_, object_, name, &value) || value.isUndefined()) {
			return fallback;
		}
		return ReturnValueWrapper<std::decay_t<T>>::fromValue(cx_, value);
	}

	/**
	 * @brief Reads property @p name leniently, returning @p fallback on missing or mismatched value.
	 * @tparam T Target C++ type.
	 * @param name Property name.
	 * @param fallback Value returned when absent or conversion fails.
	 * @return Decoded value or @p fallback.
	 */
	template <typename T>
	T getLenient(const char* name, T fallback) const {
		if (!object_) return fallback;
		JS::RootedValue value(cx_);
		if (!JS_GetProperty(cx_, object_, name, &value) || value.isUndefined()) {
			return fallback;
		}
		try {
			return ReturnValueWrapper<std::decay_t<T>>::fromValue(cx_, value);
		} catch (...) {
			return fallback;
		}
	}

	/**
	 * @brief Reads property @p name as `std::optional<T>` (`undefined`/`null` → `std::nullopt`).
	 * @tparam T Inner C++ type.
	 * @param name Property name.
	 * @return Optional value.
	 */
	template <typename T>
	std::optional<T> getOptional(const char* name) const {
		if (!object_) return std::nullopt;
		JS::RootedValue value(cx_);
		if (!JS_GetProperty(cx_, object_, name, &value) || value.isNullOrUndefined()) {
			return std::nullopt;
		}
		return ReturnValueWrapper<std::decay_t<T>>::fromValue(cx_, value);
	}

	/**
	 * @brief Reads a required property @p name as @p T.
	 * @tparam T Target C++ type.
	 * @param name Property name.
	 * @return Decoded value.
	 * @throws std::invalid_argument When missing or `undefined`.
	 */
	template <typename T>
	T require(const char* name) const {
		if (!object_) {
			throw std::invalid_argument(std::string("Missing required option '") + name + "'");
		}
		JS::RootedValue value(cx_);
		if (!JS_GetProperty(cx_, object_, name, &value) || value.isUndefined()) {
			throw std::invalid_argument(std::string("Missing required option '") + name + "'");
		}
		return ReturnValueWrapper<std::decay_t<T>>::fromValue(cx_, value);
	}

	/**
	 * @brief Reads an enum property using an explicit @ref EnumDescriptor.
	 * @tparam E Enumeration type.
	 * @param name Property name.
	 * @param desc Enum descriptor table.
	 * @param fallback Value returned when absent or `undefined`.
	 * @return Validated enumerator or @p fallback.
	 */
	template <typename E>
	E getEnum(const char* name, const EnumDescriptor<E>& desc, E fallback) const {
		if (!object_) return fallback;
		JS::RootedValue value(cx_);
		if (!JS_GetProperty(cx_, object_, name, &value) || value.isUndefined()) {
			return fallback;
		}
		return enumFromValue(cx_, value, desc);
	}

private:
	JSContext* cx_ = nullptr;
	JS::HandleObject object_ = nullptr;
};

// Unified free function wrapper (with optional LockPolicy)
template <typename Ret, typename... Args>
bool jsFunctionWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (*func)(Args...)) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);

	if (argc != sizeof...(Args)) {
		JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu, got %u)", sizeof...(Args), argc);
		return false;
	}

	try {
		auto nativeArgs = getNativeArguments<Args...>(cx, args);
		if constexpr (std::is_void_v<Ret>) {
			std::apply(func, std::move(nativeArgs));
			args.rval().setUndefined();
		} else {
			Ret result = std::apply(func, std::move(nativeArgs));
			setReturnValue(cx, args.rval(), result);
		}
		return true;
	} catch (...) {
		(void)translateCurrentExceptionToJs(cx);
		return false;
	}
}

template <LockPolicyLike LockPolicy, typename Ret, typename... Args>
bool jsFunctionWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (*func)(Args...)) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);

	if (argc != sizeof...(Args)) {
		JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu, got %u)", sizeof...(Args), argc);
		return false;
	}

	try {
		auto nativeArgs = getNativeArguments<Args...>(cx, args);
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		if constexpr (std::is_void_v<Ret>) {
			std::apply(func, std::move(nativeArgs));
			args.rval().setUndefined();
		} else {
			Ret result = std::apply(func, std::move(nativeArgs));
			setReturnValue(cx, args.rval(), result);
		}
		return true;
	} catch (...) {
		(void)translateCurrentExceptionToJs(cx);
		return false;
	}
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename Ret, typename... Args, typename... Defaults>
bool jsFunctionWrapperWithDefaults(JSContext* cx, unsigned argc, JS::Value* vp,
								   Ret (*func)(Args...), const std::tuple<Defaults...>& defaults) {
	static_assert(sizeof...(Defaults) <= sizeof...(Args), "Too many default arguments");
	constexpr std::size_t requiredArgs = sizeof...(Args) - sizeof...(Defaults);
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);

	if (argc < requiredArgs || argc > sizeof...(Args)) {
		JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu..%zu, got %u)",
						  requiredArgs, sizeof...(Args), argc);
		return false;
	}

	try {
		auto nativeArgs = getNativeArgumentsWithDefaultsImpl<Args...>(
			cx, args, defaults, std::index_sequence_for<Args...>{});
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		if constexpr (std::is_void_v<Ret>) {
			std::apply(func, std::move(nativeArgs));
			args.rval().setUndefined();
		} else {
			Ret result = std::apply(func, std::move(nativeArgs));
			setReturnValue(cx, args.rval(), result);
		}
		return true;
	} catch (...) {
		(void)translateCurrentExceptionToJs(cx);
		return false;
	}
}

// Unified member function wrapper (raw T* and std::shared_ptr<T>, with optional LockPolicy)
namespace detail {
template <LockPolicyLike LockPolicy, typename T, typename MethodPtr, typename Ret, typename... Args>
bool invokeMemberMethodOnPtr(JSContext* cx, unsigned argc, JS::Value* vp, T* ptr, MethodPtr method) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!ptr) {
		JS_ThrowTypeError(cx, "Native object pointer is null");
		return false;
	}
	if (argc != sizeof...(Args)) {
		JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu, got %u)", sizeof...(Args), argc);
		return false;
	}
	try {
		auto nativeArgs = getNativeArguments<Args...>(cx, args);
		auto boundArgs = std::tuple_cat(std::make_tuple(ptr), std::move(nativeArgs));
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		if constexpr (std::is_void_v<Ret>) {
			std::apply(method, std::move(boundArgs));
			args.rval().setUndefined();
		} else {
			Ret result = std::apply(method, std::move(boundArgs));
			setReturnValue(cx, args.rval(), result);
		}
		return true;
	} catch (...) {
		(void)translateCurrentExceptionToJs(cx);
		return false;
	}
}

template <LockPolicyLike LockPolicy, typename T, typename MethodPtr, typename Ret, typename... Args>
bool invokeMemberMethod(JSContext* cx, unsigned argc, JS::Value* vp, MethodPtr method) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) {
		JS_ThrowTypeError(cx, "Invalid 'this' object");
		return false;
	}
	auto obj = args.thisv().toObjectOrNull();
	auto ptr = getNativePointer<T>(obj, 0);
	return invokeMemberMethodOnPtr<LockPolicy, T, MethodPtr, Ret, Args...>(cx, argc, vp, ptr, method);
}

template <LockPolicyLike LockPolicy, typename T, typename MethodPtr, typename Ret, typename... Args>
bool invokeSharedMemberMethod(JSContext* cx, unsigned argc, JS::Value* vp, MethodPtr method) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) {
		JS_ThrowTypeError(cx, "Invalid 'this' object");
		return false;
	}
	auto obj = args.thisv().toObjectOrNull();
	auto holder = getSharedNativePointer<T>(obj, 0);
	return invokeMemberMethodOnPtr<LockPolicy, T, MethodPtr, Ret, Args...>(cx, argc, vp, holder.get(), method);
}

template <LockPolicyLike LockPolicy, typename T, typename MethodPtr, typename Ret, typename DefaultsTuple, typename... Args>
bool invokeMemberMethodWithDefaultsOnPtr(JSContext* cx, unsigned argc, JS::Value* vp, T* ptr,
										 MethodPtr method, const DefaultsTuple& defaults) {
	static_assert(std::tuple_size_v<DefaultsTuple> <= sizeof...(Args), "Too many default arguments");
	constexpr std::size_t requiredArgs = sizeof...(Args) - std::tuple_size_v<DefaultsTuple>;
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!ptr) {
		JS_ThrowTypeError(cx, "Native object pointer is null");
		return false;
	}
	if (argc < requiredArgs || argc > sizeof...(Args)) {
		JS_ThrowTypeError(cx, "Wrong number of arguments (expected %zu..%zu, got %u)",
						  requiredArgs, sizeof...(Args), argc);
		return false;
	}
	try {
		auto nativeArgs = getNativeArgumentsWithDefaultsImpl<Args...>(
			cx, args, defaults, std::index_sequence_for<Args...>{});
		auto boundArgs = std::tuple_cat(std::make_tuple(ptr), std::move(nativeArgs));
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		if constexpr (std::is_void_v<Ret>) {
			std::apply(method, std::move(boundArgs));
			args.rval().setUndefined();
		} else {
			Ret result = std::apply(method, std::move(boundArgs));
			setReturnValue(cx, args.rval(), result);
		}
		return true;
	} catch (...) {
		(void)translateCurrentExceptionToJs(cx);
		return false;
	}
}
} // namespace detail

template <typename T, typename Ret, typename... Args>
bool jsMemberFunctionWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*method)(Args...)) {
	return detail::invokeMemberMethod<NoLockPolicy, T, decltype(method), Ret, Args...>(cx, argc, vp, method);
}

template <typename T, typename Ret, typename... Args>
bool jsMemberFunctionWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*method)(Args...) const) {
	return detail::invokeMemberMethod<NoLockPolicy, T, decltype(method), Ret, Args...>(cx, argc, vp, method);
}

template <LockPolicyLike LockPolicy, typename T, typename Ret, typename... Args>
bool jsMemberFunctionWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*method)(Args...)) {
	return detail::invokeMemberMethod<LockPolicy, T, decltype(method), Ret, Args...>(cx, argc, vp, method);
}

template <LockPolicyLike LockPolicy, typename T, typename Ret, typename... Args>
bool jsMemberFunctionWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*method)(Args...) const) {
	return detail::invokeMemberMethod<LockPolicy, T, decltype(method), Ret, Args...>(cx, argc, vp, method);
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args>
bool jsSharedMemberFunctionWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*method)(Args...)) {
	return detail::invokeSharedMemberMethod<LockPolicy, T, decltype(method), Ret, Args...>(cx, argc, vp, method);
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args>
bool jsSharedMemberFunctionWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*method)(Args...) const) {
	return detail::invokeSharedMemberMethod<LockPolicy, T, decltype(method), Ret, Args...>(cx, argc, vp, method);
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args, typename... Defaults>
bool jsMemberFunctionWrapperWithDefaults(JSContext* cx, unsigned argc, JS::Value* vp,
										 Ret (T::*method)(Args...), const std::tuple<Defaults...>& defaults) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) {
		JS_ThrowTypeError(cx, "Invalid 'this' object");
		return false;
	}
	auto* ptr = getNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	return detail::invokeMemberMethodWithDefaultsOnPtr<LockPolicy, T, decltype(method), Ret, std::tuple<Defaults...>, Args...>(
		cx, argc, vp, ptr, method, defaults);
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args, typename... Defaults>
bool jsMemberFunctionWrapperWithDefaults(JSContext* cx, unsigned argc, JS::Value* vp,
										 Ret (T::*method)(Args...) const, const std::tuple<Defaults...>& defaults) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) {
		JS_ThrowTypeError(cx, "Invalid 'this' object");
		return false;
	}
	auto* ptr = getNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	return detail::invokeMemberMethodWithDefaultsOnPtr<LockPolicy, T, decltype(method), Ret, std::tuple<Defaults...>, Args...>(
		cx, argc, vp, ptr, method, defaults);
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args, typename... Defaults>
bool jsSharedMemberFunctionWrapperWithDefaults(JSContext* cx, unsigned argc, JS::Value* vp,
											   Ret (T::*method)(Args...), const std::tuple<Defaults...>& defaults) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) {
		JS_ThrowTypeError(cx, "Invalid 'this' object");
		return false;
	}
	auto holder = getSharedNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	return detail::invokeMemberMethodWithDefaultsOnPtr<LockPolicy, T, decltype(method), Ret, std::tuple<Defaults...>, Args...>(
		cx, argc, vp, holder.get(), method, defaults);
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret, typename... Args, typename... Defaults>
bool jsSharedMemberFunctionWrapperWithDefaults(JSContext* cx, unsigned argc, JS::Value* vp,
											   Ret (T::*method)(Args...) const, const std::tuple<Defaults...>& defaults) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) {
		JS_ThrowTypeError(cx, "Invalid 'this' object");
		return false;
	}
	auto holder = getSharedNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	return detail::invokeMemberMethodWithDefaultsOnPtr<LockPolicy, T, decltype(method), Ret, std::tuple<Defaults...>, Args...>(
		cx, argc, vp, holder.get(), method, defaults);
}

// Property getter/setter wrappers (raw T* and std::shared_ptr<T>, with optional LockPolicy)
template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret>
bool jsPropertyGetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*getter)() const) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto* ptr = getNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!ptr) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		setReturnValue(cx, args.rval(), (ptr->*getter)());
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret>
bool jsPropertyGetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*getter)()) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto* ptr = getNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!ptr) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		setReturnValue(cx, args.rval(), (ptr->*getter)());
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Field>
bool jsPropertyGetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Field T::*field) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto* ptr = getNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!ptr) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		setReturnValue(cx, args.rval(), ptr->*field);
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Arg>
bool jsPropertySetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, void (T::*setter)(Arg)) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto* ptr = getNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!ptr) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		auto value = ReturnValueWrapper<std::decay_t<Arg>>::fromValue(cx, args.get(0));
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		(ptr->*setter)(std::move(value));
		args.rval().set(args.get(0));
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Field>
bool jsPropertySetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Field T::*field) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto* ptr = getNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!ptr) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		auto value = ReturnValueWrapper<std::decay_t<Field>>::fromValue(cx, args.get(0));
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		ptr->*field = std::move(value);
		args.rval().set(args.get(0));
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret>
bool jsSharedPropertyGetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*getter)() const) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto holder = getSharedNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!holder) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		setReturnValue(cx, args.rval(), (holder.get()->*getter)());
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Ret>
bool jsSharedPropertyGetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Ret (T::*getter)()) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto holder = getSharedNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!holder) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		setReturnValue(cx, args.rval(), (holder.get()->*getter)());
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Field>
bool jsSharedPropertyGetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Field T::*field) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto holder = getSharedNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!holder) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		setReturnValue(cx, args.rval(), holder.get()->*field);
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Arg>
bool jsSharedPropertySetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, void (T::*setter)(Arg)) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto holder = getSharedNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!holder) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		auto value = ReturnValueWrapper<std::decay_t<Arg>>::fromValue(cx, args.get(0));
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		(holder.get()->*setter)(std::move(value));
		args.rval().set(args.get(0));
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

template <LockPolicyLike LockPolicy = NoLockPolicy, typename T, typename Field>
bool jsSharedPropertySetterWrapper(JSContext* cx, unsigned argc, JS::Value* vp, Field T::*field) {
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	if (!args.thisv().isObject()) { JS_ThrowTypeError(cx, "Invalid 'this' object"); return false; }
	auto holder = getSharedNativePointer<T>(args.thisv().toObjectOrNull(), 0);
	if (!holder) { JS_ThrowTypeError(cx, "Native object pointer is null"); return false; }
	try {
		auto value = ReturnValueWrapper<std::decay_t<Field>>::fromValue(cx, args.get(0));
		[[maybe_unused]] auto guard = LockPolicy::acquire();
		holder.get()->*field = std::move(value);
		args.rval().set(args.get(0));
		return true;
	} catch (...) { (void)translateCurrentExceptionToJs(cx); return false; }
}

// Invoke a JS method on an object
template <typename... Args>
void invokeJSCallback(JSContext* cx, JS::HandleObject jsObject, const char* propertyName, Args&&... args) {
	if (!jsObject) {
		throw std::runtime_error("JS object is null");
	}

	bool hasProperty = false;
	if (!JS_HasProperty(cx, jsObject, propertyName, &hasProperty)) {
		throw std::runtime_error("Failed to check property");
	}
	if (!hasProperty) {
		return;
	}

	JS::RootedValue funcVal(cx);
	if (!JS_GetProperty(cx, jsObject, propertyName, &funcVal)) {
		throw std::runtime_error("Failed to get property");
	}
	if (!funcVal.isObject() || !JS_ObjectIsFunction(funcVal.toObjectOrNull())) {
		return;
	}

	JS::RootedValueVector valarr(cx);
	if (!valarr.resize(sizeof...(Args))) {
		throw std::runtime_error("Failed to allocate JS argument vector");
	}
	setJSValues(cx, valarr, std::forward<Args>(args)...);

	JS::RootedValue rval(cx);
	if (!JS_CallFunctionValue(cx, jsObject, funcVal, valarr.asArray(), &rval)) {
		throw std::runtime_error("Failed to call JS function");
	}
}

// Connect a C++ signal to a JS callback property
template <typename... SignalArgs>
void connectSignalToJS(JSContext* cx, JS::HandleObject jsObject, std::string propertyName, Elv::Util::Signal<SignalArgs...>& signal) {
	auto rootedObj = std::make_shared<JS::PersistentRootedObject>(cx, jsObject);

	signal.connect([cx, rootedObj, prop = std::move(propertyName)](SignalArgs... args) {
		try {
			if (!rootedObj || !(*rootedObj)) {
				return;
			}
			invokeJSCallback(cx, *rootedObj, prop.c_str(), std::forward<SignalArgs>(args)...);
		} catch (const std::exception& e) {
			JS_ReportErrorASCII(cx, "Exception in signal handler: %s", e.what());
		}
	});
}

/// Connect a C++ signal to a JS callback property, projecting its arguments first.
///
/// A widget signal usually carries the widget as its first argument (`toggled(this, checked)`),
/// because one C++ slot often serves many widgets. A script's `onChange` is bound to a single
/// object, so that argument is noise; `projector` is that difference, stated once per wrapper
/// instead of every handler being written as `(widget, value) => ...`.
template <typename Projector, typename... SignalArgs>
void connectProjectedSignalToJS(JSContext* cx, JS::HandleObject jsObject, std::string propertyName,
								Elv::Util::Signal<SignalArgs...>& signal, Projector projector) {
	auto rootedObj = std::make_shared<JS::PersistentRootedObject>(cx, jsObject);

	signal.connect([cx, rootedObj, prop = std::move(propertyName), projector](SignalArgs... args) {
		try {
			if (!rootedObj || !(*rootedObj)) {
				return;
			}
			invokeJSCallback(cx, *rootedObj, prop.c_str(),
							 projector(std::forward<SignalArgs>(args)...));
		} catch (const std::exception& e) {
			JS_ReportErrorASCII(cx, "Exception in signal handler: %s", e.what());
		}
	});
}

// Cycle-safe scoped signal connectors (disconnect + drop JS root immediately via ConnectionBag)
template <typename... SignalArgs>
void connectSignalScoped(JSContext* cx, JS::HandleObject jsObject, std::string propertyName,
						 Elv::Util::Signal<SignalArgs...>& signal, ConnectionBag& bag) {
	auto rootedObj = std::make_shared<JS::PersistentRootedObject>(cx, jsObject);
	auto conn = signal.connect([cx, rootedObj, prop = std::move(propertyName)](SignalArgs... args) {
		try {
			if (!rootedObj || !(*rootedObj)) {
				return;
			}
			invokeJSCallback(cx, *rootedObj, prop.c_str(), std::forward<SignalArgs>(args)...);
		} catch (...) {
			(void)translateCurrentExceptionToJs(cx);
		}
	});
	bag.add(std::move(conn), [rootedObj]() {
		if (rootedObj) {
			*rootedObj = nullptr;
		}
	});
}

template <typename Projector, typename... SignalArgs>
void connectProjectedSignalScoped(JSContext* cx, JS::HandleObject jsObject, std::string propertyName,
								  Elv::Util::Signal<SignalArgs...>& signal, Projector projector,
								  ConnectionBag& bag) {
	auto rootedObj = std::make_shared<JS::PersistentRootedObject>(cx, jsObject);
	auto conn = signal.connect([cx, rootedObj, prop = std::move(propertyName), projector = std::move(projector)](SignalArgs... args) {
		try {
			if (!rootedObj || !(*rootedObj)) {
				return;
			}
			invokeJSCallback(cx, *rootedObj, prop.c_str(),
							 projector(std::forward<SignalArgs>(args)...));
		} catch (...) {
			(void)translateCurrentExceptionToJs(cx);
		}
	});
	bag.add(std::move(conn), [rootedObj]() {
		if (rootedObj) {
			*rootedObj = nullptr;
		}
	});
}

}

#endif // MH_SCRIPTING_QUICKJS_JSUTIL_HPP
