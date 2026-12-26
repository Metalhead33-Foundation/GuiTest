#include "JsGuiSlider.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace JS {

namespace {

using SliderHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::Slider, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gSliderClassId = 0;

Lotte::Gui::Slider* sliderFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<SliderHolder>(cx, gSliderClassId, thisVal)->raw();
}

const char* tickStyleName(Lotte::Gui::SliderTickStyle style) noexcept
{
	switch (style) {
		case Lotte::Gui::SliderTickStyle::AboveTick: return "above";
		case Lotte::Gui::SliderTickStyle::BelowTick: return "below";
		case Lotte::Gui::SliderTickStyle::BothTicks: return "both";
		case Lotte::Gui::SliderTickStyle::NoTickMarks: break;
	}
	return "none";
}

Lotte::Gui::SliderTickStyle tickStyleFromString(const std::string& name)
{
	if (name == "above") return Lotte::Gui::SliderTickStyle::AboveTick;
	if (name == "below") return Lotte::Gui::SliderTickStyle::BelowTick;
	if (name == "both") return Lotte::Gui::SliderTickStyle::BothTicks;
	if (name == "none") return Lotte::Gui::SliderTickStyle::NoTickMarks;
	throw std::runtime_error("GUI.Slider: unknown tickStyle '" + name + "'");
}

JSValue js_slider_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Slider: graphics is not available");
		}
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;

		Lotte::Gui::SliderOrientation orientation = Lotte::Gui::SliderOrientation::Horizontal;
		if (const auto orientName = Sandbox::JsGui::optOptionalString(cx, options, "orientation");
			orientName.has_value()) {
			if (*orientName == "vertical") {
				orientation = Lotte::Gui::SliderOrientation::Vertical;
			} else if (*orientName != "horizontal") {
				throw std::runtime_error("GUI.Slider: unknown orientation '" + *orientName + "'");
			}
		}

		auto slider = std::make_shared<Lotte::Gui::Slider>(orientation);
		if (host->theme != nullptr) {
			slider->setTheme(host->theme);
		}
		const std::string look = Sandbox::JsGui::optString(cx, options, "look", "gold");
		if (look == "plain") {
			slider->setThemeElements(orientation == Lotte::Gui::SliderOrientation::Vertical
				? Lotte::Gui::ThemeElement::SliderTrackVerticalPlain
				: Lotte::Gui::ThemeElement::SliderTrackPlain,
				Lotte::Gui::ThemeElement::SliderThumb);
		} else if (look == "wedge") {
			if (orientation == Lotte::Gui::SliderOrientation::Vertical) {
				slider->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackVertical,
					Lotte::Gui::ThemeElement::SliderThumb);
			} else {
				slider->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackWedge,
					Lotte::Gui::ThemeElement::SliderThumb);
				slider->setThumbBand(0.72f);
			}
		} else if (look != "gold") {
			throw std::runtime_error("GUI.Slider: unknown look '" + look + "'");
		} else if (orientation == Lotte::Gui::SliderOrientation::Vertical) {
			slider->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackVertical,
				Lotte::Gui::ThemeElement::SliderThumb);
		}
		if (orientation == Lotte::Gui::SliderOrientation::Vertical) {
			slider->setFillVisible(false);
		}
		const std::string fill = Sandbox::JsGui::optString(cx, options, "fill", "none");
		if (fill == "wedge") {
			slider->setFillVisible(orientation != Lotte::Gui::SliderOrientation::Vertical);
		} else if (fill != "none") {
			throw std::runtime_error("GUI.Slider: unknown fill '" + fill + "'");
		}
		slider->setRange(float(Sandbox::JsGui::optNumber(cx, options, "min", 0.0)),
						 float(Sandbox::JsGui::optNumber(cx, options, "max", 1.0)),
						 float(Sandbox::JsGui::optNumber(cx, options, "step", 0.0)));
		const std::vector<float> values = Sandbox::JsGui::optFloatArray(cx, options, "values");
		if (values.size() >= 2) {
			slider->setStops(values);
		}
		slider->setValue(float(Sandbox::JsGui::optNumber(cx, options, "value", 0.0)));
		slider->setTickFrequency(float(Sandbox::JsGui::optNumber(cx, options, "tickFrequency", 0.0)));
		const std::string tickStyle = Sandbox::JsGui::optString(cx, options, "tickStyle", "none");
		slider->setTickStyle(tickStyleFromString(tickStyle));

		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(240.0f, 32.0f));
		host->gui->setCanvasRect(*slider, rect);
		slider->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			Sandbox::JsGui::optBool(cx, options, "enabled", true));
		slider->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gSliderClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		auto* holder = new SliderHolder(cx, slider);
		JS_SetOpaque(obj, holder);
		JS_DefinePropertyValueStr(cx, obj, "onChange", JS_UNDEFINED,
								  JS_PROP_ENUMERABLE | JS_PROP_WRITABLE);
		Mh::Scripting::Qjs::connectQjsSignal(cx, obj, "onChange", slider->valueChanged, *holder);
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addSlider(slider);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<SliderHolder>(cx, gSliderClassId, thisVal);
}

