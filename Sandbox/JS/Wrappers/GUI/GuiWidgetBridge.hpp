#ifndef SANDBOX_JS_WRAPPERS_GUI_WIDGET_BRIDGE_HPP
#define SANDBOX_JS_WRAPPERS_GUI_WIDGET_BRIDGE_HPP
/**
 * @file GuiWidgetBridge.hpp
 * @brief Shared direct-QuickJS helpers and widget-class registry for `GUI` wrappers.
 *
 * Replaces the legacy `__isWidget` property + reserved-slot-1 convention with an explicit
 * `JSClassID` registry so `GUI.Widget` and any other cross-wrapper consumer can safely recover
 * a `Lotte::Gui::Widget*` from a direct-QuickJS `NativeHolder` wrapper without `JsCompat.hpp`.
 */
#include <GuiScene.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace Sandbox::JsGui {

/// @brief Callback extracting a live `Lotte::Gui::Widget*` from a registered JS wrapper object.
using WidgetExtractor = Lotte::Gui::Widget* (*)(JSContext* cx, JSValueConst val);

/// @brief Process-wide map from direct-QuickJS `JSClassID` to widget extractor.
inline std::unordered_map<JSClassID, WidgetExtractor>& widgetRegistry()
{
	static std::unordered_map<JSClassID, WidgetExtractor> registry;
	return registry;
}

/// @brief Registers a direct-QuickJS widget class so composite widgets recognize its instances.
/// @param classId QuickJS class ID allocated for the wrapper class.
/// @param extractor Function extracting the raw `Lotte::Gui::Widget*` (null if disposed).
inline void registerWidgetClass(JSClassID classId, WidgetExtractor extractor)
{
	if (classId != 0 && extractor != nullptr) {
		widgetRegistry()[classId] = extractor;
	}
}

/// @brief Extractor template for `NativeHolder<T, Shared>` where `T` derives from `Widget`.
/// @tparam Holder Concrete `NativeHolder` specialization.
/// @param cx Active QuickJS context.
/// @param val Candidate wrapper value.
/// @return Raw `Lotte::Gui::Widget*`, or null if wrong class or already disposed.
template <typename Holder>
inline Lotte::Gui::Widget* extractWidgetFromHolder(JSContext* cx, JSValueConst val)
{
	(void)cx;
	if (!JS_IsObject(val)) {
		return nullptr;
	}
	auto* holder = static_cast<Holder*>(JS_GetOpaque(val, JS_GetClassID(val)));
	if (holder == nullptr || holder->isDisposed()) {
		return nullptr;
	}
	return static_cast<Lotte::Gui::Widget*>(holder->raw());
}

/// @brief Recovers a `Lotte::Gui::Widget*` from a direct-QuickJS wrapper value, if registered.
/// @param cx Active QuickJS context.
/// @param val Candidate JS value.
/// @return Raw widget pointer, or null when @p val is not a registered live widget wrapper.
inline Lotte::Gui::Widget* widgetFromJsValue(JSContext* cx, JSValueConst val)
{
	if (!JS_IsObject(val)) {
		return nullptr;
	}
	const auto it = widgetRegistry().find(JS_GetClassID(val));
	if (it == widgetRegistry().end()) {
		return nullptr;
	}
	return it->second(cx, val);
}

/// @brief Converts a QuickJS string value to UTF-8 `std::string`, clearing exceptions on error.
/// @param cx Active QuickJS context.
/// @param val QuickJS value to convert.
/// @return UTF-8 string copy.
inline std::string valueToUtf8(JSContext* cx, JSValueConst val)
{
	std::size_t len = 0;
	const char* text = JS_ToCStringLen(cx, &len, val);
	if (text == nullptr) {
		throw std::runtime_error(Mh::Scripting::Qjs::takePendingExceptionString(cx));
	}
	std::string result(text, len);
	JS_FreeCString(cx, text);
	return result;
}

/// @brief Reads an optional numeric property; missing or non-numeric yields @p fallback.
/// @param cx Active QuickJS context.
/// @param obj Options object value.
/// @param name Property name.
/// @param fallback Default returned when absent or non-numeric.
/// @return Numeric value or @p fallback.
inline double optNumber(JSContext* cx, JSValueConst obj, const char* name, double fallback)
{
	if (!JS_IsObject(obj)) {
		return fallback;
	}
	JSValue val = JS_GetPropertyStr(cx, obj, name);
	if (JS_IsException(val)) {
		(void)JS_GetException(cx);
		return fallback;
	}
	double result = fallback;
	if (JS_IsNumber(val)) {
		if (JS_ToFloat64(cx, &result, val) < 0) {
			(void)JS_GetException(cx);
			result = fallback;
		}
	}
	JS_FreeValue(cx, val);
	return result;
}

