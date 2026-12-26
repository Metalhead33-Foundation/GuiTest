#include "JsGuiDial.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteDial.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace JS {

namespace {

using DialHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::Dial, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gDialClassId = 0;

Lotte::Gui::Dial* dialFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<DialHolder>(cx, gDialClassId, thisVal)->raw();
}

float radiansFromDegrees(double degrees)
{
	return static_cast<float>(degrees * 3.14159265358979323846 / 180.0);
}

JSValue js_dial_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Dial: graphics is not available");
		}
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;

		auto dial = std::make_shared<Lotte::Gui::Dial>();
		if (host->theme != nullptr) {
			dial->setTheme(host->theme);
		}
		Lotte::Gui::DialStyle style = dial->dialStyle();
		if (JS_IsObject(options)) {
			JSValue startValue = JS_GetPropertyStr(cx, options, "startAngle");
			if (!JS_IsException(startValue) && JS_IsNumber(startValue)) {
				double d = 0.0;
				if (JS_ToFloat64(cx, &d, startValue) >= 0) {
					style.startAngle = radiansFromDegrees(d);
				} else {
					(void)JS_GetException(cx);
				}
			} else if (JS_IsException(startValue)) {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, startValue);

			JSValue endValue = JS_GetPropertyStr(cx, options, "endAngle");
			if (!JS_IsException(endValue) && JS_IsNumber(endValue)) {
				double d = 0.0;
				if (JS_ToFloat64(cx, &d, endValue) >= 0) {
					style.endAngle = radiansFromDegrees(d);
				} else {
					(void)JS_GetException(cx);
				}
			} else if (JS_IsException(endValue)) {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, endValue);
		}
		style.tickCount = static_cast<int>(Sandbox::JsGui::optNumber(cx, options, "ticks", style.tickCount));
		dial->setDialStyle(style);

		dial->setRange(float(Sandbox::JsGui::optNumber(cx, options, "min", 0.0)),
					   float(Sandbox::JsGui::optNumber(cx, options, "max", 1.0)),
					   float(Sandbox::JsGui::optNumber(cx, options, "step", 0.0)));
		const std::vector<float> values = Sandbox::JsGui::optFloatArray(cx, options, "values");
		if (values.size() >= 2) {
			dial->setStops(values);
		}
		dial->setValue(float(Sandbox::JsGui::optNumber(cx, options, "value", 0.0)));

		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(120.0f, 120.0f));
		host->gui->setCanvasRect(*dial, rect);
		dial->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			Sandbox::JsGui::optBool(cx, options, "enabled", true));
		dial->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gDialClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		auto* holder = new DialHolder(cx, dial);
		JS_SetOpaque(obj, holder);
		JS_DefinePropertyValueStr(cx, obj, "onChange", JS_UNDEFINED,
								  JS_PROP_ENUMERABLE | JS_PROP_WRITABLE);
		Mh::Scripting::Qjs::connectQjsSignal(cx, obj, "onChange", dial->valueChanged, *holder);
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addWidget(dial);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<DialHolder>(cx, gDialClassId, thisVal);
}

JSValue js_dial_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<DialHolder>(cx, gDialClassId, thisVal);
}

JSValue js_dial_get_value(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(dialFromThis(cx, thisVal)->value()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_set_value(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		dialFromThis(cx, thisVal)->setValue(static_cast<float>(d));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_min(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(dialFromThis(cx, thisVal)->minimum()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_max(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(dialFromThis(cx, thisVal)->maximum()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_values(JSContext* cx, JSValueConst thisVal)
{
	try {
		const auto& range = dialFromThis(cx, thisVal)->rangeValue();
		JSValue arr = JS_NewArray(cx);
		if (JS_IsException(arr)) return JS_EXCEPTION;
		for (std::size_t i = 0; i < range.stopCount(); ++i) {
			JS_SetPropertyUint32(cx, arr, static_cast<std::uint32_t>(i),
								 JS_NewFloat64(cx, static_cast<double>(range.stopValue(i))));
		}
		return arr;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_set_values(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		dialFromThis(cx, thisVal)->setStops(Sandbox::JsGui::floatArrayFromValue(cx, val));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_discrete(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, dialFromThis(cx, thisVal)->discrete());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_stop_count(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(dialFromThis(cx, thisVal)->stopCount()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_ticks(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewInt32(cx, dialFromThis(cx, thisVal)->dialStyle().tickCount);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_set_ticks(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		auto* dial = dialFromThis(cx, thisVal);
		Lotte::Gui::DialStyle style = dial->dialStyle();
		style.tickCount = std::max(0, static_cast<int>(d));
		dial->setDialStyle(style);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_enabled(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, dialFromThis(cx, thisVal)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_set_enabled(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		dialFromThis(cx, thisVal)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, dialFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		dialFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_dial_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Dial.remove: graphics is not available");
		}
		host->gui->removeWidget(dialFromThis(cx, thisVal));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiDialClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_dial_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_dial_dispose),
		JS_CGETSET_DEF("value", js_dial_get_value, js_dial_set_value),
		JS_CGETSET_DEF("min", js_dial_get_min, nullptr),
		JS_CGETSET_DEF("max", js_dial_get_max, nullptr),
		JS_CGETSET_DEF("values", js_dial_get_values, js_dial_set_values),
		JS_CGETSET_DEF("discrete", js_dial_get_discrete, nullptr),
		JS_CGETSET_DEF("stopCount", js_dial_get_stop_count, nullptr),
		JS_CGETSET_DEF("ticks", js_dial_get_ticks, js_dial_set_ticks),
		JS_CGETSET_DEF("enabled", js_dial_get_enabled, js_dial_set_enabled),
		JS_CGETSET_DEF("hidden", js_dial_get_hidden, js_dial_set_hidden),
		JS_CFUNC_DEF("remove", 0, js_dial_remove),
	};
	Sandbox::JsGui::registerDirectClass<DialHolder>(
		cx, moduleObj, gDialClassId, "Dial", js_dial_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
