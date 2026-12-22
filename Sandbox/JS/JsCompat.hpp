#ifndef SANDBOX_JS_JSCOMPAT_HPP
#define SANDBOX_JS_JSCOMPAT_HPP

/**
 * @file JsCompat.hpp
 * @brief The small compatibility bridge over QuickJS used by the Sandbox wrappers.
 *
 * The Sandbox scripting layer is written in the `JS::` vocabulary of the old embedding:
 * rooted values, native callbacks and class creators. This header keeps that surface
 * while backing it with QuickJS. The real engine is QuickJS (`quickjs.h`); these
 * compatibility names are local to Sandbox and are not linked into any MhLib library.
 */

// QuickJS has a handful of C functions whose names collide with the old embedding API.
// Rename those declarations while including the real header, then expose our wrappers
// under the names the Sandbox sources expect.
#include <quickjs.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct JSObject;
struct JSString;

namespace JS {

class Value;
class RootedValue;
class RootedObject;
class RootedString;
class MutableHandleValue;

/// @brief Returns the context currently executing a wrapper, or null outside a call.
JSContext* currentContext() noexcept;

/// @brief Sets the thread-local context used by context-free compatibility helpers.
void setCurrentContext(JSContext* cx) noexcept;

/// @brief Creates the compatibility state attached to a QuickJS context.
void InitializeContext(JSContext* cx);

/// @brief Releases the compatibility state attached to a QuickJS context.
void ShutdownContext(JSContext* cx);

/// @brief Releases temporary values created while evaluating one native callback.
void ClearTemporaryValues(JSContext* cx);

/// @brief Runs every native wrapper finalizer and drops its reserved slots.
///
/// Wrappers hold native handles (a `shared_ptr` to a widget, a model, an I/O
/// device, ...) in their reserved slots. Some of those native objects also root
/// the wrapper through a callback stored in a signal, which is an invisible
/// reference cycle to QuickJS: the wrapper keeps the widget alive, the widget's
/// signal keeps the wrapper rooted, and neither can be reclaimed. This function
/// breaks those cycles while the context is still alive, before the context and
/// its extern roots are released. It is idempotent; a later QuickJS finalizer
/// sees no native pointer and does nothing.
void ReleaseNativeObjects(JSContext* cx);

/// @brief A UTF-8 string slice matching the legacy `JS::UTF8Chars` shape.
class UTF8Chars
{
public:
	/// @brief Views @p data with @p size bytes.
	UTF8Chars(const char* data, std::size_t size) : data_(data), size_(size) {}
	/// @brief Views a null-terminated string.
	explicit UTF8Chars(const char* data) : data_(data), size_(data ? std::char_traits<char>::length(data) : 0) {}
	/// @brief Views a standard string.
	explicit UTF8Chars(const std::string& text) : data_(text.data()), size_(text.size()) {}
	/// @brief The bytes.
	const char* data() const noexcept { return data_; }
	/// @brief The byte count.
	std::size_t size() const noexcept { return size_; }

private:
	const char* data_ = nullptr;
	std::size_t size_ = 0;
};

/// @brief Mirrors the legacy value-type enum for the print path and diagnostics.
enum class ValueType
{
	Undefined,
	Null,
	Boolean,
	Int32,
	Double,
	String,
	Symbol,
	BigInt,
	Object
};

/// @brief The ordinary JS values the wrappers pass around, plus a private-pointer tag.
class Value
{
public:
	Value() = default;
	explicit Value(JSContext* cx) : cx_(cx) {}
	Value(JSContext* cx, JSValue raw, bool takeOwnership);
	Value(JSContext* cx, const Value& other);
	Value(const Value& other);
	Value(Value&& other) noexcept;
	~Value();

	Value& operator=(const Value& other);
	Value& operator=(Value&& other) noexcept;

	/// @brief Frees the current payload and installs @p raw.
	void reset(JSContext* cx, JSValue raw, bool takeOwnership);
	/// @brief Frees the current payload and leaves undefined, retaining the context.
	void clear() noexcept;
	/// @brief Frees the current payload and detaches from the context.
	void release() noexcept;

