#include "JsGuiCheckBox.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <stdexcept>
#include <string>

namespace JS {

namespace {

using CheckBoxHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::CheckBox, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gCheckBoxClassId = 0;

Lotte::Gui::CheckBox* checkBoxFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<CheckBoxHolder>(cx, gCheckBoxClassId, thisVal)->raw();
}

JSValue js_check_box_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.CheckBox: graphics is not available");
		}
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;

		auto checkBox = std::make_shared<Lotte::Gui::CheckBox>();
		if (host->theme != nullptr) {
			checkBox->setTheme(host->theme, Lotte::Gui::ThemeElement::CheckBox);
		}
		checkBox->setCaptionPainter(host->gui->textPainter());
		checkBox->setCaptionText(Sandbox::JsGui::optString(cx, options, "text"));
		checkBox->setChecked(Sandbox::JsGui::optBool(cx, options, "checked", false));
		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(220.0f, 32.0f));
		host->gui->setCanvasRect(*checkBox, rect);
		checkBox->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			Sandbox::JsGui::optBool(cx, options, "enabled", true));
		checkBox->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gCheckBoxClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		auto* holder = new CheckBoxHolder(cx, checkBox);
		JS_SetOpaque(obj, holder);
		Mh::Scripting::Qjs::connectProjectedQjsSignal(
			cx, obj, "onChange", checkBox->toggled,
			[](Lotte::Gui::AbstractButton*, bool checked) { return checked; }, *holder);
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addWidget(checkBox);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<CheckBoxHolder>(cx, gCheckBoxClassId, thisVal);
}

JSValue js_check_box_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<CheckBoxHolder>(cx, gCheckBoxClassId, thisVal);
}

JSValue js_check_box_get_checked(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, checkBoxFromThis(cx, thisVal)->isChecked());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_set_checked(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		checkBoxFromThis(cx, thisVal)->setChecked(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_get_text(JSContext* cx, JSValueConst thisVal)
{
	try {
		const std::string& text = checkBoxFromThis(cx, thisVal)->captionText();
		return JS_NewStringLen(cx, text.data(), text.size());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_set_text(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		auto* box = checkBoxFromThis(cx, thisVal);
		if (JS_IsString(val)) {
			box->setCaptionText(Sandbox::JsGui::valueToUtf8(cx, val));
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_get_enabled(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, checkBoxFromThis(cx, thisVal)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_set_enabled(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		checkBoxFromThis(cx, thisVal)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, checkBoxFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		checkBoxFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_check_box_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.CheckBox.remove: graphics is not available");
		}
		host->gui->removeWidget(checkBoxFromThis(cx, thisVal));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiCheckBoxClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_check_box_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_check_box_dispose),
		JS_CGETSET_DEF("checked", js_check_box_get_checked, js_check_box_set_checked),
		JS_CGETSET_DEF("text", js_check_box_get_text, js_check_box_set_text),
		JS_CGETSET_DEF("enabled", js_check_box_get_enabled, js_check_box_set_enabled),
		JS_CGETSET_DEF("hidden", js_check_box_get_hidden, js_check_box_set_hidden),
		JS_CFUNC_DEF("remove", 0, js_check_box_remove),
	};
	Sandbox::JsGui::registerDirectClass<CheckBoxHolder>(
		cx, moduleObj, gCheckBoxClassId, "CheckBox", js_check_box_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
