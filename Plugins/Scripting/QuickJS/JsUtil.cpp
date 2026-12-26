#include "JsUtil.hpp"
#include "JsBindingRuntime.hpp"
#include "JsException.hpp"
#include <algorithm>
#include <exception>

namespace JS {

namespace {

std::vector<ClassCreator*>& classCreatorRegistry()
{
	static std::vector<ClassCreator*> registry;
	return registry;
}

} // namespace

ClassCreator::ClassCreator()
{
	classCreatorRegistry().push_back(this);
}

ClassCreator::~ClassCreator()
{
	auto& registry = classCreatorRegistry();
	const auto found = std::find(registry.begin(), registry.end(), this);
	if (found != registry.end()) {
		registry.erase(found);
	}
}

void clearAllClassPrototypes()
{
	for (ClassCreator* creator : classCreatorRegistry()) {
		if (creator != nullptr) {
			creator->prototype.reset();
		}
	}
}

JSObject* ClassCreator::registerToJS(JSContext* cx, JS::HandleObject obj)
{
	setCurrentContext(cx);
	JSObject* toReturn = JS_InitClass(cx, obj, &protoClass, nullptr, name.c_str(), constructor, nargs,
			ps.data(), fs.data(), static_ps.data(), static_fs.data());
	if (toReturn == nullptr) {
		return nullptr;
	}
	JS_SetProperty(cx, obj, name.c_str(), JS::ObjectOrNullValue(toReturn));
	return toReturn;
}

JSObject* ClassCreator::registerToJS(JSContext* cx, JS::HandleObject obj, JS::HandleObject prototype)
{
	setCurrentContext(cx);
	JS_DefineFunctions(cx, prototype, fs.data());
	JS_DefineProperties(cx, prototype, ps.data());
	JSObject* toReturn = JS_InitClass(cx, obj, &protoClass, prototype, name.c_str(), constructor, nargs,
			ps.data(), fs.data(), static_ps.data(), static_fs.data());
	if (toReturn == nullptr) {
		return nullptr;
	}
	JS_SetProperty(cx, obj, name.c_str(), JS::ObjectOrNullValue(toReturn));
	return toReturn;
}

JSValue translateCurrentExceptionToJs(JSContext* cx) noexcept
{
	if (cx == nullptr) {
		return JS_EXCEPTION;
	}
	try {
		throw;
	} catch (const JS::Exception& e) {
		if (JS_HasException(cx)) {
			return JS_EXCEPTION;
		}
		return JS_ThrowInternalError(cx, "%s", e.what());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

bool executeJSNative(const JSNativeFunctionWrapper& fun, JSContext* cx, unsigned argc, JS::Value* vp)
{
	try {
		return fun(cx, argc, vp);
	} catch (...) {
		(void)translateCurrentExceptionToJs(cx);
		return false;
	}
}

std::string JsToNativeString(JSContext* cx, JSString* jsstring)
{
	if (cx == nullptr || jsstring == nullptr || JS_IsUndefined(jsstring->raw)) {
		return {};
	}
	std::size_t length = 0;
	const char* text = JS_ToCStringLen2(cx, &length, jsstring->raw, 0);
	if (text == nullptr) {
		return {};
	}
	std::string result(text, length);
	JS_FreeCString(cx, text);
	return result;
}

} // namespace JS