	/// @brief Duplicates the raw QuickJS value for a C API call.
	JSValue duplicate() const;
	/// @brief The raw value without touching ownership.
	JSValue raw() const noexcept { return raw_; }
	/// @brief The context associated with the value, if any.
	JSContext* context() const noexcept { return cx_ ? cx_ : currentContext(); }
	/// @brief The owning context, or null for immediate values.
	JSContext* ownContext() const noexcept { return cx_; }
	/// @brief Transfers a private pointer payload, used by reserved slots.
	void* releasePrivate() noexcept;
	/// @brief Installs a private pointer payload.
	void setPrivate(void* pointer) noexcept;
	/// @brief True for a private pointer, never a JavaScript value.
	bool isPrivate() const noexcept { return private_ != nullptr; }

	ValueType type() const;
	bool isUndefined() const;
	bool isNull() const;
	bool isNullOrUndefined() const;
	bool isBoolean() const;
	bool isNumber() const;
	bool isString() const;
	bool isObject() const;
	bool isSymbol() const;
	bool isBigInt() const;

	double toNumber() const;
	double toDouble() const;
	int32_t toInt32() const;
	bool toBoolean() const;
	JSString* toString() const;
	JSObject& toObject() const;
	JSObject* toObjectOrNull() const;

	void setUndefined();
	void setNull();
	void setBoolean(bool value);
	void setNumber(double value);
	void setDouble(double value);
	void setInt32(int32_t value);
	void setString(JSString* value);
	void setString(const RootedString& value);
	void setObject(JSObject& value);
	void setObjectOrNull(JSObject* value);
	void set(const Value& value);

private:
	JSContext* cx_ = nullptr;
	JSValue raw_ = JS_UNDEFINED;
	bool owned_ = false;
	void* private_ = nullptr;
};

/// @brief Rooted value; ownership is automatic under QuickJS reference counting.
class RootedValue : public Value
{
public:
	RootedValue() = default;
	explicit RootedValue(JSContext* cx) : Value(cx) {}
	RootedValue(JSContext* cx, const Value& value) : Value(cx, value) {}
	RootedValue(JSContext* cx, Value&& value) : Value(cx, value) {}
	RootedValue& operator=(const Value& value) { Value::operator=(value); return *this; }
	RootedValue& operator=(Value&& value) noexcept { Value::operator=(std::move(value)); return *this; }
};

/// @brief A non-owning root of an object, backed by an owned QuickJS reference.
class RootedObject
{
public:
	RootedObject() = default;
	explicit RootedObject(JSContext* cx);
	RootedObject(JSContext* cx, JSObject* object);
	RootedObject(JSContext* cx, const Value& value);
	RootedObject(JSContext* cx, const RootedObject& other);
	RootedObject(RootedObject&& other) noexcept;
	~RootedObject();

	RootedObject& operator=(JSObject* object);
	RootedObject& operator=(const Value& value);
	RootedObject& operator=(const RootedObject& other);
	RootedObject& operator=(RootedObject&& other) noexcept;

	void set(JSObject* object);
	JSObject* get() const noexcept;
	operator JSObject*() const noexcept { return get(); }
	JSObject& operator*() const noexcept;
	explicit operator bool() const noexcept { return get() != nullptr; }
	bool operator!() const noexcept { return get() == nullptr; }
	JSContext* context() const noexcept { return cx_; }
	JSValue raw() const noexcept { return raw_; }

private:
	JSContext* cx_ = nullptr;
	JSValue raw_ = JS_UNDEFINED;
};

using PersistentRootedObject = RootedObject;

/// @brief A rooted string value; conversion yields a temporary `JSString*` handle.
class RootedString
{
public:
	RootedString() = default;
	explicit RootedString(JSContext* cx);
	RootedString(JSContext* cx, JSString* string);
	RootedString(JSContext* cx, const Value& value);
	RootedString(const RootedString& other);
	RootedString(RootedString&& other) noexcept;
	~RootedString() = default;

