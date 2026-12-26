#ifndef MH_SCRIPTING_QUICKJS_JSDELEGATE_HPP
#define MH_SCRIPTING_QUICKJS_JSDELEGATE_HPP
/**
 * @file JsDelegate.hpp
 * @brief The bridge that lets a script implement a C++ abstract class.
 *
 * A wrapper object may carry a JavaScript implementation object. A C++ delegate keeps
 * that object rooted for as long as it is alive, enters its realm, and calls a named
 * method on it. The alternative - a fresh global per module - would make every call
 * cross a compartment boundary and every returned widget a cross-compartment wrapper;
 * `JS::Core` deliberately shares the realm, which this class relies on.
 *
 * A missing method is not an error: `call()` reports `found = false`, and the caller
 * answers with its default. A JavaScript exception is rethrown as a native
 * @ref JS::Exception, so a wrapper can report it through the normal path.
 */
#include <Scripting/QuickJS/JsException.hpp>
#include <Scripting/QuickJS/JsUtil.hpp>
#include <string>
#include <utility>

namespace JS {

/**
 * @brief One rooted JavaScript object a native class delegates to.
 *
 * The delegate is non-copyable: the root must have exactly one owner. It must not
 * outlive the `JSContext` it was created with (`GameSystem::stopScript` destroys the
 * scene, and therefore every model and widget it owns, before the context).
 */
class Delegate
{
public:
	/**
	 * @brief Roots the implementation object.
	 * @param cx Context the object belongs to.
	 * @param target Object to call methods on.
	 */
	Delegate(JSContext* cx, JS::HandleObject target)
		: cx(cx), target(cx, target)
	{
	}

	Delegate(const Delegate&) = delete;
	Delegate& operator=(const Delegate&) = delete;

	/** @brief The context the implementation lives in. */
	JSContext* context() const noexcept { return cx; }
	/** @brief The rooted implementation object. */
	JSObject* object() const noexcept { return target; }
	/** @brief True while the root is alive. */
	bool alive() const noexcept { return cx != nullptr && target != nullptr; }

	/**
	 * @brief Calls `target[name](args...)`.
	 * @param name Method name.
	 * @param args Arguments, already converted to JavaScript values.
	 * @param result Receives the return value.
	 * @param found Set to false when the property is absent or not callable.
	 * @return True when a method was found and called.
	 */
	bool call(const char* name, const JS::HandleValueArray& args,
			  JS::MutableHandleValue result, bool* found = nullptr)
	{
		JSAutoRealm realm(cx, target);
		JS::RootedValue callable(cx);
		if (!JS_GetProperty(cx, target, name, &callable)) {
			throw Exception(cx);
		}
		if (!callable.isObject() || !JS::IsCallable(&callable.toObject())) {
			if (found != nullptr) *found = false;
			return false;
		}
		if (found != nullptr) *found = true;
		if (!JS_CallFunctionValue(cx, target, callable, args, result)) {
			throw Exception(cx);
		}
		if (JS_IsExceptionPending(cx)) {
			throw Exception(cx);
		}
		return true;
	}

	/**
	 * @brief Reads `target[name]`.
	 * @return False when the property is absent.
	 */
	bool get(const char* name, JS::MutableHandleValue result)
	{
		JSAutoRealm realm(cx, target);
		if (!JS_GetProperty(cx, target, name, result)) {
			throw Exception(cx);
		}
		return !result.isUndefined();
	}

	/** @brief True when `target[name]` is a callable method. */
	bool hasMethod(const char* name)
	{
		JSAutoRealm realm(cx, target);
		JS::RootedValue value(cx);
		if (!JS_GetProperty(cx, target, name, &value)) {
			throw Exception(cx);
		}
		return value.isObject() && JS::IsCallable(&value.toObject());
	}

	/** @brief Converts a JavaScript value to a native string. */
	std::string stringOf(JS::HandleValue value)
	{
		JSAutoRealm realm(cx, target);
		JS::RootedString text(cx, JS::ToString(cx, value));
		if (!text) {
			throw Exception(cx);
		}
		return JsToNativeString(cx, text);
	}

private:
	/** @brief The context the implementation object belongs to. */
	JSContext* cx = nullptr;
	/** @brief The rooted implementation object. */
	JS::PersistentRootedObject target;
};

} // namespace JS

#endif // MH_SCRIPTING_QUICKJS_JSDELEGATE_HPP
