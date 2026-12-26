#define MHJS_NO_COMPAT_MACROS
#include "JsCompat.hpp"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

template <typename IdPtr = JSClassID*>
JSClassID newClassIdCompat(JSContext* cx, IdPtr id)
{
	if constexpr (requires(JSRuntime* rt, IdPtr p) { JS_NewClassID(rt, p); }) {
		return JS_NewClassID(JS_GetRuntime(cx), id);
	} else {
		(void)cx;
		return JS_NewClassID(id);
	}
}

template <typename Val = JSValue>
bool isBigIntCompat(JSContext* cx, Val value)
{
	if constexpr (requires(Val v) { JS_IsBigInt(v); }) {
		(void)cx;
		return JS_IsBigInt(value);
	} else {
		return JS_IsBigInt(cx, value);
	}
}

template <typename Val = JSValue>
int isArrayCompat(JSContext* cx, Val value)
{
	if constexpr (requires(Val v) { JS_IsArray(v); }) {
		(void)cx;
		return JS_IsArray(value);
	} else {
		return JS_IsArray(cx, value);
	}
}

struct ContextState
{
	JSContext* cx = nullptr;
	JSRuntime* runtime = nullptr;
	std::vector<JSValue> temporaryValues;
	std::vector<std::unique_ptr<JSString>> stringHandles;
	std::unordered_map<JSObject*, std::vector<void*>> reservedSlots;
	std::unordered_map<JSClassID, JSClass*> classes;
	std::vector<JS::JSNative> natives;
	/// @brief Wrappers whose native finalizer is currently running on shutdown.
	std::unordered_set<JSObject*> releasingNatives;
};

std::unordered_map<JSContext*, ContextState*> g_statesByContext;
std::unordered_map<JSRuntime*, ContextState*> g_statesByRuntime;
thread_local JSContext* g_currentContext = nullptr;

ContextState* stateFor(JSContext* cx)
{
	if (cx == nullptr) {
		return nullptr;
	}
	auto found = g_statesByContext.find(cx);
	if (found != g_statesByContext.end()) {
		return found->second;
	}
	auto* state = new ContextState();
	state->cx = cx;
	state->runtime = JS_GetRuntime(cx);
	g_statesByContext.emplace(cx, state);
	g_statesByRuntime.emplace(state->runtime, state);
	return state;
}

ContextState* stateForRuntime(JSRuntime* runtime)
{
	auto found = g_statesByRuntime.find(runtime);
	return found == g_statesByRuntime.end() ? nullptr : found->second;
}

JSValue addTemporary(JSContext* cx, JSValue value)
{
	if (ContextState* state = stateFor(cx); state != nullptr) {
		state->temporaryValues.push_back(value);
	}
	return value;
}

JSString* makeStringHandle(JSContext* cx, JSValue value, bool takeOwnership)
{
	if (cx == nullptr) {
		cx = JS::currentContext();
	}
	if (cx == nullptr) {
		return nullptr;
	}
	ContextState* state = stateFor(cx);
	if (JS_IsUndefined(value) || JS_IsNull(value) || JS_IsException(value)) {
		if (takeOwnership && JS_VALUE_HAS_REF_COUNT(value)) {
			JS_FreeValue(cx, value);
		}
		return nullptr;
	}
	JSValue owned;
	if (takeOwnership) {
		owned = value;
	} else if (JS_IsString(value)) {
		owned = JS_DupValue(cx, value);
	} else {
		owned = JS_ToString(cx, value);
		if (JS_IsException(owned)) {
			return nullptr;
		}
	}
	auto handle = std::make_unique<JSString>();
	handle->cx = cx;
	handle->raw = owned;
	JSString* raw = handle.get();
	state->stringHandles.push_back(std::move(handle));
	return raw;
}

JS::JSNative functionFor(ContextState* state, int magic)
{
	if (state == nullptr || magic < 0 || static_cast<std::size_t>(magic) >= state->natives.size()) {
		return nullptr;
	}
	return state->natives[static_cast<std::size_t>(magic)];
}

JSValue nativeTrampoline(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv, int magic);

int quickPropertyFlags(unsigned flags)
{
	int result = 0;
	if ((flags & JSPROP_ENUMERATE) != 0) {
		result |= JS_PROP_ENUMERABLE;
	}
	if ((flags & JSPROP_READONLY) == 0) {
		result |= JS_PROP_WRITABLE;
	}
	if ((flags & JSPROP_PERMANENT) == 0) {
		result |= JS_PROP_CONFIGURABLE;
	}
	return result;
}

JSValue makeFunctionValue(JSContext* cx, const char* name, JS::JSNative function, unsigned nargs, bool constructor)
{
	ContextState* state = stateFor(cx);
	if (state == nullptr || function == nullptr) {
		return JS_UNDEFINED;
	}
	const int magic = static_cast<int>(state->natives.size());
	state->natives.push_back(function);
	const JSCFunctionEnum proto = constructor ? JS_CFUNC_constructor_magic : JS_CFUNC_generic_magic;
	JSValue result = JS_NewCFunctionMagic(cx, &nativeTrampoline, name ? name : "", static_cast<int>(nargs), proto, magic);
	if (constructor && !JS_IsException(result)) {
		JS_SetConstructorBit(cx, result, 1);
	}
	return result;
}

JSObject* objectFromValue(JSValue value) noexcept
{
	if (!JS_IsObject(value)) {
		return nullptr;
	}
	return static_cast<JSObject*>(JS_VALUE_GET_PTR(value));
}

JSValue valueFromObject(JSObject* object) noexcept
{
	return object == nullptr ? JS_NULL : JS_MKPTR(JS_TAG_OBJECT, object);
}

} // namespace

