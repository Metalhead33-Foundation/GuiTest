#include "JsBindingRuntime.hpp"
#include <algorithm>
#include <new>
#include <unordered_map>

namespace Mh::Scripting::Qjs {

namespace {

std::unordered_map<JSContext*, std::vector<BindingHolderBase*>>& holderRegistry()
{
	static std::unordered_map<JSContext*, std::vector<BindingHolderBase*>> registry;
	return registry;
}

} // namespace

JSValue translateCurrentException(JSContext* cx) noexcept
{
	if (cx == nullptr) {
		return JS_EXCEPTION;
	}
	try {
		throw;
	} catch (const std::invalid_argument& e) {
		return JS_ThrowTypeError(cx, "%s", e.what());
	} catch (const std::out_of_range& e) {
		return JS_ThrowRangeError(cx, "%s", e.what());
	} catch (const std::range_error& e) {
		return JS_ThrowRangeError(cx, "%s", e.what());
	} catch (const std::bad_alloc&) {
		return JS_ThrowOutOfMemory(cx);
	} catch (const std::exception& e) {
		return JS_ThrowInternalError(cx, "%s", e.what());
	} catch (...) {
		return JS_ThrowInternalError(cx, "Unknown native C++ exception");
	}
}

std::string describeJsValue(JSContext* cx, JSValueConst value)
{
	if (cx == nullptr) {
		return "JavaScript exception";
	}
	std::string message;
	std::string stackText;
	if (qjsIsError(cx, value)) {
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
			JSValue cleared = JS_GetException(cx);
			JS_FreeValue(cx, cleared);
		}
	}
	if (!message.empty()) {
		if (!stackText.empty() && stackText.find(message) == std::string::npos) {
			return message + "\n" + stackText;
		}
		return message;
	}
	if (!stackText.empty()) {
		return stackText;
	}
	return "JavaScript exception";
}

std::string takePendingExceptionString(JSContext* cx)
{
	if (cx == nullptr || !JS_HasException(cx)) {
		return "JavaScript error";
	}
	JSValue exception = JS_GetException(cx);
	std::string text = describeJsValue(cx, exception);
	JS_FreeValue(cx, exception);
	return text;
}

void BindingHolderBase::registerHolder(JSContext* cx, BindingHolderBase* holder)
{
	if (cx == nullptr || holder == nullptr) {
		return;
	}
	holder->ownerContext_ = cx;
	holderRegistry()[cx].push_back(holder);
}

void BindingHolderBase::unregisterHolder(BindingHolderBase* holder) noexcept
{
	if (holder == nullptr || holder->ownerContext_ == nullptr) {
		return;
	}
	auto& map = holderRegistry();
	auto it = map.find(holder->ownerContext_);
	if (it != map.end()) {
		auto& list = it->second;
		list.erase(std::remove(list.begin(), list.end(), holder), list.end());
		if (list.empty()) {
			map.erase(it);
		}
	}
	holder->ownerContext_ = nullptr;
}

void BindingHolderBase::releaseAllHolders(JSContext* cx) noexcept
{
	if (cx == nullptr) {
		return;
	}
	JSRuntime* rt = JS_GetRuntime(cx);
	auto& map = holderRegistry();
	for (;;) {
		auto it = map.find(cx);
		if (it == map.end() || it->second.empty()) {
			break;
		}
		BindingHolderBase* holder = it->second.back();
		it->second.pop_back();
		if (it->second.empty()) {
			map.erase(it);
		}
		if (holder != nullptr) {
			holder->ownerContext_ = nullptr;
			holder->dispose(rt);
		}
	}
}

void releaseAllHolders(JSContext* cx) noexcept
{
	BindingHolderBase::releaseAllHolders(cx);
}

} // namespace Mh::Scripting::Qjs