/// @brief Reads an optional boolean property; missing or `undefined` yields @p fallback.
/// @param cx Active QuickJS context.
/// @param obj Options object value.
/// @param name Property name.
/// @param fallback Default returned when absent or `undefined`.
/// @return Boolean value or @p fallback.
inline bool optBool(JSContext* cx, JSValueConst obj, const char* name, bool fallback)
{
	if (!JS_IsObject(obj)) {
		return fallback;
	}
	JSValue val = JS_GetPropertyStr(cx, obj, name);
	if (JS_IsException(val)) {
		(void)JS_GetException(cx);
		return fallback;
	}
	bool result = fallback;
	if (!JS_IsUndefined(val)) {
		const int b = JS_ToBool(cx, val);
		if (b < 0) {
			(void)JS_GetException(cx);
		} else {
			result = (b != 0);
		}
	}
	JS_FreeValue(cx, val);
	return result;
}

/// @brief Reads an optional string property; missing or non-string yields `std::nullopt`.
/// @param cx Active QuickJS context.
/// @param obj Options object value.
/// @param name Property name.
/// @return String value if present and a string, otherwise `std::nullopt`.
inline std::optional<std::string> optOptionalString(JSContext* cx, JSValueConst obj, const char* name)
{
	if (!JS_IsObject(obj)) {
		return std::nullopt;
	}
	JSValue val = JS_GetPropertyStr(cx, obj, name);
	if (JS_IsException(val)) {
		(void)JS_GetException(cx);
		return std::nullopt;
	}
	std::optional<std::string> result;
	if (JS_IsString(val)) {
		result = valueToUtf8(cx, val);
	}
	JS_FreeValue(cx, val);
	return result;
}

/// @brief Reads an optional string property; missing or non-string yields @p fallback.
/// @param cx Active QuickJS context.
/// @param obj Options object value.
/// @param name Property name.
/// @param fallback Default returned when absent or non-string.
/// @return String value or @p fallback.
inline std::string optString(JSContext* cx, JSValueConst obj, const char* name,
							 const std::string& fallback = {})
{
	return optOptionalString(cx, obj, name).value_or(fallback);
}

/// @brief Reads a numeric array from @p val; non-arrays yield an empty vector.
/// @param cx Active QuickJS context.
/// @param val Candidate array value.
/// @return Extracted float elements.
inline std::vector<float> floatArrayFromValue(JSContext* cx, JSValueConst val)
{
	std::vector<float> result;
	if (!JS_IsObject(val) || Mh::Scripting::Qjs::qjsIsArray(cx, val) <= 0) {
		return result;
	}
	JSValue lenVal = JS_GetPropertyStr(cx, val, "length");
	std::uint32_t length = 0;
	if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
		JS_FreeValue(cx, lenVal);
		(void)JS_GetException(cx);
		return result;
	}
	JS_FreeValue(cx, lenVal);
	result.reserve(length);
	for (std::uint32_t i = 0; i < length; ++i) {
		JSValue elem = JS_GetPropertyUint32(cx, val, i);
		if (JS_IsException(elem)) {
			(void)JS_GetException(cx);
			continue;
		}
		if (JS_IsNumber(elem)) {
			double d = 0.0;
			if (JS_ToFloat64(cx, &d, elem) >= 0) {
				result.push_back(static_cast<float>(d));
			} else {
				(void)JS_GetException(cx);
			}
		}
		JS_FreeValue(cx, elem);
	}
	return result;
}

/// @brief Reads an optional numeric array property.
/// @param cx Active QuickJS context.
/// @param obj Options object value.
/// @param name Property name.
/// @return Extracted float elements (empty when missing or non-array).
inline std::vector<float> optFloatArray(JSContext* cx, JSValueConst obj, const char* name)
{
	if (!JS_IsObject(obj)) {
		return {};
	}
	JSValue val = JS_GetPropertyStr(cx, obj, name);
	if (JS_IsException(val)) {
		(void)JS_GetException(cx);
		return {};
	}
	std::vector<float> result = floatArrayFromValue(cx, val);
	JS_FreeValue(cx, val);
	return result;
}

/// @brief Reads an optional array-of-strings property.
/// @param cx Active QuickJS context.
/// @param obj Options object value.
/// @param name Property name.
/// @return Extracted string elements (empty when missing or non-array).
inline std::vector<std::string> optStringArray(JSContext* cx, JSValueConst obj, const char* name)
{
	std::vector<std::string> result;
	if (!JS_IsObject(obj)) {
		return result;
	}
	JSValue val = JS_GetPropertyStr(cx, obj, name);
	if (JS_IsException(val)) {
		(void)JS_GetException(cx);
		return result;
	}
	if (JS_IsObject(val) && Mh::Scripting::Qjs::qjsIsArray(cx, val) > 0) {
		JSValue lenVal = JS_GetPropertyStr(cx, val, "length");
		std::uint32_t length = 0;
		if (!JS_IsException(lenVal) && JS_ToUint32(cx, &length, lenVal) >= 0) {
			result.reserve(length);
			for (std::uint32_t i = 0; i < length; ++i) {
				JSValue elem = JS_GetPropertyUint32(cx, val, i);
				if (JS_IsException(elem)) {
					(void)JS_GetException(cx);
					continue;
				}
				try {
					result.push_back(valueToUtf8(cx, elem));
				} catch (...) {
					JS_FreeValue(cx, elem);
					JS_FreeValue(cx, lenVal);
					JS_FreeValue(cx, val);
					throw;
				}
				JS_FreeValue(cx, elem);
			}
		} else {
			(void)JS_GetException(cx);
		}
		JS_FreeValue(cx, lenVal);
	}
	JS_FreeValue(cx, val);
	return result;
}