namespace {

JSClassID ensureClass(JSContext* cx, const JSClass* clasp);

void classFinalizer(JSRuntime* runtime, JSValue value);

JSValue classCallTrampoline(JSContext* ctx, JSValueConst funcObject, JSValueConst thisValue,
							int argc, JSValueConst* argv, int flags)
{
	(void)flags;
	ContextState* state = stateFor(ctx);
	if (state == nullptr) {
		return JS_ThrowInternalError(ctx, "Sandbox: missing context state");
	}
	const JSClassID classId = JS_GetClassID(funcObject);
	const auto found = state->classes.find(classId);
	if (found == state->classes.end() || found->second == nullptr || found->second->cOps == nullptr
			|| found->second->cOps->call == nullptr) {
		return JS_ThrowInternalError(ctx, "Sandbox: class has no call handler");
	}
	std::vector<JS::Value> frame(static_cast<std::size_t>(argc) + 4, JS::Value(ctx));
	frame[0] = JS::Value(ctx, funcObject, false);
	frame[2] = JS::Value(ctx, thisValue, false);
	for (int i = 0; i < argc; ++i) {
		frame[3 + static_cast<std::size_t>(i)] = JS::Value(ctx, argv[i], false);
	}
	JSContext* previous = JS::currentContext();
	JS::setCurrentContext(ctx);
	bool ok = false;
	try {
		ok = found->second->cOps->call(ctx, static_cast<unsigned>(argc), frame.data());
	} catch (const std::exception& error) {
		JS_ThrowInternalError(ctx, "%s", error.what());
		ok = false;
	} catch (...) {
		JS_ThrowInternalError(ctx, "Sandbox: unknown native exception");
		ok = false;
	}
	JS::setCurrentContext(previous);
	JSValue result = JS_EXCEPTION;
	if (ok) {
		result = JS_DupValue(ctx, frame[1].raw());
	} else if (!JS_HasException(ctx)) {
		result = JS_ThrowInternalError(ctx, "Sandbox: native call failed");
	}
	JS::ClearTemporaryValues(ctx);
	return result;
}

JSValue nativeTrampoline(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv, int magic)
{
	ContextState* state = stateFor(ctx);
	JS::JSNative function = functionFor(state, magic);
	if (function == nullptr) {
		return JS_ThrowInternalError(ctx, "Sandbox: unknown native callback");
	}
	std::vector<JS::Value> frame(static_cast<std::size_t>(argc) + 4, JS::Value(ctx));
	frame[0] = JS::Value(ctx);
	frame[2] = JS::Value(ctx, thisValue, false);
	for (int i = 0; i < argc; ++i) {
		frame[3 + static_cast<std::size_t>(i)] = JS::Value(ctx, argv[i], false);
	}
	JSContext* previous = JS::currentContext();
	JS::setCurrentContext(ctx);
	bool ok = false;
	try {
		ok = function(ctx, static_cast<unsigned>(argc), frame.data());
	} catch (const std::exception& error) {
		JS_ThrowInternalError(ctx, "%s", error.what());
		ok = false;
	} catch (...) {
		JS_ThrowInternalError(ctx, "Sandbox: unknown native exception");
		ok = false;
	}
	JS::setCurrentContext(previous);
	JSValue result = JS_EXCEPTION;
	if (ok) {
		result = JS_DupValue(ctx, frame[1].raw());
	} else if (!JS_HasException(ctx)) {
		result = JS_ThrowInternalError(ctx, "Sandbox: native call failed");
	}
	JS::ClearTemporaryValues(ctx);
	return result;
}

void classFinalizer(JSRuntime* runtime, JSValue value)
{
	ContextState* state = stateForRuntime(runtime);
	if (state == nullptr || !JS_IsObject(value)) {
		return;
	}
	JSObject* object = objectFromValue(value);
	if (state->releasingNatives.contains(object)) {
		return;
	}
	const JSClassID classId = JS_GetClassID(value);
	auto found = state->classes.find(classId);
	if (found != state->classes.end() && found->second != nullptr && found->second->cOps != nullptr
			&& found->second->cOps->finalize != nullptr) {
		try {
			JS::GCContext context;
			found->second->cOps->finalize(&context, object);
		} catch (...) {
			// Finalizers must not propagate into QuickJS teardown.
		}
	}
	state->reservedSlots.erase(object);
}

JSClassID ensureClass(JSContext* cx, const JSClass* clasp)
{
	if (clasp == nullptr) {
		return JS_INVALID_CLASS_ID;
	}
	ContextState* state = stateFor(cx);
	if (state == nullptr) {
		return JS_INVALID_CLASS_ID;
	}
	JSClassID classId = clasp->qjsClassId;
	if (classId == JS_INVALID_CLASS_ID) {
		classId = newClassIdCompat(cx, &classId);
		const_cast<JSClass*>(clasp)->qjsClassId = classId;
	}
	if (state->classes.find(classId) == state->classes.end()) {
		JSClassDef definition{};
		definition.class_name = clasp->name ? clasp->name : "SandboxClass";
		definition.finalizer = &classFinalizer;
		if (clasp->cOps != nullptr && clasp->cOps->call != nullptr) {
			definition.call = &classCallTrampoline;
		}
		if (JS_NewClass(JS_GetRuntime(cx), classId, &definition) < 0) {
			return JS_INVALID_CLASS_ID;
		}
		state->classes.emplace(classId, const_cast<JSClass*>(clasp));
	}
	return classId;
}

JSObject* newObjectWithClass(JSContext* cx, const JSClass* clasp, JSObject* proto)
{
	const JSClassID classId = ensureClass(cx, clasp);
	if (classId == JS_INVALID_CLASS_ID) {
		return nullptr;
	}
	JSValue protoValue = JS_NULL;
	JSValue ownedProto = JS_UNDEFINED;
	if (proto != nullptr) {
		protoValue = valueFromObject(proto);
	} else {
		JSValue plain = JS_NewObject(cx);
		ownedProto = JS_GetPrototype(cx, plain);
		JS_FreeValue(cx, plain);
		protoValue = ownedProto;
	}
	JSValue object = JS_NewObjectProtoClass(cx, protoValue, classId);
	if (!JS_IsUndefined(ownedProto)) {
		JS_FreeValue(cx, ownedProto);
	}
	if (JS_IsException(object)) {
		return nullptr;
	}
	addTemporary(cx, object);
	return objectFromValue(object);
}

} // namespace


