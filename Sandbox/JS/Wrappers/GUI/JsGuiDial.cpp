#include "JsGuiDial.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteDial.hpp>
#include <JS/JsCompat.hpp>
#include <JS/JsCompat.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace JS {

namespace {

/// @brief The host the registered functions talk to; see `JsSystem.cpp`.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief The `GUI.Dial` wrapper class.
ClassCreator DialClass;

/// @brief Reads a numeric property, falling back when it is missing or not a number.
double numberProperty(JSContext* cx, JS::HandleObject object, const char* name, double fallback)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || !value.isNumber()) {
		return fallback;
	}
	return value.toNumber();
}

/// @brief Reads a boolean property, falling back when it is missing.
bool boolProperty(JSContext* cx, JS::HandleObject object, const char* name, bool fallback)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || value.isUndefined()) {
		return fallback;
	}
	return value.toBoolean();
}

/// @brief Reads a numeric array; a non-array or non-numeric entry yields an empty list.
std::vector<float> numberArrayFromValue(JSContext* cx, JS::HandleValue value)
{
	std::vector<float> result;
	if (!value.isObject()) {
		return result;
	}
	JS::RootedObject array(cx, &value.toObject());
	bool isArray = false;
	if (!JS::IsArrayObject(cx, array, &isArray) || !isArray) {
		return result;
	}
	uint32_t length = 0;
	if (!JS::GetArrayLength(cx, array, &length)) {
		return result;
	}
	result.reserve(length);
	for (uint32_t index = 0; index < length; ++index) {
		JS::RootedValue element(cx);
		if (JS_GetElement(cx, array, index, &element) && element.isNumber()) {
			result.push_back(static_cast<float>(element.toNumber()));
		}
	}
	return result;
}

/// @brief Reads a numeric array property.
std::vector<float> numberArrayProperty(JSContext* cx, JS::HandleObject object, const char* name)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value)) {
		return {};
	}
	return numberArrayFromValue(cx, value);
}

/// @brief The dial behind `this`, never null.
std::shared_ptr<Lotte::Gui::Dial> dialFromThis(JS::CallArgs& args)
{
	auto holder = getNativePointer<std::shared_ptr<Lotte::Gui::Dial>>(
		args.thisv().toObjectOrNull());
	if (!holder || !*holder) {
		throw std::runtime_error("GUI.Dial: the widget is not valid");
	}
	return *holder;
}

/// @brief Converts script degrees to the radians the style stores.
float radiansFromDegrees(double degrees)
{
	return static_cast<float>(degrees * 3.14159265358979323846 / 180.0);
}

/// @brief `new GUI.Dial(options)`.
bool js_gui_dial_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Dial: graphics is not available");
		}
		JS::RootedObject options(cx, JS_NewPlainObject(cx));
		if (argc >= 1 && args.get(0).isObject()) {
			options = &args.get(0).toObject();
		}
		auto dial = std::make_shared<Lotte::Gui::Dial>();
		if (host->theme != nullptr) {
			dial->setTheme(host->theme);
		}
		Lotte::Gui::DialStyle style = dial->dialStyle();
		JS::RootedValue startValue(cx);
		if (JS_GetProperty(cx, options, "startAngle", &startValue) && startValue.isNumber()) {
			style.startAngle = radiansFromDegrees(startValue.toNumber());
		}
		JS::RootedValue endValue(cx);
		if (JS_GetProperty(cx, options, "endAngle", &endValue) && endValue.isNumber()) {
			style.endAngle = radiansFromDegrees(endValue.toNumber());
		}
		style.tickCount = static_cast<int>(numberProperty(cx, options, "ticks", style.tickCount));
		dial->setDialStyle(style);

		dial->setRange(float(numberProperty(cx, options, "min", 0.0)),
			float(numberProperty(cx, options, "max", 1.0)),
			float(numberProperty(cx, options, "step", 0.0)));
		const std::vector<float> values = numberArrayProperty(cx, options, "values");
		if (values.size() >= 2) {
			dial->setStops(values);
		}
		dial->setValue(float(numberProperty(cx, options, "value", 0.0)));

		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 120.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", 120.0));
		host->gui->setCanvasRect(*dial, rect);
		dial->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			boolProperty(cx, options, "enabled", true));
		dial->setHidden(boolProperty(cx, options, "hidden", false));

		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &DialClass.protoClass, *DialClass.prototype));
		setNativePointer(object, new std::shared_ptr<Lotte::Gui::Dial>(dial));
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(dial.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		JS::RootedValue undefined(cx, JS::UndefinedValue());
		JS_DefineProperty(cx, object, "onChange", undefined, JSPROP_ENUMERATE | JSPROP_PERMANENT);
		connectSignalToJS(cx, object, "onChange", dial->valueChanged);
		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addWidget(dial);
		}
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Finalizer of `GUI.Dial`.
void js_gui_dial_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<std::shared_ptr<Lotte::Gui::Dial>>(gcx, obj);
}

