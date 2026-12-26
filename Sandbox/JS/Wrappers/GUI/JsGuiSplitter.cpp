#include "JsGuiSplitter.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace JS {

namespace {

using SplitterHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::Splitter, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gSplitterClassId = 0;

Lotte::Gui::Splitter* splitterFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<SplitterHolder>(cx, gSplitterClassId, thisVal)->raw();
}

Lotte::Gui::LabelAlign alignProperty(JSContext* cx, JSValueConst obj)
{
	const std::string align = Sandbox::JsGui::optString(cx, obj, "align", "centre");
	if (align == "left") {
		return Lotte::Gui::LabelAlign::Left;
	}
	if (align == "right") {
		return Lotte::Gui::LabelAlign::Right;
	}
	return Lotte::Gui::LabelAlign::Centre;
}

std::shared_ptr<Lotte::Gui::Label> makePane(JSContext* cx, JSValueConst definition)
{
	Sandbox::ScriptHost* host = gHost;
	auto label = std::make_shared<Lotte::Gui::Label>();
	label->setContent(Lotte::Gui::LabelContent::Text);
	const std::string keyFallback = Sandbox::JsGui::optString(cx, definition, "key");
	label->setText(Sandbox::JsGui::optString(cx, definition, "text", keyFallback));
	label->setAlign(alignProperty(cx, definition));
	label->setPainter(host->gui->textPainter());
	label->setTextMeasurer(host->gui->textMeasurer());
	if (host->theme != nullptr) {
		const auto enabled = static_cast<Lotte::Gui::WidgetState>(
			Lotte::Gui::WidgetStateFlag::Enabled);
		if (const std::optional<Lotte::Text::TextAttributes> style =
				host->theme->textStyle(Lotte::Gui::ThemeTextRole::Label, enabled)) {
			label->setAttributes(*style);
		}
	}
	return label;
}

JSValue js_splitter_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Splitter: graphics is not available");
		}
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;

		auto splitter = std::make_shared<Lotte::Gui::Splitter>();
		Lotte::Gui::SplitterStyle style;
		style.dividerThickness = static_cast<float>(
			Sandbox::JsGui::optNumber(cx, options, "thickness", style.dividerThickness));
		style.minSize = static_cast<float>(
			Sandbox::JsGui::optNumber(cx, options, "minSize", style.minSize));
		style.minExtra = static_cast<float>(
			Sandbox::JsGui::optNumber(cx, options, "minExtra", style.minExtra));
		splitter->setSplitterStyle(style);
		splitter->setOrientation(
			Sandbox::JsGui::optString(cx, options, "orientation", "vertical") == "horizontal"
				? Lotte::Gui::SplitOrientation::Horizontal
				: Lotte::Gui::SplitOrientation::Vertical);
		splitter->setTabStop(Sandbox::JsGui::optBool(cx, options, "tabStop", true));
		if (host->theme != nullptr) {
			splitter->setTheme(host->theme);
		}

		std::shared_ptr<Lotte::Gui::Label> first;
		std::shared_ptr<Lotte::Gui::Label> second;
		if (JS_IsObject(options)) {
			JSValue firstVal = JS_GetPropertyStr(cx, options, "first");
			if (!JS_IsException(firstVal) && JS_IsObject(firstVal)) {
				first = makePane(cx, firstVal);
			} else if (JS_IsException(firstVal)) {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, firstVal);

			JSValue secondVal = JS_GetPropertyStr(cx, options, "second");
			if (!JS_IsException(secondVal) && JS_IsObject(secondVal)) {
				second = makePane(cx, secondVal);
			} else if (JS_IsException(secondVal)) {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, secondVal);
		}
		splitter->setPanes(first, second);

		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(400.0f, 200.0f));
		host->gui->setCanvasRect(*splitter, rect);
		splitter->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addWidget(splitter);
		}

		if (JS_IsObject(options)) {
			JSValue ratioVal = JS_GetPropertyStr(cx, options, "ratio");
			bool hasRatio = false;
			if (!JS_IsException(ratioVal) && JS_IsNumber(ratioVal)) {
				double d = 0.0;
				if (JS_ToFloat64(cx, &d, ratioVal) >= 0) {
					splitter->setSplitRatio(static_cast<float>(d));
					hasRatio = true;
				} else {
					(void)JS_GetException(cx);
				}
			} else if (JS_IsException(ratioVal)) {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, ratioVal);

			if (!hasRatio) {
				JSValue posVal = JS_GetPropertyStr(cx, options, "position");
				if (!JS_IsException(posVal) && JS_IsNumber(posVal)) {
					double d = 0.0;
					if (JS_ToFloat64(cx, &d, posVal) >= 0) {
						splitter->setSplitPosition(static_cast<float>(d));
					} else {
						(void)JS_GetException(cx);
					}
				} else if (JS_IsException(posVal)) {
					(void)JS_GetException(cx);
				}
				JS_FreeValue(cx, posVal);
			}
		}

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gSplitterClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		JS_SetOpaque(obj, new SplitterHolder(cx, splitter));
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_splitter_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<SplitterHolder>(cx, gSplitterClassId, thisVal);
}

JSValue js_splitter_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<SplitterHolder>(cx, gSplitterClassId, thisVal);
}

JSValue js_splitter_get_ratio(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(splitterFromThis(cx, thisVal)->splitRatio()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_splitter_set_ratio(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		splitterFromThis(cx, thisVal)->setSplitRatio(static_cast<float>(d));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_splitter_get_position(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(splitterFromThis(cx, thisVal)->splitPosition()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_splitter_set_position(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		splitterFromThis(cx, thisVal)->setSplitPosition(static_cast<float>(d));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_splitter_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, splitterFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_splitter_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		splitterFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_splitter_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Splitter.remove: graphics is not available");
		}
		host->gui->removeWidget(splitterFromThis(cx, thisVal));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiSplitterClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_splitter_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_splitter_dispose),
		JS_CGETSET_DEF("ratio", js_splitter_get_ratio, js_splitter_set_ratio),
		JS_CGETSET_DEF("position", js_splitter_get_position, js_splitter_set_position),
		JS_CGETSET_DEF("hidden", js_splitter_get_hidden, js_splitter_set_hidden),
		JS_CFUNC_DEF("remove", 0, js_splitter_remove),
	};
	Sandbox::JsGui::registerDirectClass<SplitterHolder>(
		cx, moduleObj, gSplitterClassId, "Splitter", js_splitter_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