namespace JS {

JSContext* currentContext() noexcept
{
	return g_currentContext;
}

void setCurrentContext(JSContext* cx) noexcept
{
	g_currentContext = cx;
}

void InitializeContext(JSContext* cx)
{
	if (cx == nullptr) {
		return;
	}
	stateFor(cx);
	JS_SetContextOpaque(cx, stateFor(cx));
}

void ClearTemporaryValues(JSContext* cx)
{
	ContextState* state = stateFor(cx);
	if (state == nullptr) {
		return;
	}
	for (JSValue value : state->temporaryValues) {
		JS_FreeValue(cx, value);
	}
	state->temporaryValues.clear();
	for (auto& handle : state->stringHandles) {
		if (handle && handle->cx != nullptr && JS_VALUE_HAS_REF_COUNT(handle->raw)) {
			JS_FreeValue(handle->cx, handle->raw);
		}
	}
	state->stringHandles.clear();
}

void ReleaseNativeObjects(JSContext* cx)
{
	ContextState* state = stateFor(cx);
	if (state == nullptr) {
		return;
	}
	std::vector<JSObject*> objects;
	objects.reserve(state->reservedSlots.size());
	for (const auto& entry : state->reservedSlots) {
		objects.push_back(entry.first);
	}
	for (JSObject* object : objects) {
		if (state->reservedSlots.find(object) == state->reservedSlots.end()
				|| state->releasingNatives.contains(object)) {
			continue;
		}
		state->releasingNatives.insert(object);
		const JSValue objectValue = JS_MKPTR(JS_TAG_OBJECT, object);
		const JSClassID classId = JS_GetClassID(objectValue);
		auto found = state->classes.find(classId);
		if (found != state->classes.end() && found->second != nullptr
				&& found->second->cOps != nullptr && found->second->cOps->finalize != nullptr) {
			try {
				JS::GCContext context;
				found->second->cOps->finalize(&context, object);
			} catch (...) {
				// A finalizer must not prevent the rest of the shutdown cleanup.
			}
		}
		state->reservedSlots.erase(object);
		state->releasingNatives.erase(object);
	}
}

void ShutdownContext(JSContext* cx)
{
	if (cx == nullptr) {
		return;
	}
	auto found = g_statesByContext.find(cx);
	if (found == g_statesByContext.end()) {
		return;
	}
	ContextState* state = found->second;
	g_statesByContext.erase(found);
	if (state != nullptr) {
		g_statesByRuntime.erase(state->runtime);
		delete state;
	}
}


Value::Value(JSContext* cx, JSValue raw, bool takeOwnership)
{
	reset(cx, raw, takeOwnership);
}

Value::Value(JSContext* cx, const Value& other)
{
	cx_ = cx ? cx : other.cx_;
	private_ = other.private_;
	if (private_ != nullptr) {
		raw_ = JS_UNDEFINED;
		owned_ = false;
		return;
	}
	if (cx_ != nullptr && JS_VALUE_HAS_REF_COUNT(other.raw_)) {
		raw_ = JS_DupValue(cx_, other.raw_);
		owned_ = true;
	} else {
		raw_ = other.raw_;
		owned_ = false;
	}
}

Value::Value(const Value& other)
{
	cx_ = other.cx_;
	private_ = other.private_;
	if (private_ != nullptr) {
		raw_ = JS_UNDEFINED;
		owned_ = false;
		return;
	}
	if (cx_ != nullptr && JS_VALUE_HAS_REF_COUNT(other.raw_)) {
		raw_ = JS_DupValue(cx_, other.raw_);
		owned_ = true;
	} else {
		raw_ = other.raw_;
		owned_ = false;
	}
}

Value::Value(Value&& other) noexcept
	: cx_(other.cx_), raw_(other.raw_), owned_(other.owned_), private_(other.private_)
{
	other.cx_ = nullptr;
	other.raw_ = JS_UNDEFINED;
	other.owned_ = false;
	other.private_ = nullptr;
}

Value::~Value()
{
	release();
}

Value& Value::operator=(const Value& other)
{
	if (this == &other) {
		return *this;
	}
	clear();
	cx_ = other.cx_;
	private_ = other.private_;
	if (private_ != nullptr) {
		return *this;
	}
	if (cx_ != nullptr && JS_VALUE_HAS_REF_COUNT(other.raw_)) {
		raw_ = JS_DupValue(cx_, other.raw_);
		owned_ = true;
	} else {
		raw_ = other.raw_;
		owned_ = false;
	}
	return *this;
}

Value& Value::operator=(Value&& other) noexcept
{
	if (this == &other) {
		return *this;
	}
	release();
	cx_ = other.cx_;
	raw_ = other.raw_;
	owned_ = other.owned_;
	private_ = other.private_;
	other.cx_ = nullptr;
	other.raw_ = JS_UNDEFINED;
	other.owned_ = false;
	other.private_ = nullptr;
	return *this;
}

void Value::reset(JSContext* cx, JSValue raw, bool takeOwnership)
{
	clear();
	cx_ = cx;
	if (takeOwnership) {
		raw_ = raw;
		owned_ = cx != nullptr && JS_VALUE_HAS_REF_COUNT(raw);
	} else if (cx != nullptr && JS_VALUE_HAS_REF_COUNT(raw)) {
		raw_ = JS_DupValue(cx, raw);
		owned_ = true;
	} else {
		raw_ = raw;
		owned_ = false;
	}
}

void Value::clear() noexcept
{
	if (owned_ && cx_ != nullptr && JS_VALUE_HAS_REF_COUNT(raw_)) {
		JS_FreeValue(cx_, raw_);
	}
	raw_ = JS_UNDEFINED;
	owned_ = false;
	private_ = nullptr;
}

void Value::release() noexcept
{
	if (owned_ && cx_ != nullptr && JS_VALUE_HAS_REF_COUNT(raw_)) {
		JS_FreeValue(cx_, raw_);
	}
	raw_ = JS_UNDEFINED;
	owned_ = false;
	private_ = nullptr;
	cx_ = nullptr;
}

JSValue Value::duplicate() const
{
	if (private_ != nullptr) {
		return JS_UNDEFINED;
	}
	if (cx_ != nullptr && JS_VALUE_HAS_REF_COUNT(raw_)) {
		return JS_DupValue(cx_, raw_);
	}
	return raw_;
}

void* Value::releasePrivate() noexcept
{
	void* result = private_;
	private_ = nullptr;
	return result;
}

void Value::setPrivate(void* pointer) noexcept
{
	clear();
	private_ = pointer;
}


ValueType Value::type() const
{
	switch (JS_VALUE_GET_NORM_TAG(raw_)) {
		case JS_TAG_UNDEFINED: return ValueType::Undefined;
		case JS_TAG_NULL: return ValueType::Null;
		case JS_TAG_BOOL: return ValueType::Boolean;
		case JS_TAG_INT: return ValueType::Int32;
		case JS_TAG_FLOAT64: return ValueType::Double;
		case JS_TAG_STRING:
		case JS_TAG_STRING_ROPE: return ValueType::String;
		case JS_TAG_SYMBOL: return ValueType::Symbol;
		case JS_TAG_BIG_INT:
		case JS_TAG_SHORT_BIG_INT: return ValueType::BigInt;
		case JS_TAG_OBJECT: return ValueType::Object;
		default: return ValueType::Undefined;
	}
}

bool Value::isUndefined() const { return JS_IsUndefined(raw_); }
bool Value::isNull() const { return JS_IsNull(raw_); }
bool Value::isNullOrUndefined() const { return JS_IsNull(raw_) || JS_IsUndefined(raw_); }
bool Value::isBoolean() const { return JS_IsBool(raw_); }
bool Value::isNumber() const { return JS_IsNumber(raw_); }
bool Value::isString() const { return JS_IsString(raw_); }
bool Value::isObject() const { return JS_IsObject(raw_); }
bool Value::isSymbol() const { return JS_IsSymbol(raw_); }
bool Value::isBigInt() const { return context() != nullptr && isBigIntCompat(context(), raw_); }

double Value::toNumber() const
{
	double result = 0.0;
	JSContext* cx = context();
	if (cx == nullptr || JS_ToFloat64(cx, &result, raw_) < 0) {
		return 0.0;
	}
	return result;
}

double Value::toDouble() const { return toNumber(); }

int32_t Value::toInt32() const
{
	int32_t result = 0;
	JSContext* cx = context();
	if (cx == nullptr || JS_ToInt32(cx, &result, raw_) < 0) {
		return 0;
	}
	return result;
}

bool Value::toBoolean() const
{
	JSContext* cx = context();
	return cx != nullptr && JS_ToBool(cx, raw_) > 0;
}

JSString* Value::toString() const
{
	return makeStringHandle(context(), raw_, false);
}

JSObject& Value::toObject() const
{
	return *objectFromValue(raw_);
}

JSObject* Value::toObjectOrNull() const
{
	return isObject() ? objectFromValue(raw_) : nullptr;
}

void Value::setUndefined()
{
	clear();
}

void Value::setNull()
{
	clear();
	raw_ = JS_NULL;
}

void Value::setBoolean(bool value)
{
	clear();
	raw_ = JS_NewBool(cx_ ? cx_ : currentContext(), value);
}

void Value::setNumber(double value)
{
	clear();
	raw_ = JS_NewFloat64(cx_ ? cx_ : currentContext(), value);
}

void Value::setDouble(double value)
{
	setNumber(value);
}

void Value::setInt32(int32_t value)
{
	clear();
	raw_ = JS_NewInt32(cx_ ? cx_ : currentContext(), value);
}

void Value::setString(JSString* value)
{
	if (value == nullptr) {
		setUndefined();
		return;
	}
	clear();
	cx_ = cx_ ? cx_ : (value->cx ? value->cx : currentContext());
	if (cx_ != nullptr) {
		raw_ = JS_DupValue(cx_, value->raw);
		owned_ = JS_VALUE_HAS_REF_COUNT(raw_);
	} else {
		raw_ = value->raw;
		owned_ = false;
	}
}

void Value::setString(const RootedString& value)
{
	if (!value) {
		setUndefined();
		return;
	}
	clear();
	cx_ = cx_ ? cx_ : value.context();
	if (cx_ != nullptr) {
		raw_ = JS_DupValue(cx_, value.raw());
		owned_ = JS_VALUE_HAS_REF_COUNT(raw_);
	}
}

void Value::setObject(JSObject& value)
{
	clear();
	cx_ = cx_ ? cx_ : currentContext();
	if (cx_ == nullptr) {
		return;
	}
	raw_ = JS_DupValue(cx_, JS_MKPTR(JS_TAG_OBJECT, &value));
	owned_ = true;
}

void Value::setObjectOrNull(JSObject* value)
{
	if (value == nullptr) {
		setNull();
		return;
	}
	setObject(*value);
}

void Value::set(const Value& value)
{
	if (this == &value) {
		return;
	}
	JSContext* target = cx_ ? cx_ : value.cx_;
	clear();
	cx_ = target;
	private_ = value.private_;
	if (private_ != nullptr) {
		return;
	}
	if (cx_ != nullptr && JS_VALUE_HAS_REF_COUNT(value.raw_)) {
		raw_ = JS_DupValue(cx_, value.raw_);
		owned_ = true;
	} else {
		raw_ = value.raw_;
		owned_ = false;
	}
}


RootedObject::RootedObject(JSContext* cx) : cx_(cx), raw_(JS_UNDEFINED) {}

RootedObject::RootedObject(JSContext* cx, JSObject* object) : cx_(cx)
{
	set(object);
}

RootedObject::RootedObject(JSContext* cx, const Value& value) : cx_(cx)
{
	if (value.isObject()) {
		raw_ = JS_DupValue(cx_, value.raw());
	} else {
		raw_ = JS_UNDEFINED;
	}
}

RootedObject::RootedObject(JSContext* cx, const RootedObject& other) : cx_(cx)
{
	if (other.cx_ != nullptr && !JS_IsUndefined(other.raw_)) {
		raw_ = JS_DupValue(cx_, other.raw_);
	}
}

RootedObject::RootedObject(RootedObject&& other) noexcept : cx_(other.cx_), raw_(other.raw_)
{
	other.cx_ = nullptr;
	other.raw_ = JS_UNDEFINED;
}

RootedObject::~RootedObject()
{
	if (cx_ != nullptr && !JS_IsUndefined(raw_) && JS_VALUE_HAS_REF_COUNT(raw_)) {
		JS_FreeValue(cx_, raw_);
	}
}

void RootedObject::set(JSObject* object)
{
	if (cx_ != nullptr && !JS_IsUndefined(raw_) && JS_VALUE_HAS_REF_COUNT(raw_)) {
		JS_FreeValue(cx_, raw_);
	}
	raw_ = JS_UNDEFINED;
	if (object != nullptr && cx_ != nullptr) {
		raw_ = JS_DupValue(cx_, JS_MKPTR(JS_TAG_OBJECT, object));
	}
}

RootedObject& RootedObject::operator=(JSObject* object)
{
	set(object);
	return *this;
}

RootedObject& RootedObject::operator=(const Value& value)
{
	if (cx_ != nullptr && !JS_IsUndefined(raw_) && JS_VALUE_HAS_REF_COUNT(raw_)) {
		JS_FreeValue(cx_, raw_);
	}
	raw_ = JS_UNDEFINED;
	if (value.isObject() && cx_ != nullptr) {
		raw_ = JS_DupValue(cx_, value.raw());
	}
	return *this;
}

RootedObject& RootedObject::operator=(const RootedObject& other)
{
	if (this == &other) {
		return *this;
	}
	if (cx_ != nullptr && !JS_IsUndefined(raw_) && JS_VALUE_HAS_REF_COUNT(raw_)) {
		JS_FreeValue(cx_, raw_);
	}
	cx_ = other.cx_;
	raw_ = JS_UNDEFINED;
	if (cx_ != nullptr && !JS_IsUndefined(other.raw_)) {
		raw_ = JS_DupValue(cx_, other.raw_);
	}
	return *this;
}

RootedObject& RootedObject::operator=(RootedObject&& other) noexcept
{
	if (this == &other) {
		return *this;
	}
	if (cx_ != nullptr && !JS_IsUndefined(raw_) && JS_VALUE_HAS_REF_COUNT(raw_)) {
		JS_FreeValue(cx_, raw_);
	}
	cx_ = other.cx_;
	raw_ = other.raw_;
	other.cx_ = nullptr;
	other.raw_ = JS_UNDEFINED;
	return *this;
}

JSObject* RootedObject::get() const noexcept
{
	return objectFromValue(raw_);
}

JSObject& RootedObject::operator*() const noexcept
{
	return *static_cast<JSObject*>(JS_VALUE_GET_PTR(raw_));
}

RootedString::RootedString(JSContext* cx) : value_(cx) {}

RootedString::RootedString(JSContext* cx, JSString* string)
{
	if (string != nullptr && !JS_IsUndefined(string->raw)) {
		value_ = Value(cx, string->raw, false);
	} else {
		value_ = Value(cx);
	}
}

RootedString::RootedString(JSContext* cx, const Value& value) : value_(value.isString() ? Value(cx, value) : Value(cx)) {}

RootedString::RootedString(const RootedString& other) : value_(other.value_) {}
RootedString::RootedString(RootedString&& other) noexcept : value_(std::move(other.value_)) {}

RootedString& RootedString::operator=(JSString* string)
{
	if (string != nullptr && !JS_IsUndefined(string->raw)) {
		value_ = Value(string->cx ? string->cx : value_.context(), string->raw, false);
	} else {
		value_.setUndefined();
	}
	return *this;
}

RootedString& RootedString::operator=(const RootedString& other)
{
	value_ = other.value_;
	return *this;
}

RootedString& RootedString::operator=(RootedString&& other) noexcept
{
	value_ = std::move(other.value_);
	return *this;
}

JSString* RootedString::get() const
{
	if (!value_.isString()) {
		return nullptr;
	}
	return makeStringHandle(value_.context(), value_.raw(), false);
}

bool RootedValueVector::resize(std::size_t size)
{
	try {
		values_.resize(size, Value(cx_));
		return true;
	} catch (...) {
		return false;
	}
}

Value& CallArgs::get(unsigned index) const
{
	if (vp_ == nullptr) {
		static thread_local Value undefined;
		return undefined;
	}
	if (index < argc_) {
		return vp_[3 + index];
	}
	return vp_[3 + argc_];
}

Value& CallArgs::thisv() const
{
	return vp_ != nullptr ? vp_[2] : get(0);
}

Value& CallArgs::calleev() const
{
	return vp_ != nullptr ? vp_[0] : get(0);
}

MutableHandleValue CallArgs::rval() const
{
	return MutableHandleValue(vp_ != nullptr ? &vp_[1] : nullptr);
}

CallArgs CallArgsFromVp(unsigned argc, Value* vp)
{
	JSContext* cx = nullptr;
	if (vp != nullptr) {
		cx = vp[1].ownContext();
	}
	if (cx == nullptr) {
		cx = currentContext();
	}
	return CallArgs(cx, argc, vp);
}


Value UndefinedValue() { return Value(); }
Value NullValue() { Value result; result.setNull(); return result; }
Value BooleanValue(bool value) { Value result; result.setBoolean(value); return result; }
Value NumberValue(double value) { Value result; result.setNumber(value); return result; }
Value Int32Value(int32_t value) { Value result; result.setInt32(value); return result; }
Value TrueValue() { return BooleanValue(true); }
Value FalseValue() { return BooleanValue(false); }

Value ObjectValue(JSObject& object)
{
	JSContext* cx = currentContext();
	Value result;
	if (cx != nullptr) {
		result = Value(cx, JS_MKPTR(JS_TAG_OBJECT, &object), false);
	}
	return result;
}

Value ObjectValue(JSObject* object)
{
	if (object == nullptr) {
		return NullValue();
	}
	return ObjectValue(*object);
}

Value ObjectValue(const RootedObject& object)
{
	if (!object) {
		return NullValue();
	}
	if (object.context() != nullptr) {
		return Value(object.context(), JS_MKPTR(JS_TAG_OBJECT, object.get()), false);
	}
	return ObjectValue(*object.get());
}

Value ObjectOrNullValue(JSObject* object)
{
	if (object == nullptr) {
		return NullValue();
	}
	return ObjectValue(*object);
}

Value StringValue(JSString* string)
{
	if (string == nullptr) {
		return UndefinedValue();
	}
	JSContext* cx = string->cx ? string->cx : currentContext();
	if (cx == nullptr) {
		return UndefinedValue();
	}
	return Value(cx, string->raw, false);
}

Value StringValue(const RootedString& string)
{
	if (!string) {
		return UndefinedValue();
	}
	return Value(string.context(), string.raw(), false);
}

Value PrivateValue(void* pointer)
{
	Value result;
	result.setPrivate(pointer);
	return result;
}

void* GetReservedSlotPointer(JSObject* object, uint32_t slot)
{
	if (object == nullptr) {
		return nullptr;
	}
	ContextState* state = stateFor(currentContext());
	if (state == nullptr) {
		return nullptr;
	}
	auto found = state->reservedSlots.find(object);
	if (found == state->reservedSlots.end() || slot >= found->second.size()) {
		return nullptr;
	}
	return found->second[slot];
}

JSObject* NewArrayObject(JSContext* cx, std::size_t size)
{
	JSValue array = JS_NewArray(cx);
	if (JS_IsException(array)) {
		return nullptr;
	}
	if (size > 0) {
		JS_SetPropertyStr(cx, array, "length", JS_NewInt32(cx, static_cast<int32_t>(size)));
	}
	addTemporary(cx, array);
	return objectFromValue(array);
}

static JSValue constructGlobal(JSContext* cx, const char* name)
{
	JSValue global = JS_GetGlobalObject(cx);
	JSValue ctor = JS_GetPropertyStr(cx, global, name);
	JS_FreeValue(cx, global);
	if (JS_IsException(ctor) || !JS_IsFunction(cx, ctor)) {
		JS_FreeValue(cx, ctor);
		return JS_EXCEPTION;
	}
	JSValue result = JS_CallConstructor(cx, ctor, 0, nullptr);
	JS_FreeValue(cx, ctor);
	return result;
}

JSObject* NewMapObject(JSContext* cx)
{
	JSValue value = constructGlobal(cx, "Map");
	if (JS_IsException(value)) {
		return nullptr;
	}
	addTemporary(cx, value);
	return objectFromValue(value);
}

JSObject* NewSetObject(JSContext* cx)
{
	JSValue value = constructGlobal(cx, "Set");
	if (JS_IsException(value)) {
		return nullptr;
	}
	addTemporary(cx, value);
	return objectFromValue(value);
}


bool IsArrayObject(JSContext* cx, const Value& value, bool* result)
{
	if (result == nullptr) return false;
	const int status = isArrayCompat(cx, value.raw());
	if (status < 0) return false;
	*result = status != 0;
	return true;
}

bool IsArrayObject(JSContext* cx, JSObject* object, bool* result)
{
	if (result == nullptr) return false;
	if (object == nullptr) {
		*result = false;
		return true;
	}
	const int status = isArrayCompat(cx, valueFromObject(object));
	if (status < 0) return false;
	*result = status != 0;
	return true;
}

bool GetArrayLength(JSContext* cx, JSObject* object, uint32_t* length)
{
	if (object == nullptr || length == nullptr) return false;
	JSValue lengthValue = JS_GetPropertyStr(cx, valueFromObject(object), "length");
	if (JS_IsException(lengthValue)) return false;
	int32_t count = 0;
	const int status = JS_ToInt32(cx, &count, lengthValue);
	JS_FreeValue(cx, lengthValue);
	if (status < 0 || count < 0) return false;
	*length = static_cast<uint32_t>(count);
	return true;
}

bool IsCallable(JSObject* object)
{
	JSContext* cx = currentContext();
	if (object == nullptr || cx == nullptr) return false;
	return JS_IsFunction(cx, valueFromObject(object)) != 0;
}

static bool isBuiltinInstance(JSContext* cx, JSObject* object, const char* name, bool* result)
{
	if (result == nullptr) return false;
	if (object == nullptr) {
		*result = false;
		return true;
	}
	JSValue global = JS_GetGlobalObject(cx);
	JSValue ctor = JS_GetPropertyStr(cx, global, name);
	JS_FreeValue(cx, global);
	if (JS_IsException(ctor)) return false;
	const int status = JS_IsInstanceOf(cx, valueFromObject(object), ctor);
	JS_FreeValue(cx, ctor);
	if (status < 0) return false;
	*result = status != 0;
	return true;
}

bool IsMapObject(JSContext* cx, JSObject* object, bool* result)
{
	return isBuiltinInstance(cx, object, "Map", result);
}

bool IsSetObject(JSContext* cx, JSObject* object, bool* result)
{
	return isBuiltinInstance(cx, object, "Set", result);
}

static bool callMethod(JSContext* cx, JSObject* target, const char* method, int argc,
					   JSValueConst* argv, JSValue* result)
{
	JSValue object = valueFromObject(target);
	JSValue function = JS_GetPropertyStr(cx, object, method);
	if (JS_IsException(function)) return false;
	JSValue value = JS_Call(cx, function, object, argc, argv);
	JS_FreeValue(cx, function);
	if (JS_IsException(value)) return false;
	if (result != nullptr) {
		*result = value;
	} else {
		JS_FreeValue(cx, value);
	}
	return true;
}

static bool makeArrayFromIterator(JSContext* cx, JSObject* object, const char* iteratorMethod, Value* out)
{
	JSValue iterator = JS_UNDEFINED;
	if (!callMethod(cx, object, iteratorMethod, 0, nullptr, &iterator)) {
		return false;
	}
	JSValue global = JS_GetGlobalObject(cx);
	JSValue arrayCtor = JS_GetPropertyStr(cx, global, "Array");
	JS_FreeValue(cx, global);
	if (JS_IsException(arrayCtor)) {
		JS_FreeValue(cx, iterator);
		return false;
	}
	JSValue from = JS_GetPropertyStr(cx, arrayCtor, "from");
	JS_FreeValue(cx, arrayCtor);
	if (JS_IsException(from)) {
		JS_FreeValue(cx, iterator);
		return false;
	}
	JSValue argv[1] = { iterator };
	JSValue array = JS_Call(cx, from, JS_UNDEFINED, 1, argv);
	JS_FreeValue(cx, from);
	JS_FreeValue(cx, iterator);
	if (JS_IsException(array)) return false;
	if (out != nullptr) {
		*out = Value(cx, array, true);
	} else {
		JS_FreeValue(cx, array);
	}
	return true;
}

bool MapSet(JSContext* cx, JSObject* map, const Value& key, const Value& value)
{
	JSValue argv[2] = { key.raw(), value.raw() };
	return callMethod(cx, map, "set", 2, argv, nullptr);
}

bool MapGet(JSContext* cx, JSObject* map, const Value& key, Value* value)
{
	JSValue argv[1] = { key.raw() };
	JSValue result = JS_UNDEFINED;
	if (!callMethod(cx, map, "get", 1, argv, &result)) return false;
	if (value != nullptr) {
		*value = Value(cx, result, true);
	} else {
		JS_FreeValue(cx, result);
	}
	return true;
}

uint32_t MapSize(JSContext* cx, JSObject* map)
{
	JSValue sizeValue = JS_GetPropertyStr(cx, valueFromObject(map), "size");
	if (JS_IsException(sizeValue)) return 0;
	int32_t result = 0;
	JS_ToInt32(cx, &result, sizeValue);
	JS_FreeValue(cx, sizeValue);
	return result > 0 ? static_cast<uint32_t>(result) : 0;
}

bool MapKeys(JSContext* cx, JSObject* map, Value* keys)
{
	return makeArrayFromIterator(cx, map, "keys", keys);
}

bool SetAdd(JSContext* cx, JSObject* set, const Value& value)
{
	JSValue argv[1] = { value.raw() };
	return callMethod(cx, set, "add", 1, argv, nullptr);
}

bool SetKeys(JSContext* cx, JSObject* set, Value* keys)
{
	return makeArrayFromIterator(cx, set, "values", keys);
}

JSString* ToString(JSContext* cx, const Value& value)
{
	if (cx == nullptr) return nullptr;
	JSValue string = JS_ToString(cx, value.raw());
	if (JS_IsException(string)) return nullptr;
	return makeStringHandle(cx, string, true);
}




} // namespace JS

