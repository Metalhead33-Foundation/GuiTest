#include "JsGuiTextInput.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace JS {

namespace {

/// @brief The host the registered functions talk to; see `JsSystem.cpp`.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief The `GUI.TextInput` wrapper class.
ClassCreator TextInputClass;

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

/// @brief Reads a string property, falling back when it is missing or not a string.
std::string stringProperty(JSContext* cx, JS::HandleObject object, const char* name,
						   const std::string& fallback)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || !value.isString()) {
		return fallback;
	}
	return JsToNativeString(cx, value.toString());
}

/// @brief Maps the script's `inputMode` string to the native mode.
Lotte::Gui::TextInputMode inputModeFromString(const std::string& value)
{
	if (value == "integer") return Lotte::Gui::TextInputMode::Integer;
	if (value == "decimal") return Lotte::Gui::TextInputMode::Decimal;
	if (value == "hex" || value == "hexadecimal") return Lotte::Gui::TextInputMode::Hexadecimal;
	return Lotte::Gui::TextInputMode::Text;
}

/// @brief The script spelling of a native input mode.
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

/// @brief The text field behind `this`, never null.
std::shared_ptr<Lotte::Gui::TextInput> inputFromThis(JS::CallArgs& args)
{
	auto holder = getNativePointer<std::shared_ptr<Lotte::Gui::TextInput>>(
		args.thisv().toObjectOrNull());
	if (!holder || !*holder) {
		throw std::runtime_error("GUI.TextInput: the field is not valid");
	}
	return *holder;
}

/// @brief `new GUI.TextInput(options)`.
bool js_text_input_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.TextInput: graphics is not available");
		}
		if (argc < 1 || !args.get(0).isObject()) {
			throw std::runtime_error("GUI.TextInput: expected an options object");
		}
		JS::RootedObject options(cx, &args.get(0).toObject());

		auto input = std::make_shared<Lotte::Gui::TextInput>(
			boolProperty(cx, options, "multiline", false));
		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 220.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", 28.0));
		host->gui->setCanvasRect(*input, rect);
		input->setHidden(boolProperty(cx, options, "hidden", false));
		input->setPlaceholder(stringProperty(cx, options, "placeholder", std::string()));
		input->setText(stringProperty(cx, options, "text", std::string()));
		input->setFocus(boolProperty(cx, options, "focused", false));
		input->setInputMode(inputModeFromString(
			stringProperty(cx, options, "inputMode", "text")));
		// The scene's painter routes the buffer and the caret through the label/text pass; the
		// theme (when one is loaded) decides the frame.
		input->setPainter(host->gui->textPainter());
		// One string stands in for the platform clipboard. The host outlives the widgets (see
		// `GameSystem::stopScript`), so capturing it here cannot dangle.
		input->setClipboard([host]() { return host->clipboardText; },
							[host](std::string_view text) {
								host->clipboardText = std::string(text);
							});
		if (host->theme != nullptr) {
			input->setTheme(host->theme);
		}

		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &TextInputClass.protoClass, *TextInputClass.prototype));
		setNativePointer(object, new std::shared_ptr<Lotte::Gui::TextInput>(input));
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(input.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		// One handler for "the buffer changed", with the widget argument projected away: the
		// script owns exactly one field per handler.
		connectProjectedSignalToJS(cx, object, "onChange", input->textChanged,
			[](Lotte::Gui::TextInput*, const std::string& text) { return text; });
		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addWidget(input);
		}
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Finalizer of `GUI.TextInput`: drops the shared field.
void js_text_input_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<std::shared_ptr<Lotte::Gui::TextInput>>(gcx, obj);
}

/// @brief `input.text`.
bool js_text_input_get_text(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const std::string& text = inputFromThis(args)->text();
		args.rval().setString(JS_NewStringCopyN(cx, text.data(), text.size()));
		return true;
	}, cx, argc, vp);
}

