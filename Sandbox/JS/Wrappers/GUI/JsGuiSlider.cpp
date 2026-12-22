#include "JsGuiSlider.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <JS/JsCompat.hpp>
#include <JS/JsCompat.hpp>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace JS {

namespace {

/// @brief The host the registered functions talk to; see `JsSystem.cpp`.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief The `GUI.Slider` wrapper class.
ClassCreator SliderClass;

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

/// @brief Reads a numeric value; a non-array or non-numeric entry yields an empty list.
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

/// @brief Reads a numeric array property; a missing or malformed value yields an empty list.
std::vector<float> numberArrayProperty(JSContext* cx, JS::HandleObject object, const char* name)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value)) {
		return {};
	}
	return numberArrayFromValue(cx, value);
}

/// @brief The script spelling of a slider tick placement.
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

/// @brief Parses a slider tick placement.
Lotte::Gui::SliderTickStyle tickStyleFromString(const std::string& name)
{
	if (name == "above") return Lotte::Gui::SliderTickStyle::AboveTick;
	if (name == "below") return Lotte::Gui::SliderTickStyle::BelowTick;
	if (name == "both") return Lotte::Gui::SliderTickStyle::BothTicks;
	if (name == "none") return Lotte::Gui::SliderTickStyle::NoTickMarks;
	throw std::runtime_error("GUI.Slider: unknown tickStyle '" + name + "'");
}

/// @brief The slider behind `this`, never null.
std::shared_ptr<Lotte::Gui::Slider> sliderFromThis(JS::CallArgs& args)
{
	auto holder = getNativePointer<std::shared_ptr<Lotte::Gui::Slider>>(
		args.thisv().toObjectOrNull());
	if (!holder || !*holder) {
		throw std::runtime_error("GUI.Slider: the widget is not valid");
	}
	return *holder;
}