JSObject* MhJS_NewPlainObject(JSContext* cx)
{
	JSValue value = JS_NewObject(cx);
	if (JS_IsException(value)) return nullptr;
	addTemporary(cx, value);
	return objectFromValue(value);
}

JSObject* MhJS_NewObject(JSContext* cx, const JSClass* clasp)
{
	return newObjectWithClass(cx, clasp, nullptr);
}

JSObject* MhJS_NewObjectWithGivenProto(JSContext* cx, const JSClass* clasp, JSObject* proto)
{
	return newObjectWithClass(cx, clasp, proto);
}

bool MhJS_GetProperty(JSContext* cx, JSObject* object, const char* name, JS::Value* value)
{
	if (object == nullptr || value == nullptr) return false;
	JSValue result = JS_GetPropertyStr(cx, valueFromObject(object), name);
	if (JS_IsException(result)) return false;
	value->reset(cx, result, true);
	return true;
}

bool MhJS_GetProperty(JSContext* cx, JSObject* object, const char* name, JS::MutableHandleValue value)
{
	if (!value) return false;
	return MhJS_GetProperty(cx, object, name, &value.get());
}

bool MhJS_SetProperty(JSContext* cx, JSObject* object, const char* name, const JS::Value& value)
{
	if (object == nullptr) return false;
	return JS_SetPropertyStr(cx, valueFromObject(object), name, value.duplicate()) >= 0;
}

