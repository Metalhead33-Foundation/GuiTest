#include "JsGuiCheckBox.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <cstring>
#include <stdexcept>
#include <string>

namespace JS {

namespace {

/// @brief The host the registered functions talk to; see `JsSystem.cpp`.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief The `GUI.CheckBox` wrapper class.
ClassCreator CheckBoxClass;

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

/// @brief The check box behind `this`, never null.
std::shared_ptr<Lotte::Gui::CheckBox> checkBoxFromThis(JS::CallArgs& args)
{
	auto holder = getNativePointer<std::shared_ptr<Lotte::Gui::CheckBox>>(
		args.thisv().toObjectOrNull());
	if (!holder || !*holder) {
		throw std::runtime_error("GUI.CheckBox: the widget is not valid");
	}
	return *holder;
}

/// @brief `new GUI.CheckBox(options)`.
bool js_gui_check_box_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.CheckBox: graphics is not available");
		}
		JS::RootedObject options(cx, JS_NewPlainObject(cx));
		if (argc >= 1 && args.get(0).isObject()) {
			options = &args.get(0).toObject();
		}
		auto checkBox = std::make_shared<Lotte::Gui::CheckBox>();
		if (host->theme != nullptr) {
			checkBox->setTheme(host->theme, Lotte::Gui::ThemeElement::CheckBox);
		}
		// A check box is a button with a glyph, and a button's caption is a label: without the
		// painter the glyph would be the only thing on screen.
		checkBox->setCaptionPainter(host->gui->textPainter());
		checkBox->setCaptionText(stringProperty(cx, options, "text", std::string()));
		checkBox->setChecked(boolProperty(cx, options, "checked", false));
		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 220.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", 32.0));
		host->gui->setCanvasRect(*checkBox, rect);
		checkBox->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			boolProperty(cx, options, "enabled", true));
		checkBox->setHidden(boolProperty(cx, options, "hidden", false));

		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &CheckBoxClass.protoClass, *CheckBoxClass.prototype));
		setNativePointer(object, new std::shared_ptr<Lotte::Gui::CheckBox>(checkBox));
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(checkBox.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		// `toggled` carries the widget as its first argument, which a script bound to one object
		// does not need; the projection keeps `onChange(checked)` honest.
		connectProjectedSignalToJS(cx, object, "onChange", checkBox->toggled,
			[](Lotte::Gui::AbstractButton*, bool checked) { return checked; });
		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addWidget(checkBox);
		}
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Finalizer of `GUI.CheckBox`: drops the shared widget.
void js_gui_check_box_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<std::shared_ptr<Lotte::Gui::CheckBox>>(gcx, obj);
}

/// @brief `checkBox.checked`.
bool js_check_box_get_checked(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), checkBoxFromThis(args)->isChecked());
		return true;
	}, cx, argc, vp);
}

/// @brief `checkBox.checked = value`: the same path a click takes, so `onChange` fires.
bool js_check_box_set_checked(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		checkBoxFromThis(args)->setChecked(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `checkBox.text`.
bool js_check_box_get_text(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const std::string& text = checkBoxFromThis(args)->captionText();
		args.rval().setString(JS_NewStringCopyN(cx, text.data(), text.size()));
		return true;
	}, cx, argc, vp);
}

/// @brief `checkBox.text = value`.
bool js_check_box_set_text(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (args.get(0).isString()) {
			checkBoxFromThis(args)->setCaptionText(JsToNativeString(cx, args.get(0).toString()));
		}
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `checkBox.enabled`.
bool js_check_box_get_enabled(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(),
			checkBoxFromThis(args)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
		return true;
	}, cx, argc, vp);
}

/// @brief `checkBox.enabled = value`.
bool js_check_box_set_enabled(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		checkBoxFromThis(args)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `checkBox.hidden`.
bool js_check_box_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), checkBoxFromThis(args)->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `checkBox.hidden = value`.
bool js_check_box_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		checkBoxFromThis(args)->setHidden(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `checkBox.remove()`: takes the widget off the screen.
bool js_check_box_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.CheckBox.remove: graphics is not available");
		}
		host->gui->removeWidget(checkBoxFromThis(args).get());
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace

void RegisterGuiCheckBoxClass(JSContext* cx, const JS::HandleObject& global,
							  Sandbox::ScriptHost& host)
{
	gHost = &host;

	std::memset(&CheckBoxClass.protoClass, 0, sizeof(JSClass));
	std::memset(&CheckBoxClass.ops, 0, sizeof(JSClassOps));
	CheckBoxClass.name = "CheckBox";
	CheckBoxClass.nargs = 1;
	CheckBoxClass.constructor = js_gui_check_box_constructor;
	CheckBoxClass.ops.construct = js_gui_check_box_constructor;
	CheckBoxClass.ops.finalize = js_gui_check_box_finalizer;
	CheckBoxClass.protoClass.cOps = &CheckBoxClass.ops;
	CheckBoxClass.protoClass.name = "CheckBox";
	// Foreground finalization: the finalizer releases a shared widget whose signal owns a
	// JavaScript root.
	CheckBoxClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	CheckBoxClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &CheckBoxClass.protoClass));
	CheckBoxClass.ps.push_back(JS_PSGS("checked", js_check_box_get_checked,
		js_check_box_set_checked, JSPROP_ENUMERATE));
	CheckBoxClass.ps.push_back(JS_PSGS("text", js_check_box_get_text, js_check_box_set_text,
		JSPROP_ENUMERATE));
	CheckBoxClass.ps.push_back(JS_PSGS("enabled", js_check_box_get_enabled,
		js_check_box_set_enabled, JSPROP_ENUMERATE));
	CheckBoxClass.ps.push_back(JS_PSGS("hidden", js_check_box_get_hidden,
		js_check_box_set_hidden, JSPROP_ENUMERATE));
	CheckBoxClass.ps.push_back(JS_PS_END);
	CheckBoxClass.static_ps.push_back(JS_PS_END);
	CheckBoxClass.fs.push_back(JS_FN("remove", js_check_box_remove, 0, 0));
	CheckBoxClass.fs.push_back(JS_FS_END);
	CheckBoxClass.static_fs.push_back(JS_FS_END);
	CheckBoxClass.registerToJS(cx, global, *CheckBoxClass.prototype);
}

} // namespace JS