/// @brief `new GUI.Slider(options)`.
bool js_gui_slider_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Slider: graphics is not available");
		}
		JS::RootedObject options(cx, JS_NewPlainObject(cx));
		if (argc >= 1 && args.get(0).isObject()) {
			options = &args.get(0).toObject();
		}
		Lotte::Gui::SliderOrientation orientation = Lotte::Gui::SliderOrientation::Horizontal;
		JS::RootedValue orientationValue(cx);
		if (JS_GetProperty(cx, options, "orientation", &orientationValue) &&
			orientationValue.isString()) {
			const std::string name = JsToNativeString(cx, orientationValue.toString());
			if (name == "vertical") {
				orientation = Lotte::Gui::SliderOrientation::Vertical;
			} else if (name != "horizontal") {
				throw std::runtime_error("GUI.Slider: unknown orientation '" + name + "'");
			}
		}
		auto slider = std::make_shared<Lotte::Gui::Slider>(orientation);
		if (host->theme != nullptr) {
			slider->setTheme(host->theme);
		}
		// Three recipes, one widget: `gold` (the default) has the ringed groove, `plain` the same
		// groove without it, and `wedge` a volume fader whose gold wedge *is* the indicator - so
		// it has no thumb and takes the pointer across the whole track.
		std::string look = "gold";
		JS::RootedValue lookValue(cx);
		if (JS_GetProperty(cx, options, "look", &lookValue) && lookValue.isString()) {
			look = JsToNativeString(cx, lookValue.toString());
		}
		if (look == "plain") {
			slider->setThemeElements(orientation == Lotte::Gui::SliderOrientation::Vertical
				? Lotte::Gui::ThemeElement::SliderTrackVerticalPlain
				: Lotte::Gui::ThemeElement::SliderTrackPlain,
				Lotte::Gui::ThemeElement::SliderThumb);
		} else if (look == "wedge") {
			if (orientation == Lotte::Gui::SliderOrientation::Vertical) {
				// The wedge is a horizontal level indicator; a vertical fader uses the vertical
				// stone track and no fill instead of stretching that slab sideways.
				slider->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackVertical,
					Lotte::Gui::ThemeElement::SliderThumb);
			} else {
				slider->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackWedge,
					Lotte::Gui::ThemeElement::SliderThumb);
				// The wedge art puts its groove at 58..86% of the slab, so the gem's centre belongs at
				// 72% - the reference image has its gem there too. Size, pointer mapping and hover are
				// the same as every other slider: a fader whose handle is smaller than its neighbour's
				// reads as a different control, not as a different skin.
				slider->setThumbBand(0.72f);
			}
		} else if (look != "gold") {
			throw std::runtime_error("GUI.Slider: unknown look '" + look + "'");
		} else if (orientation == Lotte::Gui::SliderOrientation::Vertical) {
			slider->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackVertical,
				Lotte::Gui::ThemeElement::SliderThumb);
		}
		if (orientation == Lotte::Gui::SliderOrientation::Vertical) {
			// There is no vertical wedge-fill recipe; the vertical track's own groove is the
			// indicator, so hiding the horizontal fill avoids a sideways wedge.
			slider->setFillVisible(false);
		}
		std::string fill = "none";
		JS::RootedValue fillValue(cx);
		if (JS_GetProperty(cx, options, "fill", &fillValue) && fillValue.isString()) {
			fill = JsToNativeString(cx, fillValue.toString());
		}
		if (fill == "wedge") {
			slider->setFillVisible(orientation != Lotte::Gui::SliderOrientation::Vertical);
		} else if (fill != "none") {
			throw std::runtime_error("GUI.Slider: unknown fill '" + fill + "'");
		}
		slider->setRange(float(numberProperty(cx, options, "min", 0.0)),
						 float(numberProperty(cx, options, "max", 1.0)),
						 float(numberProperty(cx, options, "step", 0.0)));
		const std::vector<float> values = numberArrayProperty(cx, options, "values");
		if (values.size() >= 2) {
			slider->setStops(values);
		}
		slider->setValue(float(numberProperty(cx, options, "value", 0.0)));
		slider->setTickFrequency(float(numberProperty(cx, options, "tickFrequency", 0.0)));
		std::string tickStyle = "none";
		JS::RootedValue tickValue(cx);
		if (JS_GetProperty(cx, options, "tickStyle", &tickValue) && tickValue.isString()) {
			tickStyle = JsToNativeString(cx, tickValue.toString());
		}
		if (tickStyle == "above") {
			slider->setTickStyle(Lotte::Gui::SliderTickStyle::AboveTick);
		} else if (tickStyle == "below") {
			slider->setTickStyle(Lotte::Gui::SliderTickStyle::BelowTick);
		} else if (tickStyle == "both") {
			slider->setTickStyle(Lotte::Gui::SliderTickStyle::BothTicks);
		} else if (tickStyle != "none") {
			throw std::runtime_error("GUI.Slider: unknown tickStyle '" + tickStyle + "'");
		}
		// Canvas units, like every other widget: the viewport turns them into pixels.
		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 240.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", 32.0));
		host->gui->setCanvasRect(*slider, rect);
		slider->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			boolProperty(cx, options, "enabled", true));
		slider->setHidden(boolProperty(cx, options, "hidden", false));

		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &SliderClass.protoClass, *SliderClass.prototype));
		setNativePointer(object, new std::shared_ptr<Lotte::Gui::Slider>(slider));
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(slider.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		// The handler exists before the widget reaches the scene, so no drag can land
		// on an object whose property is not there yet.
		JS::RootedValue undefined(cx, JS::UndefinedValue());
		JS_DefineProperty(cx, object, "onChange", undefined, JSPROP_ENUMERATE | JSPROP_PERMANENT);
		connectSignalToJS(cx, object, "onChange", slider->valueChanged);
		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addSlider(slider);
		}
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Finalizer of `GUI.Slider`: drops the shared widget.
void js_gui_slider_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<std::shared_ptr<Lotte::Gui::Slider>>(gcx, obj);
}