bool MhJS_HasProperty(JSContext* cx, JSObject* object, const char* name, bool* found)
{
	if (object == nullptr || found == nullptr) return false;
	JSAtom atom = JS_NewAtom(cx, name);
	if (atom == JS_ATOM_NULL) return false;
	const int status = JS_HasProperty(cx, valueFromObject(object), atom);
	JS_FreeAtom(cx, atom);
	if (status < 0) return false;
	*found = status != 0;
	return true;
}

bool MhJS_GetElement(JSContext* cx, JSObject* object, uint32_t index, JS::Value* value)
{
	if (object == nullptr || value == nullptr) return false;
	JSValue result = JS_GetPropertyUint32(cx, valueFromObject(object), index);
	if (JS_IsException(result)) return false;
	value->reset(cx, result, true);
	return true;
}

bool MhJS_GetElement(JSContext* cx, JSObject* object, uint32_t index, JS::MutableHandleValue value)
{
	if (!value) return false;
	return MhJS_GetElement(cx, object, index, &value.get());
}

bool MhJS_SetElement(JSContext* cx, JSObject* object, uint32_t index, const JS::Value& value)
{
	if (object == nullptr) return false;
	return JS_SetPropertyUint32(cx, valueFromObject(object), index, value.duplicate()) >= 0;
}

