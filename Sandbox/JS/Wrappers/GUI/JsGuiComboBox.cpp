#include "JsGuiComboBox.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace JS {

namespace {

using ComboBoxHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::ComboBox, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gComboBoxClassId = 0;

Lotte::Gui::ComboBox* comboBoxFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<ComboBoxHolder>(cx, gComboBoxClassId, thisVal)->raw();
}

JSValue js_combo_box_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.ComboBox: graphics is not available");
		}
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;

		std::vector<std::string> items = Sandbox::JsGui::optStringArray(cx, options, "items");
		const int selected = static_cast<int>(Sandbox::JsGui::optNumber(cx, options, "selected", -1.0));
		auto comboBox = std::make_shared<Lotte::Gui::ComboBox>(std::move(items), selected);
		comboBox->setTextPainter(host->gui->textPainter());
		comboBox->setPopupHost(&host->gui->popups());
		if (host->theme != nullptr) {
			comboBox->setTheme(host->theme);
		}
		const Lotte::Gui::ComboBoxStyle& style = comboBox->comboBoxStyle();
		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(220.0f, style.headerHeight));
		host->gui->setCanvasRect(*comboBox, rect);
		comboBox->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			Sandbox::JsGui::optBool(cx, options, "enabled", true));
		comboBox->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gComboBoxClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		auto* holder = new ComboBoxHolder(cx, comboBox);
		JS_SetOpaque(obj, holder);
		Mh::Scripting::Qjs::connectProjectedQjsSignal(
			cx, obj, "onChange", comboBox->currentChanged,
			[](Lotte::Gui::ComboBox*, int index) { return index; }, *holder);
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addWidget(comboBox);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<ComboBoxHolder>(cx, gComboBoxClassId, thisVal);
}

JSValue js_combo_box_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<ComboBoxHolder>(cx, gComboBoxClassId, thisVal);
}

JSValue js_combo_box_get_index(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewInt32(cx, comboBoxFromThis(cx, thisVal)->currentIndex());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_set_index(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		comboBoxFromThis(cx, thisVal)->setCurrentIndex(static_cast<int>(d));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_get_text(JSContext* cx, JSValueConst thisVal)
{
	try {
		const std::string& text = comboBoxFromThis(cx, thisVal)->currentText();
		return JS_NewStringLen(cx, text.data(), text.size());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_get_items(JSContext* cx, JSValueConst thisVal)
{
	try {
		return Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::string>>::toJs(
			cx, comboBoxFromThis(cx, thisVal)->items());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_get_open(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, comboBoxFromThis(cx, thisVal)->isOpen());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_get_enabled(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, comboBoxFromThis(cx, thisVal)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_set_enabled(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		comboBoxFromThis(cx, thisVal)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, comboBoxFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		comboBoxFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_combo_box_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.ComboBox.remove: graphics is not available");
		}
		host->gui->removeWidget(comboBoxFromThis(cx, thisVal));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiComboBoxClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_combo_box_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_combo_box_dispose),
		JS_CGETSET_DEF("index", js_combo_box_get_index, js_combo_box_set_index),
		JS_CGETSET_DEF("text", js_combo_box_get_text, nullptr),
		JS_CGETSET_DEF("items", js_combo_box_get_items, nullptr),
		JS_CGETSET_DEF("open", js_combo_box_get_open, nullptr),
		JS_CGETSET_DEF("enabled", js_combo_box_get_enabled, js_combo_box_set_enabled),
		JS_CGETSET_DEF("hidden", js_combo_box_get_hidden, js_combo_box_set_hidden),
		JS_CFUNC_DEF("remove", 0, js_combo_box_remove),
	};
	Sandbox::JsGui::registerDirectClass<ComboBoxHolder>(
		cx, moduleObj, gComboBoxClassId, "ComboBox", js_combo_box_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