	RootedString& operator=(JSString* string);
	RootedString& operator=(const RootedString& other);
	RootedString& operator=(RootedString&& other) noexcept;

	JSString* get() const;
	operator JSString*() const { return get(); }
	explicit operator bool() const { return get() != nullptr; }
	bool operator!() const { return get() == nullptr; }
	JSContext* context() const noexcept { return value_.context(); }
	JSValue raw() const noexcept { return value_.raw(); }

private:
	Value value_;
};

/// @brief Mutable handle used by return-value setters and property accessors.
class MutableHandleValue
{
public:
	MutableHandleValue() = default;
	MutableHandleValue(Value* slot) : slot_(slot) {}

	Value* operator->() const noexcept { return slot_; }
	Value& get() const noexcept { return *slot_; }
	explicit operator bool() const noexcept { return slot_ != nullptr; }
	operator Value&() const noexcept { return *slot_; }

	void setUndefined() const { slot_->setUndefined(); }
	void setNull() const { slot_->setNull(); }
	void setBoolean(bool value) const { slot_->setBoolean(value); }
	void setNumber(double value) const { slot_->setNumber(value); }
	void setDouble(double value) const { slot_->setDouble(value); }
	void setInt32(int32_t value) const { slot_->setInt32(value); }
	void setString(JSString* value) const { slot_->setString(value); }
	void setString(const RootedString& value) const { slot_->setString(value); }
	void setObject(JSObject& value) const { slot_->setObject(value); }
	void setObjectOrNull(JSObject* value) const { slot_->setObjectOrNull(value); }
	void set(const Value& value) const { slot_->set(value); }
	bool isUndefined() const { return slot_ != nullptr && slot_->isUndefined(); }
	bool isNull() const { return slot_ != nullptr && slot_->isNull(); }
	bool isNumber() const { return slot_ != nullptr && slot_->isNumber(); }
	bool isString() const { return slot_ != nullptr && slot_->isString(); }
	bool isObject() const { return slot_ != nullptr && slot_->isObject(); }
	JSObject* toObjectOrNull() const { return slot_ != nullptr ? slot_->toObjectOrNull() : nullptr; }
	JSValue raw() const noexcept { return slot_ != nullptr ? slot_->raw() : JS_UNDEFINED; }

private:
	Value* slot_ = nullptr;
};

using HandleValue = const Value&;
using HandleObject = JSObject*;
using MutableHandleObject = JSObject**;
template <typename T>
using Handle = T;

/// @brief A call frame in the old `JSNative` shape, implemented over QuickJS arguments.
class CallArgs
{
public:
	CallArgs() = default;
	CallArgs(JSContext* cx, unsigned argc, Value* vp) : cx_(cx), argc_(argc), vp_(vp) {}

	unsigned length() const noexcept { return argc_; }
	Value& get(unsigned index) const;
	Value& operator[](unsigned index) const { return get(index); }
	Value& thisv() const;
	Value& calleev() const;
	MutableHandleValue rval() const;
	JSContext* context() const noexcept { return cx_; }

private:
	JSContext* cx_ = nullptr;
	unsigned argc_ = 0;
	Value* vp_ = nullptr;
};

/// @brief Builds a call-frame view from the synthetic frame passed to a native.
CallArgs CallArgsFromVp(unsigned argc, Value* vp);

/// @brief A contiguous span of values passed to `Delegate::call` / `MhJS_CallFunctionValue`.
class HandleValueArray
{
public:
	HandleValueArray() = default;
	HandleValueArray(const Value* values, unsigned length) : values_(values), length_(length) {}