static bool definePropertyValue(JSContext* cx, JSObject* object, const char* name,
								const JS::Value& value, unsigned flags)
{
	if (object == nullptr) return false;
	return JS_DefinePropertyValueStr(cx, valueFromObject(object), name,
			value.duplicate(), quickPropertyFlags(flags)) >= 0;
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, const JS::Value& value, unsigned flags)
{
	return definePropertyValue(cx, object, name, value, flags);
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, bool value, unsigned flags)
{
	return definePropertyValue(cx, object, name, JS::BooleanValue(value), flags);
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, int value, unsigned flags)
{
	return definePropertyValue(cx, object, name, JS::Int32Value(value), flags);
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, unsigned value, unsigned flags)
{
	return definePropertyValue(cx, object, name, JS::NumberValue(static_cast<double>(value)), flags);
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, double value, unsigned flags)
{
	return definePropertyValue(cx, object, name, JS::NumberValue(value), flags);
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, JSString* value, unsigned flags)
{
	return definePropertyValue(cx, object, name, JS::StringValue(value), flags);
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, const JS::RootedString& value, unsigned flags)
{
	return definePropertyValue(cx, object, name, JS::StringValue(value), flags);
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, JSObject* value, unsigned flags)
{
	return definePropertyValue(cx, object, name, JS::ObjectOrNullValue(value), flags);
}