/// @brief Reads `x`, `y`, `width`, `height` canvas coordinates from @p obj.
/// @param cx Active QuickJS context.
/// @param obj Options object value.
/// @param defaultSize Default `(width, height)` when omitted.
/// @return Populated canvas rectangle.
inline Sandbox::CanvasRect optCanvasRect(JSContext* cx, JSValueConst obj, const glm::fvec2& defaultSize)
{
	Sandbox::CanvasRect rect;
	rect.origin.x = static_cast<float>(optNumber(cx, obj, "x", 0.0));
	rect.origin.y = static_cast<float>(optNumber(cx, obj, "y", 0.0));
	rect.size.x = static_cast<float>(optNumber(cx, obj, "width", static_cast<double>(defaultSize.x)));
	rect.size.y = static_cast<float>(optNumber(cx, obj, "height", static_cast<double>(defaultSize.y)));
	return rect;
}

/// @brief Creates a new QuickJS wrapper instance inheriting `newTarget.prototype` or class proto.
/// @param cx Active QuickJS context.
/// @param newTarget Constructor value passed to `JSCFunction` constructor (or module receiver).
/// @param classId Registered class ID.
/// @return Newly allocated object or `JS_EXCEPTION`.
inline JSValue newInstanceForTarget(JSContext* cx, JSValueConst newTarget, JSClassID classId)
{
	if (JS_IsObject(newTarget)) {
		JSValue proto = JS_GetPropertyStr(cx, newTarget, "prototype");
		if (JS_IsException(proto)) {
			(void)JS_GetException(cx);
		} else if (JS_IsObject(proto)) {
			JSValue obj = JS_NewObjectProtoClass(cx, proto, classId);
			JS_FreeValue(cx, proto);
			return obj;
		} else {
			JS_FreeValue(cx, proto);
		}
	}
	return JS_NewObjectClass(cx, classId);
}

/// @brief Registers a direct-QuickJS class with foreground finalization on @p moduleObj.
/// @tparam Holder Concrete `NativeHolder` specialization.
/// @param cx Active QuickJS context.
/// @param moduleObj Target module object receiving the constructor property.
/// @param classId Reference to static `JSClassID` slot for this class.
/// @param name JavaScript constructor name.
/// @param ctor Native constructor function (`JS_CFUNC_constructor`).
/// @param ctorArity Formal constructor arity.
/// @param protoFuncs Prototype property/method list.
/// @param protoFuncCount Number of entries in @p protoFuncs.
/// @param registerAsWidget When true, registers @p classId in @ref widgetRegistry().
template <typename Holder>
inline void registerDirectClass(JSContext* cx, JSValueConst moduleObj, JSClassID& classId,
								const char* name, JSCFunction* ctor, int ctorArity,
								const JSCFunctionListEntry* protoFuncs, int protoFuncCount,
								bool registerAsWidget = false)
{
	if (classId == 0) {
		Mh::Scripting::Qjs::qjsNewClassId(cx, &classId);
	}
	JSClassDef def{};
	def.class_name = name;
	def.finalizer = &Mh::Scripting::Qjs::qjsClassFinalizer<Holder>;
	if (!JS_IsRegisteredClass(JS_GetRuntime(cx), classId)) {
		if (JS_NewClass(JS_GetRuntime(cx), classId, &def) < 0) {
			throw std::runtime_error(std::string("Failed to register QuickJS class ") + name);
		}
	}
	if constexpr (std::is_base_of_v<Lotte::Gui::Widget, typename Holder::ValueType>) {
		if (registerAsWidget) {
			registerWidgetClass(classId, &extractWidgetFromHolder<Holder>);
		}
	} else {
		if (registerAsWidget) {
			throw std::logic_error(std::string("Class is not a Lotte::Gui::Widget: ") + name);
		}
	}
	JSValue proto = JS_NewObjectProto(cx, JS_NULL);
	if (protoFuncs != nullptr && protoFuncCount > 0) {
		JS_SetPropertyFunctionList(cx, proto, protoFuncs, protoFuncCount);
	}
	JSValue ctorFn = JS_NewCFunction2(cx, ctor, name, ctorArity, JS_CFUNC_constructor, 0);
	JS_SetConstructor(cx, ctorFn, proto);
	JS_SetClassProto(cx, classId, proto);
	JS_SetPropertyStr(cx, moduleObj, name, ctorFn);
}

} // namespace Sandbox::JsGui

#endif // SANDBOX_JS_WRAPPERS_GUI_WIDGET_BRIDGE_HPP