	/// @brief Views @p count values starting at @p values.
	static HandleValueArray fromMarkedLocation(unsigned count, Value* values)
	{
		return HandleValueArray(values, count);
	}
	const Value* data() const noexcept { return values_; }
	unsigned length() const noexcept { return length_; }
	const Value& operator[](unsigned index) const noexcept { return values_[index]; }

private:
	const Value* values_ = nullptr;
	unsigned length_ = 0;
};

/// @brief A small vector of rooted values used by the callback bridge.
class RootedValueVector
{
public:
	explicit RootedValueVector(JSContext* cx) : cx_(cx) {}
	bool resize(std::size_t size);
	Value& operator[](std::size_t index) noexcept { return values_[index]; }
	const Value& operator[](std::size_t index) const noexcept { return values_[index]; }
	std::size_t length() const noexcept { return values_.size(); }
	HandleValueArray asArray() const noexcept
	{
		return HandleValueArray(values_.data(), static_cast<unsigned>(values_.size()));
	}

private:
	JSContext* cx_ = nullptr;
	std::vector<Value> values_;
};

template <std::size_t Count>
class RootedValueArray
{
public:
	explicit RootedValueArray(JSContext* cx) : cx_(cx)
	{
		for (Value& value : values_) {
			value = Value(cx);
		}
	}
	MutableHandleValue operator[](std::size_t index) { return MutableHandleValue(&values_[index]); }
	const Value& operator[](std::size_t index) const { return values_[index]; }
	operator HandleValueArray() const
	{
		return HandleValueArray(values_.data(), static_cast<unsigned>(Count));
	}

private:
	JSContext* cx_ = nullptr;
	std::array<Value, Count> values_{};
};


/// @brief No-op realm guard; QuickJS wakes the single Sandbox context without compartments.
class JSAutoRealm
{
public:
	JSAutoRealm(JSContext*, JSObject*) {}
};

/// @brief Placeholder GC context handed to native finalizers.
struct GCContext {};

/// @brief The old error interceptor type, retained so Core can keep its surface.
struct JSErrorInterceptor
{
	virtual ~JSErrorInterceptor() = default;
	virtual void interceptError(JSContext* cx, HandleValue error) = 0;
};

/// @brief Native function signature kept for the wrapper translation units.
using JSNative = bool (*)(JSContext* cx, unsigned argc, Value* vp);

/// @brief Property/function descriptors used by `ClassCreator`.
struct JSPropertySpec
{
	const char* name = nullptr;
	JSNative getter = nullptr;
	JSNative setter = nullptr;
	unsigned flags = 0;
};

struct JSFunctionSpec
{
	const char* name = nullptr;
	JSNative call = nullptr;
	unsigned nargs = 0;
	unsigned flags = 0;
};

struct JSClassOps
{
	JSNative construct;
	JSNative call;
	void (*finalize)(GCContext*, JSObject*);
};

} // namespace JS

/// @brief The old class descriptor, kept as the stable identity of a wrapper class.
struct JSClass
{
	const char* name;
	uint32_t flags;
	const JS::JSClassOps* cOps;
	JSClassID qjsClassId;
};

/// @brief A QuickJS string plus the context needed to release it.
struct JSString
{
	JSContext* cx = nullptr;
	JSValue raw = JS_UNDEFINED;
};

#define JSPROP_READONLY   (1u << 0)
#define JSPROP_PERMANENT  (1u << 1)
#define JSPROP_ENUMERATE  (1u << 2)
#define JSCLASS_HAS_RESERVED_SLOTS(n) (static_cast<uint32_t>(n) << 16)
#define JSCLASS_GLOBAL_FLAGS 0u
#define JSCLASS_BACKGROUND_FINALIZE 0u

#define JS_PSG(name, getter, flags) JS::JSPropertySpec{ name, getter, nullptr, flags }
#define JS_PSGS(name, getter, setter, flags) JS::JSPropertySpec{ name, getter, setter, flags }
#define JS_PS_END JS::JSPropertySpec{ nullptr, nullptr, nullptr, 0 }
#define JS_FN(name, call, nargs, flags) JS::JSFunctionSpec{ name, call, nargs, flags }
#define JS_FS_END JS::JSFunctionSpec{ nullptr, nullptr, 0, 0 }