bool MhJS_DefineProperty(JSContext* cx, JSObject* object, const char* name, const JS::RootedObject& value, unsigned flags)
{
	return definePropertyValue(cx, object, name, JS::ObjectOrNullValue(value.get()), flags);
}


bool MhJS_DefineFunction(JSContext* cx, JSObject* object, const char* name, JS::JSNative call,
					   unsigned nargs, unsigned flags)
{
	if (object == nullptr) return false;
	JSValue function = makeFunctionValue(cx, name, call, nargs, false);
	if (JS_IsUndefined(function) || JS_IsException(function)) {
		return false;
	}
	const bool ok = JS_DefinePropertyValueStr(cx, valueFromObject(object), name,
			function, quickPropertyFlags(flags)) >= 0;
	return ok;
}

bool MhJS_DefineFunctions(JSContext* cx, JSObject* object, const JS::JSFunctionSpec* specs)
{
	if (specs == nullptr) return true;
	for (const JS::JSFunctionSpec* spec = specs; spec->name != nullptr; ++spec) {
		if (!MhJS_DefineFunction(cx, object, spec->name, spec->call, spec->nargs, spec->flags)) {
			return false;
		}
	}
	return true;
}

JSObject* MhJS_NewFunction(JSContext* cx, JS::JSNative call, unsigned nargs, unsigned flags, const char* name)
{
	(void)flags;
	JSValue function = makeFunctionValue(cx, name ? name : "", call, nargs, false);
	if (JS_IsUndefined(function) || JS_IsException(function)) {
		return nullptr;
	}
	addTemporary(cx, function);
	return objectFromValue(function);
}

JSObject* MhJS_GetFunctionObject(JSObject* function)
{
	return function;
}

bool MhJS_DefineProperties(JSContext* cx, JSObject* object, const JS::JSPropertySpec* specs)
{
	if (specs == nullptr) return true;
	for (const JS::JSPropertySpec* spec = specs; spec->name != nullptr; ++spec) {
		JSValue getter = spec->getter != nullptr
				? makeFunctionValue(cx, spec->name, spec->getter, 0, false)
				: JS_UNDEFINED;
		JSValue setter = spec->setter != nullptr
				? makeFunctionValue(cx, spec->name, spec->setter, 1, false)
				: JS_UNDEFINED;
		if (JS_IsException(getter) || JS_IsException(setter)) {
			if (!JS_IsUndefined(getter)) JS_FreeValue(cx, getter);
			if (!JS_IsUndefined(setter)) JS_FreeValue(cx, setter);
			return false;
		}
		JSAtom atom = JS_NewAtom(cx, spec->name);
		if (atom == JS_ATOM_NULL) return false;
		const int status = JS_DefinePropertyGetSet(cx, valueFromObject(object), atom,
				getter, setter, quickPropertyFlags(spec->flags));
		JS_FreeAtom(cx, atom);
		if (status < 0) return false;
	}
	return true;
}

void MhJS_SetReservedSlot(JSObject* object, uint32_t slot, const JS::Value& value)
{
	if (object == nullptr) return;
	JSContext* cx = JS::currentContext();
	ContextState* state = stateFor(cx);
	if (state == nullptr) return;
	JS::Value copy = value;
	void* pointer = copy.releasePrivate();
	auto& slots = state->reservedSlots[object];
	if (slots.size() <= slot) {
		slots.resize(slot + 1, nullptr);
	}
	slots[slot] = pointer;
}

bool MhJS_GetReservedSlot(JSContext* cx, JSObject* object, uint32_t slot, JS::Value* value)
{
	(void)cx;
	if (value == nullptr) return false;
	void* pointer = JS::GetReservedSlotPointer(object, slot);
	*value = JS::PrivateValue(pointer);
	return true;
}

