#ifndef MH_SCRIPTING_QUICKJS_JSDELEGATE_HPP
#define MH_SCRIPTING_QUICKJS_JSDELEGATE_HPP
/**
 * @file JsDelegate.hpp
 * @brief Direct-QuickJS bridge that lets a script implement a C++ abstract class.
 *
 * A wrapper object may carry a JavaScript implementation object. A C++ delegate keeps
 * that object rooted via `JS_DupValue` for as long as it is alive and calls named
 * methods on it directly through the QuickJS C API.
 *
 * A missing method is not an error: `call()` reports `found = false`, and the caller
 * answers with its default. A JavaScript exception is rethrown as a native
 * @ref JS::Exception, so a wrapper can report it through the normal path.
 */
#include <quickjs.h>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <Scripting/QuickJS/JsException.hpp>
#include <cstddef>
#include <string>

namespace JS {

/**
 * @brief One rooted JavaScript object a native class delegates to.
 *
 * The delegate is non-copyable: the root must have exactly one owner. Call @ref release()
 * from the owning wrapper's teardown hook (or destroy the delegate) before the
 * `JSContext` / `JSRuntime` is freed.
 */
class Delegate
{
public:
	/**
	 * @brief Roots the implementation object via `JS_DupValue`.
	 * @param cx Context the object belongs to.
	 * @param target Object to call methods on.
	 */
	Delegate(JSContext* cx, JSValueConst target) noexcept
		: cx_(cx)
		, rt_(cx != nullptr ? JS_GetRuntime(cx) : nullptr)
		, target_(cx != nullptr ? JS_DupValue(cx, target) : JS_UNDEFINED)
	{
	}

	/** @brief Frees the held QuickJS reference if @ref release() has not yet run. */
	~Delegate()
	{
		release(rt_);
	}

	Delegate(const Delegate&) = delete;
	Delegate& operator=(const Delegate&) = delete;

	/**
	 * @brief Releases the rooted JS value immediately (idempotent).
	 * @param rt Runtime owning the value, or null to use the stored runtime.
	 */
	void release(JSRuntime* rt = nullptr) noexcept
	{
		JSRuntime* targetRt = rt != nullptr ? rt : rt_;
		JSValue val = target_;
		target_ = JS_UNDEFINED;
		cx_ = nullptr;
		rt_ = nullptr;
		if (targetRt != nullptr && !JS_IsUndefined(val)) {
			JS_FreeValueRT(targetRt, val);
		}
	}

	/** @brief The context the implementation object belongs to (null after release). */
	JSContext* context() const noexcept { return cx_; }
	/** @brief Borrowed handle to the rooted implementation object. */
	JSValueConst value() const noexcept { return target_; }
	/** @brief True while the root is alive and refers to an object. */
	bool alive() const noexcept { return cx_ != nullptr && JS_IsObject(target_); }

	/**
	 * @brief Calls `target[name](argv[0..argc-1])`.
	 * @param name Method name.
	 * @param argc Number of arguments.
	 * @param argv Borrowed argument array (may be null when @p argc is 0).
	 * @param result Optional out-parameter receiving an owned return `JSValue`; freed when null.
	 * @param found Optional flag set to false when the property is absent or not callable.
	 * @return True when a callable method was found and invoked without throwing.
	 * @throws JS::Exception When property lookup or invocation throws a JavaScript exception.
	 */
	bool call(const char* name, int argc, JSValueConst* argv,
			  JSValue* result = nullptr, bool* found = nullptr)
	{
		if (!alive()) {
			if (found != nullptr) *found = false;
			return false;
		}
		JSValue callable = JS_GetPropertyStr(cx_, target_, name);
		if (JS_IsException(callable)) {
			throw Exception(cx_);
		}
		if (!JS_IsFunction(cx_, callable)) {
			JS_FreeValue(cx_, callable);
			if (found != nullptr) *found = false;
			return false;
		}
		if (found != nullptr) *found = true;
		JSValue ret = JS_Call(cx_, callable, target_, argc, argv);
		JS_FreeValue(cx_, callable);
		if (JS_IsException(ret)) {
			throw Exception(cx_);
		}
		if (result != nullptr) {
			*result = ret;
		} else {
			JS_FreeValue(cx_, ret);
		}
		return true;
	}

	/**
	 * @brief Reads `target[name]` into an owned @p result.
	 * @param name Property name.
	 * @param result Receives the owned property value.
	 * @return False when released or the property is `undefined`.
	 * @throws JS::Exception When property access throws.
	 */
	bool get(const char* name, JSValue* result)
	{
		if (!alive()) {
			if (result != nullptr) *result = JS_UNDEFINED;
			return false;
		}
		JSValue val = JS_GetPropertyStr(cx_, target_, name);
		if (JS_IsException(val)) {
			throw Exception(cx_);
		}
		const bool defined = !JS_IsUndefined(val);
		if (result != nullptr) {
			*result = val;
		} else {
			JS_FreeValue(cx_, val);
		}
		return defined;
	}

	/**
	 * @brief Sets `target[name] = value`, taking ownership of @p value.
	 * @param name Property name.
	 * @param value Value consumed by `JS_SetPropertyStr`.
	 * @throws JS::Exception When assignment fails.
	 */
	void set(const char* name, JSValue value)
	{
		if (!alive()) {
			if (rt_ != nullptr) {
				JS_FreeValueRT(rt_, value);
			}
			return;
		}
		if (JS_SetPropertyStr(cx_, target_, name, value) < 0) {
			throw Exception(cx_);
		}
	}

	/**
	 * @brief Reports whether `target[name]` is a callable function.
	 * @param name Property name.
	 * @return True if present and callable.
	 * @throws JS::Exception When property lookup throws.
	 */
	bool hasMethod(const char* name)
	{
		if (!alive()) {
			return false;
		}
		JSValue val = JS_GetPropertyStr(cx_, target_, name);
		if (JS_IsException(val)) {
			throw Exception(cx_);
		}
		const bool callable = JS_IsFunction(cx_, val);
		JS_FreeValue(cx_, val);
		return callable;
	}

	/**
	 * @brief Converts a JavaScript value to a UTF-8 native string.
	 * @param value Borrowed value to stringify.
	 * @return UTF-8 string copy.
	 * @throws JS::Exception When string conversion throws.
	 */
	std::string stringOf(JSValueConst value)
	{
		if (cx_ == nullptr) {
			return {};
		}
		std::size_t len = 0;
		const char* text = JS_ToCStringLen(cx_, &len, value);
		if (text == nullptr) {
			throw Exception(cx_);
		}
		std::string result(text, len);
		JS_FreeCString(cx_, text);
		return result;
	}

private:
	JSContext* cx_ = nullptr;
	JSRuntime* rt_ = nullptr;
	JSValue target_ = JS_UNDEFINED;
};

} // namespace JS

#endif // MH_SCRIPTING_QUICKJS_JSDELEGATE_HPP