namespace JS {

/// @brief The declared value constructors used by the wrappers.
Value UndefinedValue();
Value NullValue();
Value BooleanValue(bool value);
Value NumberValue(double value);
Value Int32Value(int32_t value);
Value TrueValue();
Value FalseValue();
Value ObjectValue(JSObject& object);
Value ObjectValue(JSObject* object);
Value ObjectValue(const RootedObject& object);
Value ObjectOrNullValue(JSObject* object);
Value StringValue(JSString* string);
Value StringValue(const RootedString& string);
Value PrivateValue(void* pointer);

inline const Value TrueHandleValue = BooleanValue(true);
inline const Value UndefinedHandleValue = UndefinedValue();

/// @brief Convenience helpers for the value containers.
JSObject* NewArrayObject(JSContext* cx, std::size_t size);
JSObject* NewMapObject(JSContext* cx);
JSObject* NewSetObject(JSContext* cx);
bool IsArrayObject(JSContext* cx, const Value& value, bool* result);
bool IsArrayObject(JSContext* cx, JSObject* object, bool* result);
bool GetArrayLength(JSContext* cx, JSObject* object, uint32_t* length);
bool IsCallable(JSObject* object);
bool IsMapObject(JSContext* cx, JSObject* object, bool* result);
bool IsSetObject(JSContext* cx, JSObject* object, bool* result);
bool MapSet(JSContext* cx, JSObject* map, const Value& key, const Value& value);
bool MapKeys(JSContext* cx, JSObject* map, Value* keys);
bool MapGet(JSContext* cx, JSObject* map, const Value& key, Value* value);
uint32_t MapSize(JSContext* cx, JSObject* map);
bool SetAdd(JSContext* cx, JSObject* set, const Value& value);
bool SetKeys(JSContext* cx, JSObject* set, Value* keys);
JSString* ToString(JSContext* cx, const Value& value);

/// @brief Reserved-slot access used by the native wrapper classes.
void* GetReservedSlotPointer(JSObject* object, uint32_t slot);
template <typename T>
T* GetMaybePtrFromReservedSlot(JSObject* object, std::size_t slot)
{
	return static_cast<T*>(GetReservedSlotPointer(object, static_cast<uint32_t>(slot)));
}

} // namespace JS


// --- Old global names backed by QuickJS ------------------------------------------------

JSObject* MhJS_NewPlainObject(JSContext* cx);
JSObject* MhJS_NewObject(JSContext* cx, const JSClass* clasp);
JSObject* MhJS_NewObjectWithGivenProto(JSContext* cx, const JSClass* clasp, JSObject* proto);
bool MhJS_GetProperty(JSContext* cx, JSObject* object, const char* name, JS::Value* value);
bool MhJS_GetProperty(JSContext* cx, JSObject* object, const char* name, JS::MutableHandleValue value);
bool MhJS_SetProperty(JSContext* cx, JSObject* object, const char* name, const JS::Value& value);
bool MhJS_HasProperty(JSContext* cx, JSObject* object, const char* name, bool* found);
bool MhJS_GetElement(JSContext* cx, JSObject* object, uint32_t index, JS::Value* value);
bool MhJS_GetElement(JSContext* cx, JSObject* object, uint32_t index, JS::MutableHandleValue value);
bool MhJS_SetElement(JSContext* cx, JSObject* object, uint32_t index, const JS::Value& value);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, const JS::Value& value, unsigned flags);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, bool value, unsigned flags);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, int value, unsigned flags);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, unsigned value, unsigned flags);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, double value, unsigned flags);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, JSString* value, unsigned flags);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, const JS::RootedString& value, unsigned flags);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, JSObject* value, unsigned flags);
bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, const JS::RootedObject& value, unsigned flags);
bool MhJS_DefineFunction(JSContext* cx, JSObject* object, const char* name, JS::JSNative call, unsigned nargs, unsigned flags);
bool MhJS_DefineFunctions(JSContext* cx, JSObject* object, const JS::JSFunctionSpec* specs);
JSObject* MhJS_NewFunction(JSContext* cx, JS::JSNative call, unsigned nargs, unsigned flags, const char* name);
JSObject* MhJS_GetFunctionObject(JSObject* function);
bool MhJS_DefineProperties(JSContext* cx, JSObject* object, const JS::JSPropertySpec* specs);
void MhJS_SetReservedSlot(JSObject* object, uint32_t slot, const JS::Value& value);
bool MhJS_GetReservedSlot(JSContext* cx, JSObject* object, uint32_t slot, JS::Value* value);
JSObject* MhJS_InitClass(JSContext* cx, JSObject* moduleObject, JSClass* clasp, JSObject* parentProto,
					   const char* name, JS::JSNative constructor, unsigned nargs,
					   const JS::JSPropertySpec* ps, const JS::JSFunctionSpec* fs,
					   const JS::JSPropertySpec* staticPs, const JS::JSFunctionSpec* staticFs);
