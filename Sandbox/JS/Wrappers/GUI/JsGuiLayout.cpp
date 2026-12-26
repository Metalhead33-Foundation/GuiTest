#include "JsGuiLayout.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Lotte/Gui/Core/LteGuiViewport.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <optional>
#include <stdexcept>
#include <string>

namespace JS {

namespace {

using LayoutHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::GuiViewport, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gLayoutClassId = 0;

Lotte::Gui::GuiViewport* layoutFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<LayoutHolder>(cx, gLayoutClassId, thisVal)->raw();
}

Sandbox::GuiScene& scene()
{
	if (gHost == nullptr || gHost->gui == nullptr) {
		throw std::runtime_error("GUI.Layout: graphics is not available");
	}
	return *gHost->gui;
}

JSValue js_layout_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::GuiScene& gui = scene();
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;

		Lotte::Gui::ViewportSettings settings;
		settings.canvas = glm::fvec2(
			static_cast<float>(Sandbox::JsGui::optNumber(cx, options, "width", double(settings.canvas.x))),
			static_cast<float>(Sandbox::JsGui::optNumber(cx, options, "height", double(settings.canvas.y))));
		settings.uiScale = static_cast<float>(
			Sandbox::JsGui::optNumber(cx, options, "uiScale", double(settings.uiScale)));
		settings.minimumScale = static_cast<float>(
			Sandbox::JsGui::optNumber(cx, options, "minScale", double(settings.minimumScale)));
		settings.maximumScale = static_cast<float>(
			Sandbox::JsGui::optNumber(cx, options, "maxScale", double(settings.maximumScale)));
		if (const std::optional<std::string> mode = Sandbox::JsGui::optOptionalString(cx, options, "mode");
			mode.has_value()) {
			Lotte::Gui::ScaleMode parsed = Lotte::Gui::ScaleMode::Fit;
			if (!Lotte::Gui::parseScaleMode(*mode, parsed)) {
				throw std::runtime_error("GUI.Layout: unknown mode '" + *mode + "'");
			}
			settings.mode = parsed;
		}

		const auto current = gui.viewport();
		auto viewport = std::make_shared<Lotte::Gui::GuiViewport>(
			settings, current ? current->resolution() : glm::fvec2(1.0f));
		gui.setViewport(viewport);

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gLayoutClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		JS_SetOpaque(obj, new LayoutHolder(cx, viewport));
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<LayoutHolder>(cx, gLayoutClassId, thisVal);
}

JSValue js_layout_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<LayoutHolder>(cx, gLayoutClassId, thisVal);
}

JSValue js_layout_get_width(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(layoutFromThis(cx, thisVal)->canvasSize().x));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_height(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(layoutFromThis(cx, thisVal)->canvasSize().y));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_scale(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(layoutFromThis(cx, thisVal)->scale()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_aspect(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(layoutFromThis(cx, thisVal)->aspect()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_visible_width(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(layoutFromThis(cx, thisVal)->visibleSize().x));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_visible_height(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(layoutFromThis(cx, thisVal)->visibleSize().y));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_mode(JSContext* cx, JSValueConst thisVal)
{
	try {
		const char* name = Lotte::Gui::scaleModeName(layoutFromThis(cx, thisVal)->settings().mode);
		return JS_NewString(cx, name != nullptr ? name : "fit");
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_resolution(JSContext* cx, JSValueConst thisVal)
{
	try {
		const glm::fvec2 size = layoutFromThis(cx, thisVal)->resolution();
		JSValue obj = JS_NewObject(cx);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		JS_DefinePropertyValueStr(cx, obj, "width", JS_NewFloat64(cx, double(size.x)), JS_PROP_ENUMERABLE);
		JS_DefinePropertyValueStr(cx, obj, "height", JS_NewFloat64(cx, double(size.y)), JS_PROP_ENUMERABLE);
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_get_ui_scale(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(layoutFromThis(cx, thisVal)->settings().uiScale));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_set_ui_scale(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		auto* viewport = layoutFromThis(cx, thisVal);
		Lotte::Gui::ViewportSettings settings = viewport->settings();
		settings.uiScale = static_cast<float>(d);
		viewport->setSettings(settings);
		scene().applyViewport();
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue layoutNormalized(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv, bool horizontal)
{
	try {
		auto* viewport = layoutFromThis(cx, thisVal);
		double fraction = 0.0;
		if (argc >= 1 && JS_ToFloat64(cx, &fraction, argv[0]) < 0) {
			return JS_EXCEPTION;
		}
		const glm::fvec2& canvas = viewport->canvasSize();
		return JS_NewFloat64(cx, fraction * double(horizontal ? canvas.x : canvas.y));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_layout_x(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return layoutNormalized(cx, thisVal, argc, argv, true);
}

JSValue js_layout_y(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return layoutNormalized(cx, thisVal, argc, argv, false);
}

JSValue js_layout_w(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return layoutNormalized(cx, thisVal, argc, argv, true);
}

JSValue js_layout_h(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return layoutNormalized(cx, thisVal, argc, argv, false);
}

} // namespace

void RegisterGuiLayoutClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_layout_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_layout_dispose),
		JS_CGETSET_DEF("width", js_layout_get_width, nullptr),
		JS_CGETSET_DEF("height", js_layout_get_height, nullptr),
		JS_CGETSET_DEF("uiScale", js_layout_get_ui_scale, js_layout_set_ui_scale),
		JS_CGETSET_DEF("scale", js_layout_get_scale, nullptr),
		JS_CGETSET_DEF("aspect", js_layout_get_aspect, nullptr),
		JS_CGETSET_DEF("visibleWidth", js_layout_get_visible_width, nullptr),
		JS_CGETSET_DEF("visibleHeight", js_layout_get_visible_height, nullptr),
		JS_CGETSET_DEF("mode", js_layout_get_mode, nullptr),
		JS_CGETSET_DEF("resolution", js_layout_get_resolution, nullptr),
		JS_CFUNC_DEF("x", 1, js_layout_x),
		JS_CFUNC_DEF("y", 1, js_layout_y),
		JS_CFUNC_DEF("w", 1, js_layout_w),
		JS_CFUNC_DEF("h", 1, js_layout_h),
	};
	Sandbox::JsGui::registerDirectClass<LayoutHolder>(
		cx, moduleObj, gLayoutClassId, "Layout", js_layout_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])));
}

} // namespace JS