JSObject* MhJS_InitClass(JSContext* cx, JSObject* moduleObject, JSClass* clasp, JSObject* parentProto,
					   const char* name, JS::JSNative constructor, unsigned nargs,
					   const JS::JSPropertySpec* ps, const JS::JSFunctionSpec* fs,
					   const JS::JSPropertySpec* staticPs, const JS::JSFunctionSpec* staticFs)
{
	if (clasp == nullptr) return nullptr;
	const JSClassID classId = ensureClass(cx, clasp);
	if (classId == JS_INVALID_CLASS_ID) return nullptr;

	JSObject* prototype = parentProto;
	if (prototype == nullptr) {
		prototype = newObjectWithClass(cx, clasp, nullptr);
		if (prototype == nullptr) return nullptr;
		JS_SetClassProto(cx, classId, JS_DupValue(cx, valueFromObject(prototype)));
	}
	if (ps != nullptr && !MhJS_DefineProperties(cx, prototype, ps)) {
		return nullptr;
	}
	if (fs != nullptr && !MhJS_DefineFunctions(cx, prototype, fs)) {
		return nullptr;
	}

	JSValue ctor = makeFunctionValue(cx, name, constructor, nargs, true);
	if (JS_IsUndefined(ctor) || JS_IsException(ctor)) {
		return nullptr;
	}
	if (JS_SetConstructor(cx, ctor, valueFromObject(prototype)) < 0) {
		JS_FreeValue(cx, ctor);
		return nullptr;
	}
	JSObject* ctorObject = objectFromValue(ctor);
	if (ctorObject != nullptr) {
		if (staticPs != nullptr && !MhJS_DefineProperties(cx, ctorObject, staticPs)) {
			JS_FreeValue(cx, ctor);
			return nullptr;
		}
		if (staticFs != nullptr && !MhJS_DefineFunctions(cx, ctorObject, staticFs)) {
			JS_FreeValue(cx, ctor);
			return nullptr;
		}
	}
	if (moduleObject != nullptr && name != nullptr) {
		JS_SetPropertyStr(cx, valueFromObject(moduleObject), name, JS_DupValue(cx, ctor));
	}
	addTemporary(cx, ctor);
	return ctorObject;
}

JSString* MhJS_NewStringCopyN(JSContext* cx, const char* data, std::size_t length)
{
	const JSValue value = JS_NewStringLen(cx, data ? data : "", data ? length : 0);
	if (JS_IsException(value)) return nullptr;
	return makeStringHandle(cx, value, true);
}

JSString* MhJS_NewStringCopyZ(JSContext* cx, const char* data)
{
	return MhJS_NewStringCopyN(cx, data, data ? std::strlen(data) : 0);
}

JSString* MhJS_NewStringCopyUTF8N(JSContext* cx, const JS::UTF8Chars& chars)
{
	return MhJS_NewStringCopyN(cx, chars.data(), chars.size());
}

JSString* MhJS_NewUCStringCopyN(JSContext* cx, const char16_t* data, std::size_t length)
{
	std::string utf8;
	utf8.reserve(length);
	for (std::size_t i = 0; i < length; ++i) {
		uint32_t codePoint = data[i];
		if (codePoint >= 0xD800 && codePoint <= 0xDBFF && i + 1 < length) {
			const uint32_t low = data[++i];
			if (low >= 0xDC00 && low <= 0xDFFF) {
				codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
			}
		}
		if (codePoint <= 0x7F) {
			utf8.push_back(static_cast<char>(codePoint));
		} else if (codePoint <= 0x7FF) {
			utf8.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
			utf8.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
		} else if (codePoint <= 0xFFFF) {
			utf8.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
			utf8.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
			utf8.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
		} else {
			utf8.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
			utf8.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
			utf8.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
			utf8.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
		}
	}
	return MhJS_NewStringCopyN(cx, utf8.data(), utf8.size());
}

JSString* MhJS_GetEmptyString(JSContext* cx)
{
	return MhJS_NewStringCopyN(cx, "", 0);
}


bool MhJS_InstanceOf(JSContext* cx, JSObject* object, const JSClass* clasp, JSObject** proto)
{
	if (proto != nullptr) *proto = nullptr;
	if (cx == nullptr || object == nullptr || clasp == nullptr) return false;
	const JSClassID classId = ensureClass(cx, clasp);
	if (classId == JS_INVALID_CLASS_ID) return false;
	return JS_GetClassID(valueFromObject(object)) == classId;
}

bool MhJS_ObjectIsFunction(JSObject* object)
{
	JSContext* cx = JS::currentContext();
	if (cx == nullptr || object == nullptr) return false;
	return JS_IsFunction(cx, valueFromObject(object)) != 0;
}

bool MhJS_CallFunctionValue(JSContext* cx, JSObject* thisObject, const JS::Value& callable,
						  const JS::HandleValueArray& args, JS::MutableHandleValue result)
{
	if (cx == nullptr) return false;
	std::vector<JSValue> argv;
	argv.reserve(args.length());
	for (unsigned i = 0; i < args.length(); ++i) {
		argv.push_back(args[i].raw());
	}
	JSValue returnValue = JS_Call(cx, callable.raw(),
			thisObject != nullptr ? valueFromObject(thisObject) : JS_UNDEFINED,
			static_cast<int>(argv.size()), argv.empty() ? nullptr : argv.data());
	if (JS_IsException(returnValue)) return false;
	if (result) {
		result.get().reset(cx, returnValue, true);
	} else {
		JS_FreeValue(cx, returnValue);
	}
	return true;
}

void MhJS_ReportErrorASCII(JSContext* cx, const char* format, ...)
{
	if (cx == nullptr || format == nullptr) return;
	char buffer[2048] = {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(buffer, sizeof(buffer), format, args);
	va_end(args);
	JS_ThrowInternalError(cx, "%s", buffer);
}

bool MhJS_IsExceptionPending(JSContext* cx)
{
	return cx != nullptr && JS_HasException(cx) != 0;
}

void MhJS_ClearPendingException(JSContext* cx)
{
	if (cx == nullptr) return;
	if (JS_HasException(cx)) {
		JSValue exception = JS_GetException(cx);
		JS_FreeValue(cx, exception);
	}
}

bool MhJS_GetPendingException(JSContext* cx, JS::MutableHandleValue* exception)
{
	if (cx == nullptr || exception == nullptr || !JS_HasException(cx)) return false;
	JSValue value = JS_GetException(cx);
	(*exception).get().reset(cx, value, true);
	return true;
}