/// @brief `dial.value`.
bool js_dial_get_value(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), dialFromThis(args)->value());
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.value = value`.
bool js_dial_set_value(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		dialFromThis(args)->setValue(static_cast<float>(args.get(0).toNumber()));
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.min`.
bool js_dial_get_min(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), dialFromThis(args)->minimum());
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.max`.
bool js_dial_get_max(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), dialFromThis(args)->maximum());
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.values`: explicit stops, or an empty array for a continuous dial.
bool js_dial_get_values(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const auto& range = dialFromThis(args)->rangeValue();
		JS::RootedObject array(cx, JS::NewArrayObject(cx, 0));
		for (std::size_t index = 0; index < range.stopCount(); ++index) {
			JS::RootedValue element(cx, JS::NumberValue(range.stopValue(index)));
			if (!JS_SetElement(cx, array, static_cast<uint32_t>(index), element)) {
				return false;
			}
		}
		args.rval().setObject(*array);
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.values = [...]`.
bool js_dial_set_values(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		std::vector<float> values = numberArrayFromValue(cx, args.get(0));
		dialFromThis(args)->setStops(std::move(values));
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.discrete`.
bool js_dial_get_discrete(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), dialFromThis(args)->discrete());
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.stopCount`.
bool js_dial_get_stop_count(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), static_cast<double>(dialFromThis(args)->stopCount()));
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.ticks`.
bool js_dial_get_ticks(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), dialFromThis(args)->dialStyle().tickCount);
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.ticks = count`.
bool js_dial_set_ticks(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		auto dial = dialFromThis(args);
		Lotte::Gui::DialStyle style = dial->dialStyle();
		style.tickCount = std::max(0, static_cast<int>(args.get(0).toNumber()));
		dial->setDialStyle(style);
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.enabled`.
bool js_dial_get_enabled(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(),
			dialFromThis(args)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.enabled = value`.
bool js_dial_set_enabled(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		dialFromThis(args)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.hidden`.
bool js_dial_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), dialFromThis(args)->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.hidden = value`.
bool js_dial_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		dialFromThis(args)->setHidden(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `dial.remove()`.
bool js_dial_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Dial.remove: graphics is not available");
		}
		host->gui->removeWidget(dialFromThis(args).get());
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace

void RegisterGuiDialClass(JSContext* cx, const JS::HandleObject& global, Sandbox::ScriptHost& host)
{
	gHost = &host;

	std::memset(&DialClass.protoClass, 0, sizeof(JSClass));
	std::memset(&DialClass.ops, 0, sizeof(JSClassOps));
	DialClass.name = "Dial";
	DialClass.nargs = 1;
	DialClass.constructor = js_gui_dial_constructor;
	DialClass.ops.construct = js_gui_dial_constructor;
	DialClass.ops.finalize = js_gui_dial_finalizer;
	DialClass.protoClass.cOps = &DialClass.ops;
	DialClass.protoClass.name = "Dial";
	DialClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	DialClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &DialClass.protoClass));
	DialClass.ps.push_back(JS_PSGS("value", js_dial_get_value, js_dial_set_value,
		JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PSG("min", js_dial_get_min, JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PSG("max", js_dial_get_max, JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PSGS("values", js_dial_get_values, js_dial_set_values,
		JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PSG("discrete", js_dial_get_discrete, JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PSG("stopCount", js_dial_get_stop_count, JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PSGS("ticks", js_dial_get_ticks, js_dial_set_ticks,
		JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PSGS("enabled", js_dial_get_enabled, js_dial_set_enabled,
		JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PSGS("hidden", js_dial_get_hidden, js_dial_set_hidden,
		JSPROP_ENUMERATE));
	DialClass.ps.push_back(JS_PS_END);
	DialClass.static_ps.push_back(JS_PS_END);
	DialClass.fs.push_back(JS_FN("remove", js_dial_remove, 0, 0));
	DialClass.fs.push_back(JS_FS_END);
	DialClass.static_fs.push_back(JS_FS_END);
	DialClass.registerToJS(cx, global, *DialClass.prototype);
}

} // namespace JS



