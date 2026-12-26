#include "JsException.hpp"
#include "JsBindingRuntime.hpp"

namespace JS {

Exception::Exception(JSContext* cx)
{
	if (cx != nullptr && JS_HasException(cx)) {
		JSValue exception = JS_GetException(cx);
		err_str = "JavaScript error: " + Mh::Scripting::Qjs::describeJsValue(cx, exception);
		JS_FreeValue(cx, exception);
	} else {
		err_str = "JavaScript error";
	}
}

Exception::Exception(JSContext* cx, JSValueConst error)
{
	err_str = "JavaScript error: " + Mh::Scripting::Qjs::describeJsValue(cx, error);
}

const char* Exception::what() const noexcept
{
	return err_str.c_str();
}

} // namespace JS