JSValue js_slider_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<SliderHolder>(cx, gSliderClassId, thisVal);
}

JSValue js_slider_get_value(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(sliderFromThis(cx, thisVal)->value()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_set_value(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		sliderFromThis(cx, thisVal)->setValue(static_cast<float>(d));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_min(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(sliderFromThis(cx, thisVal)->minimum()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_max(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(sliderFromThis(cx, thisVal)->maximum()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_values(JSContext* cx, JSValueConst thisVal)
{
	try {
		const auto& range = sliderFromThis(cx, thisVal)->rangeValue();
		JSValue arr = JS_NewArray(cx);
		if (JS_IsException(arr)) return JS_EXCEPTION;
		for (std::size_t i = 0; i < range.stopCount(); ++i) {
			JS_SetPropertyUint32(cx, arr, static_cast<std::uint32_t>(i),
								 JS_NewFloat64(cx, double(range.stopValue(i))));
		}
		return arr;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_set_values(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		sliderFromThis(cx, thisVal)->setStops(Sandbox::JsGui::floatArrayFromValue(cx, val));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_discrete(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, sliderFromThis(cx, thisVal)->discrete());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_stop_count(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(sliderFromThis(cx, thisVal)->stopCount()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_tick_frequency(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(sliderFromThis(cx, thisVal)->tickFrequency()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_set_tick_frequency(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		sliderFromThis(cx, thisVal)->setTickFrequency(static_cast<float>(d));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_tick_style(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewString(cx, tickStyleName(sliderFromThis(cx, thisVal)->tickStyle()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_set_tick_style(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		auto* slider = sliderFromThis(cx, thisVal);
		if (JS_IsString(val)) {
			slider->setTickStyle(tickStyleFromString(Sandbox::JsGui::valueToUtf8(cx, val)));
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_fill(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewString(cx, sliderFromThis(cx, thisVal)->fillVisible() ? "wedge" : "none");
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_set_fill(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		auto* slider = sliderFromThis(cx, thisVal);
		if (JS_IsString(val)) {
			const std::string fill = Sandbox::JsGui::valueToUtf8(cx, val);
			if (fill == "none") {
				slider->setFillVisible(false);
			} else if (fill == "wedge") {
				slider->setFillVisible(true);
			} else {
				throw std::runtime_error("GUI.Slider: unknown fill '" + fill + "'");
			}
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_enabled(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, sliderFromThis(cx, thisVal)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_set_enabled(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		sliderFromThis(cx, thisVal)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, sliderFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		sliderFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_slider_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Slider.remove: graphics is not available");
		}
		host->gui->removeWidget(sliderFromThis(cx, thisVal));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiSliderClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_slider_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_slider_dispose),
		JS_CGETSET_DEF("value", js_slider_get_value, js_slider_set_value),
		JS_CGETSET_DEF("min", js_slider_get_min, nullptr),
		JS_CGETSET_DEF("max", js_slider_get_max, nullptr),
		JS_CGETSET_DEF("values", js_slider_get_values, js_slider_set_values),
		JS_CGETSET_DEF("discrete", js_slider_get_discrete, nullptr),
		JS_CGETSET_DEF("stopCount", js_slider_get_stop_count, nullptr),
		JS_CGETSET_DEF("tickFrequency", js_slider_get_tick_frequency, js_slider_set_tick_frequency),
		JS_CGETSET_DEF("tickStyle", js_slider_get_tick_style, js_slider_set_tick_style),
		JS_CGETSET_DEF("fill", js_slider_get_fill, js_slider_set_fill),
		JS_CGETSET_DEF("enabled", js_slider_get_enabled, js_slider_set_enabled),
		JS_CGETSET_DEF("hidden", js_slider_get_hidden, js_slider_set_hidden),
		JS_CFUNC_DEF("remove", 0, js_slider_remove),
	};
	Sandbox::JsGui::registerDirectClass<SliderHolder>(
		cx, moduleObj, gSliderClassId, "Slider", js_slider_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
