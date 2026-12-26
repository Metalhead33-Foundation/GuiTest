#include "JsGuiTextInput.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

namespace JS {

namespace {

using TextInputHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::TextInput, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gTextInputClassId = 0;

Lotte::Gui::TextInputMode inputModeFromString(const std::string& value)
{
	if (value == "integer") return Lotte::Gui::TextInputMode::Integer;
	if (value == "decimal") return Lotte::Gui::TextInputMode::Decimal;
	if (value == "hex" || value == "hexadecimal") return Lotte::Gui::TextInputMode::Hexadecimal;
	return Lotte::Gui::TextInputMode::Text;
}

const char* inputModeName(Lotte::Gui::TextInputMode mode) noexcept
{
	switch (mode) {
		case Lotte::Gui::TextInputMode::Integer: return "integer";
		case Lotte::Gui::TextInputMode::Decimal: return "decimal";
		case Lotte::Gui::TextInputMode::Hexadecimal: return "hex";
		case Lotte::Gui::TextInputMode::Text: break;
	}
	return "text";
}

Lotte::Gui::TextInput* inputFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<TextInputHolder>(cx, gTextInputClassId, thisVal)->raw();
}

JSValue js_text_input_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.TextInput: graphics is not available");
		}
		if (argc < 1 || !JS_IsObject(argv[0])) {
			throw std::runtime_error("GUI.TextInput: expected an options object");
		}
		const JSValueConst options = argv[0];

		auto input = std::make_shared<Lotte::Gui::TextInput>(
			Sandbox::JsGui::optBool(cx, options, "multiline", false));
		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(220.0f, 28.0f));
		host->gui->setCanvasRect(*input, rect);
		input->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));
		input->setPlaceholder(Sandbox::JsGui::optString(cx, options, "placeholder"));
		input->setText(Sandbox::JsGui::optString(cx, options, "text"));
		input->setFocus(Sandbox::JsGui::optBool(cx, options, "focused", false));
		input->setInputMode(inputModeFromString(
			Sandbox::JsGui::optString(cx, options, "inputMode", "text")));
		input->setPainter(host->gui->textPainter());
		input->setClipboard([host]() { return host->clipboardText; },
							[host](std::string_view text) {
								host->clipboardText = std::string(text);
							});
		if (host->theme != nullptr) {
			input->setTheme(host->theme);
		}

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gTextInputClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		auto* holder = new TextInputHolder(cx, input);
		JS_SetOpaque(obj, holder);
		Mh::Scripting::Qjs::connectProjectedQjsSignal(
			cx, obj, "onChange", input->textChanged,
			[](Lotte::Gui::TextInput*, const std::string& text) { return text; }, *holder);
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addWidget(input);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<TextInputHolder>(cx, gTextInputClassId, thisVal);
}

JSValue js_text_input_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<TextInputHolder>(cx, gTextInputClassId, thisVal);
}

JSValue js_text_input_get_text(JSContext* cx, JSValueConst thisVal)
{
	try {
		const std::string& text = inputFromThis(cx, thisVal)->text();
		return JS_NewStringLen(cx, text.data(), text.size());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_set_text(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		auto* input = inputFromThis(cx, thisVal);
		if (JS_IsString(val)) {
			input->setText(Sandbox::JsGui::valueToUtf8(cx, val));
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_get_input_mode(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewString(cx, inputModeName(inputFromThis(cx, thisVal)->inputMode()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_set_input_mode(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		auto* input = inputFromThis(cx, thisVal);
		if (JS_IsString(val)) {
			input->setInputMode(inputModeFromString(Sandbox::JsGui::valueToUtf8(cx, val)));
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_get_placeholder(JSContext* cx, JSValueConst thisVal)
{
	try {
		const std::string& text = inputFromThis(cx, thisVal)->placeholder();
		return JS_NewStringLen(cx, text.data(), text.size());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_set_placeholder(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		auto* input = inputFromThis(cx, thisVal);
		if (JS_IsString(val)) {
			input->setPlaceholder(Sandbox::JsGui::valueToUtf8(cx, val));
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_get_focused(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, inputFromThis(cx, thisVal)->hasFocus());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, inputFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		inputFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_text_input_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.TextInput.remove: graphics is not available");
		}
		host->gui->removeWidget(inputFromThis(cx, thisVal));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiTextInputClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_text_input_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_text_input_dispose),
		JS_CGETSET_DEF("text", js_text_input_get_text, js_text_input_set_text),
		JS_CGETSET_DEF("placeholder", js_text_input_get_placeholder, js_text_input_set_placeholder),
		JS_CGETSET_DEF("inputMode", js_text_input_get_input_mode, js_text_input_set_input_mode),
		JS_CGETSET_DEF("focused", js_text_input_get_focused, nullptr),
		JS_CGETSET_DEF("hidden", js_text_input_get_hidden, js_text_input_set_hidden),
		JS_CFUNC_DEF("remove", 0, js_text_input_remove),
	};
	Sandbox::JsGui::registerDirectClass<TextInputHolder>(
		cx, moduleObj, gTextInputClassId, "TextInput", js_text_input_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
