#include "JsException.hpp"
#include "JsUtil.hpp"
#include <sstream>

namespace JS {

namespace {

std::string describeValue(JSContext* cx, JSValue value)
{
	std::stringstream stream;
	if (JS_IsError(cx, value)) {
		JSValue stack = JS_GetPropertyStr(cx, value, "stack");
		if (!JS_IsException(stack) && !JS_IsUndefined(stack)) {
			const char* text = JS_ToCString(cx, stack);
			if (text != nullptr) {
				stream << text;
				JS_FreeCString(cx, text);
			}
		}
		JS_FreeValue(cx, stack);
	}
	if (stream.str().empty()) {
		JSValue string = JS_ToString(cx, value);
		if (!JS_IsException(string)) {
			const char* text = JS_ToCString(cx, string);
			if (text != nullptr) {
				stream << text;
				JS_FreeCString(cx, text);
			}
			JS_FreeValue(cx, string);
		} else {
			JS_ClearPendingException(cx);
		}
	}
	if (stream.str().empty()) {
		stream << "JavaScript exception";
	}
	return stream.str();
}

} // namespace

Exception::Exception(JSContext* cx)
{
	if (cx != nullptr && JS_HasException(cx)) {
		JSValue exception = JS_GetException(cx);
		err_str = "JavaScript error: " + describeValue(cx, exception);
		JS_FreeValue(cx, exception);
	} else {
		err_str = "JavaScript error";
	}
}

Exception::Exception(JSContext* cx, JS::HandleValue error)
{
	err_str = "JavaScript error: " + describeValue(cx, error.raw());
}

const char* Exception::what() const noexcept
{
	return err_str.c_str();
}

} // namespace JS