JSString* MhJS_NewStringCopyN(JSContext* cx, const char* data, std::size_t length);
JSString* MhJS_NewStringCopyZ(JSContext* cx, const char* data);
JSString* MhJS_NewStringCopyUTF8N(JSContext* cx, const JS::UTF8Chars& chars);
JSString* MhJS_NewUCStringCopyN(JSContext* cx, const char16_t* data, std::size_t length);
JSString* MhJS_GetEmptyString(JSContext* cx);
bool MhJS_InstanceOf(JSContext* cx, JSObject* object, const JSClass* clasp, JSObject** proto);
bool MhJS_ObjectIsFunction(JSObject* object);
bool MhJS_CallFunctionValue(JSContext* cx, JSObject* thisObject, const JS::Value& callable,
						  const JS::HandleValueArray& args, JS::MutableHandleValue result);
void MhJS_ReportErrorASCII(JSContext* cx, const char* format, ...);
bool MhJS_IsExceptionPending(JSContext* cx);
void MhJS_ClearPendingException(JSContext* cx);
bool MhJS_GetPendingException(JSContext* cx, JS::MutableHandleValue* exception);


#ifndef MHJS_NO_COMPAT_MACROS
#define JS_NewPlainObject MhJS_NewPlainObject
#define JS_NewObject MhJS_NewObject
#define JS_NewObjectWithGivenProto MhJS_NewObjectWithGivenProto
#define JS_GetProperty MhJS_GetProperty
#define JS_SetProperty MhJS_SetProperty
#define JS_HasProperty MhJS_HasProperty
#define JS_GetElement MhJS_GetElement
#define JS_SetElement MhJS_SetElement
#define JS_DefineProperty MhJS_DefineProperty
#define JS_DefineFunction MhJS_DefineFunction
#define JS_DefineFunctions MhJS_DefineFunctions
#define JS_DefineProperties MhJS_DefineProperties
#define JS_NewFunction MhJS_NewFunction
#define JS_GetFunctionObject MhJS_GetFunctionObject
#define JS_SetReservedSlot MhJS_SetReservedSlot
#define JS_GetReservedSlot MhJS_GetReservedSlot
#define JS_InitClass MhJS_InitClass
#define JS_NewStringCopyN MhJS_NewStringCopyN
#define JS_NewStringCopyZ MhJS_NewStringCopyZ
#define JS_NewStringCopyUTF8N MhJS_NewStringCopyUTF8N
#define JS_NewUCStringCopyN MhJS_NewUCStringCopyN
#define JS_GetEmptyString MhJS_GetEmptyString
#define JS_InstanceOf MhJS_InstanceOf
#define JS_ObjectIsFunction MhJS_ObjectIsFunction
#define JS_CallFunctionValue MhJS_CallFunctionValue
#define JS_ReportErrorASCII MhJS_ReportErrorASCII
#define JS_IsExceptionPending MhJS_IsExceptionPending
#define JS_ClearPendingException MhJS_ClearPendingException
#define JS_GetPendingException MhJS_GetPendingException
#endif

#endif // SANDBOX_JS_JSCOMPAT_HPP

