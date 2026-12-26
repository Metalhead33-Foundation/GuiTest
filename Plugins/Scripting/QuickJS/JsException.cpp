#include "JsException.hpp"
#include "JsUtil.hpp"
#include <sstream>

namespace JS {

namespace {

template <typename Val = JSValue>
bool isErrorCompat(JSContext* cx, Val value)
{
	if constexpr (requires(Val v) { JS_IsError(v); }) {
		(void)cx;
		return JS_IsError(value);
	} else {
		return JS_IsError(cx, value);
	}
}

std::string describeValue(JSContext* cx, JSValue value)
{
	std::string message;
	std::string stackText;
	if (isErrorCompat(cx, value)) {
		JSValue stack = JS_GetPropertyStr(cx, value, "stack");
		if (!JS_IsException(stack) && !JS_IsUndefined(stack)) {
			const char* text = JS_ToCString(cx, stack);
			if (text != nullptr) {
				stackText = text;
				JS_FreeCString(cx, text);
			}
		}
		JS_FreeValue(cx, stack);
	}
	{
		JSValue string = JS_ToString(cx, value);
		if (!JS_IsException(string)) {
			const char* text = JS_ToCString(cx, string);
			if (text != nullptr) {
				message = text;
				JS_FreeCString(cx, text);
			}
			JS_FreeValue(cx, string);
		} else {
			JS_ClearPendingException(cx);
		}
	}
	std::stringstream stream;
	if (!message.empty()) {
		stream << message;
		if (!stackText.empty() && stackText.find(message) == std::string::npos) {
			stream << '\n' << stackText;
		}
	} else if (!stackText.empty()) {
		stream << stackText;
	} else {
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