/// @brief `input.text = value`.
bool js_text_input_set_text(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (args.get(0).isString()) {
			inputFromThis(args)->setText(JsToNativeString(cx, args.get(0).toString()));
		}
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `input.inputMode` (`text`, `integer`, `decimal` or `hex`).
bool js_text_input_get_input_mode(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const char* name = inputModeName(inputFromThis(args)->inputMode());
		args.rval().setString(JS_NewStringCopyZ(cx, name));
		return true;
	}, cx, argc, vp);
}

/// @brief `input.inputMode = value`.
bool js_text_input_set_input_mode(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (args.get(0).isString()) {
			inputFromThis(args)->setInputMode(inputModeFromString(
				JsToNativeString(cx, args.get(0).toString())));
		}
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `input.placeholder`.
bool js_text_input_get_placeholder(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const std::string& text = inputFromThis(args)->placeholder();
		args.rval().setString(JS_NewStringCopyN(cx, text.data(), text.size()));
		return true;
	}, cx, argc, vp);
}

/// @brief `input.placeholder = value`.
bool js_text_input_set_placeholder(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (args.get(0).isString()) {
			inputFromThis(args)->setPlaceholder(JsToNativeString(cx, args.get(0).toString()));
		}
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `input.focused`: true while the field owns the keyboard.
bool js_text_input_get_focused(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), inputFromThis(args)->hasFocus());
		return true;
	}, cx, argc, vp);
}

/// @brief `input.hidden`.
bool js_text_input_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), inputFromThis(args)->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `input.hidden = value`.
bool js_text_input_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		inputFromThis(args)->setHidden(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `input.remove()`: takes the field off the screen.
bool js_text_input_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.TextInput.remove: graphics is not available");
		}
		host->gui->removeWidget(inputFromThis(args).get());
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace

void RegisterGuiTextInputClass(JSContext* cx, const JS::HandleObject& global,
							   Sandbox::ScriptHost& host)
{
	gHost = &host;

	std::memset(&TextInputClass.protoClass, 0, sizeof(JSClass));
	std::memset(&TextInputClass.ops, 0, sizeof(JSClassOps));
	TextInputClass.name = "TextInput";
	TextInputClass.nargs = 1;
	TextInputClass.constructor = js_text_input_constructor;
	TextInputClass.ops.construct = js_text_input_constructor;
	TextInputClass.ops.finalize = js_text_input_finalizer;
	TextInputClass.protoClass.cOps = &TextInputClass.ops;
	TextInputClass.protoClass.name = "TextInput";
	TextInputClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	TextInputClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &TextInputClass.protoClass));
	TextInputClass.ps.push_back(JS_PSGS("text", js_text_input_get_text, js_text_input_set_text,
		JSPROP_ENUMERATE));
	TextInputClass.ps.push_back(JS_PSGS("placeholder", js_text_input_get_placeholder,
		js_text_input_set_placeholder, JSPROP_ENUMERATE));
	TextInputClass.ps.push_back(JS_PSGS("inputMode", js_text_input_get_input_mode,
		js_text_input_set_input_mode, JSPROP_ENUMERATE));
	TextInputClass.ps.push_back(JS_PSG("focused", js_text_input_get_focused, JSPROP_ENUMERATE));
	TextInputClass.ps.push_back(JS_PSGS("hidden", js_text_input_get_hidden,
		js_text_input_set_hidden, JSPROP_ENUMERATE));
	TextInputClass.ps.push_back(JS_PS_END);
	TextInputClass.static_ps.push_back(JS_PS_END);
	TextInputClass.fs.push_back(JS_FN("remove", js_text_input_remove, 0, 0));
	TextInputClass.fs.push_back(JS_FS_END);
	TextInputClass.static_fs.push_back(JS_FS_END);
	TextInputClass.registerToJS(cx, global, *TextInputClass.prototype);
}

} // namespace JS