/// @brief `slider.value`.
bool js_slider_get_value(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), sliderFromThis(args)->value());
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.value = value`.
bool js_slider_set_value(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		auto slider = sliderFromThis(args);
		slider->setValue(static_cast<float>(args.get(0).toNumber()));
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.min`.
bool js_slider_get_min(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), sliderFromThis(args)->minimum());
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.max`.
bool js_slider_get_max(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), sliderFromThis(args)->maximum());
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.values`: the explicit stops, or an empty array for a continuous slider.
bool js_slider_get_values(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const auto& range = sliderFromThis(args)->rangeValue();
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

/// @brief `slider.values = [...]`: replaces the stops; an empty list restores the range.
bool js_slider_set_values(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		std::vector<float> values = numberArrayFromValue(cx, args.get(0));
		sliderFromThis(args)->setStops(std::move(values));
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.discrete`: true while the slider snaps to explicit stops.
bool js_slider_get_discrete(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), sliderFromThis(args)->discrete());
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.stopCount`: number of explicit stops.
bool js_slider_get_stop_count(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(),
			static_cast<double>(sliderFromThis(args)->stopCount()));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.tickFrequency`.
bool js_slider_get_tick_frequency(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), sliderFromThis(args)->tickFrequency());
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.tickFrequency = value`.
bool js_slider_set_tick_frequency(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		sliderFromThis(args)->setTickFrequency(static_cast<float>(args.get(0).toNumber()));
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.tickStyle`.
bool js_slider_get_tick_style(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		args.rval().setString(JS_NewStringCopyZ(cx,
			tickStyleName(sliderFromThis(args)->tickStyle())));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.tickStyle = value`.
bool js_slider_set_tick_style(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (args.get(0).isString()) {
			sliderFromThis(args)->setTickStyle(tickStyleFromString(
				JsToNativeString(cx, args.get(0).toString())));
		}
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.fill`: `'none'` or `'wedge'`.
bool js_slider_get_fill(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		args.rval().setString(JS_NewStringCopyZ(cx,
			sliderFromThis(args)->fillVisible() ? "wedge" : "none"));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.fill = value`.
bool js_slider_set_fill(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (args.get(0).isString()) {
			const std::string fill = JsToNativeString(cx, args.get(0).toString());
			if (fill == "none") {
				sliderFromThis(args)->setFillVisible(false);
			} else if (fill == "wedge") {
				sliderFromThis(args)->setFillVisible(true);
			} else {
				throw std::runtime_error("GUI.Slider: unknown fill '" + fill + "'");
			}
		}
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.enabled`.
bool js_slider_get_enabled(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(),
			sliderFromThis(args)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.enabled = value`.
bool js_slider_set_enabled(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		sliderFromThis(args)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.hidden`.
bool js_slider_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), sliderFromThis(args)->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.hidden = value`.
bool js_slider_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		sliderFromThis(args)->setHidden(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `slider.remove()`: takes the widget off the screen.
bool js_slider_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Slider.remove: graphics is not available");
		}
		host->gui->removeWidget(sliderFromThis(args).get());
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace

void RegisterGuiSliderClass(JSContext* cx, const JS::HandleObject& global, Sandbox::ScriptHost& host)
{
	gHost = &host;

	std::memset(&SliderClass.protoClass, 0, sizeof(JSClass));
	std::memset(&SliderClass.ops, 0, sizeof(JSClassOps));
	SliderClass.name = "Slider";
	SliderClass.nargs = 1;
	SliderClass.constructor = js_gui_slider_constructor;
	SliderClass.ops.construct = js_gui_slider_constructor;
	SliderClass.ops.finalize = js_gui_slider_finalizer;
	SliderClass.protoClass.cOps = &SliderClass.ops;
	SliderClass.protoClass.name = "Slider";
	// Foreground finalization: the finalizer releases a shared widget whose signal
	// owns a JavaScript root.
	SliderClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	SliderClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &SliderClass.protoClass));
	SliderClass.ps.push_back(JS_PSGS("value", js_slider_get_value, js_slider_set_value,
		JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSG("min", js_slider_get_min, JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSG("max", js_slider_get_max, JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSGS("values", js_slider_get_values, js_slider_set_values,
		JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSG("discrete", js_slider_get_discrete, JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSG("stopCount", js_slider_get_stop_count, JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSGS("tickFrequency", js_slider_get_tick_frequency,
		js_slider_set_tick_frequency, JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSGS("tickStyle", js_slider_get_tick_style,
		js_slider_set_tick_style, JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSGS("fill", js_slider_get_fill, js_slider_set_fill,
		JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSGS("enabled", js_slider_get_enabled, js_slider_set_enabled,
		JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PSGS("hidden", js_slider_get_hidden, js_slider_set_hidden,
		JSPROP_ENUMERATE));
	SliderClass.ps.push_back(JS_PS_END);
	SliderClass.static_ps.push_back(JS_PS_END);
	SliderClass.fs.push_back(JS_FN("remove", js_slider_remove, 0, 0));
	SliderClass.fs.push_back(JS_FS_END);
	SliderClass.static_fs.push_back(JS_FS_END);
	SliderClass.registerToJS(cx, global, *SliderClass.prototype);
}

} // namespace JS
