#include "JsGuiComboBox.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace JS {

namespace {

/// @brief The host the registered functions talk to; see `JsSystem.cpp`.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief The `GUI.ComboBox` wrapper class.
ClassCreator ComboBoxClass;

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

/// @brief Reads an array-of-strings property as a vector; a missing or odd value is empty.
std::vector<std::string> itemsProperty(JSContext* cx, JS::HandleObject object, const char* name)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || !value.isObject()) {
		return {};
	}
	return ReturnValueWrapper<std::vector<std::string>>::fromValue(cx, value);
}

/// @brief The combo box behind `this`, never null.
std::shared_ptr<Lotte::Gui::ComboBox> comboBoxFromThis(JS::CallArgs& args)
{
	auto holder = getNativePointer<std::shared_ptr<Lotte::Gui::ComboBox>>(
		args.thisv().toObjectOrNull());
	if (!holder || !*holder) {
		throw std::runtime_error("GUI.ComboBox: the widget is not valid");
	}
	return *holder;
}

/// @brief `new GUI.ComboBox(options)`.
bool js_gui_combo_box_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.ComboBox: graphics is not available");
		}
		JS::RootedObject options(cx, JS_NewPlainObject(cx));
		if (argc >= 1 && args.get(0).isObject()) {
			options = &args.get(0).toObject();
		}
		std::vector<std::string> items = itemsProperty(cx, options, "items");
		const int selected = static_cast<int>(numberProperty(cx, options, "selected", -1));
		auto comboBox = std::make_shared<Lotte::Gui::ComboBox>(std::move(items), selected);
		// The captions are drawn through the scene's painter, exactly like a label's; the theme
		// dresses the header and the rows.
		comboBox->setTextPainter(host->gui->textPainter());
		// The drop-down is a separate surface: it hangs below the header, over whatever it covers.
		comboBox->setPopupHost(&host->gui->popups());
		if (host->theme != nullptr) {
			comboBox->setTheme(host->theme);
		}
		const Lotte::Gui::ComboBoxStyle& style = comboBox->comboBoxStyle();
		// The list is a popup now, so the control's own height is just its header: the drop-down is as
		// long as its items need and hangs outside the rectangle instead of stretching it.
		const double defaultHeight = double(style.headerHeight);
		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 220.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", defaultHeight));
		host->gui->setCanvasRect(*comboBox, rect);
		comboBox->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			boolProperty(cx, options, "enabled", true));
		comboBox->setHidden(boolProperty(cx, options, "hidden", false));

		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &ComboBoxClass.protoClass, *ComboBoxClass.prototype));
		setNativePointer(object, new std::shared_ptr<Lotte::Gui::ComboBox>(comboBox));
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(comboBox.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		// The widget pointer is a C++ slot's business; a script bound to this object wants the
		// index, and reads the caption back through `combo.text`.
		connectProjectedSignalToJS(cx, object, "onChange", comboBox->currentChanged,
			[](Lotte::Gui::ComboBox*, int index) { return index; });
		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addWidget(comboBox);
		}
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Finalizer of `GUI.ComboBox`: drops the shared widget.
void js_gui_combo_box_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<std::shared_ptr<Lotte::Gui::ComboBox>>(gcx, obj);
}

/// @brief `combo.index`.
bool js_combo_box_get_index(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), comboBoxFromThis(args)->currentIndex());
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.index = value`.
bool js_combo_box_set_index(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		comboBoxFromThis(args)->setCurrentIndex(static_cast<int>(args.get(0).toNumber()));
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.text`: the selected caption, or an empty string.
bool js_combo_box_get_text(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const std::string& text = comboBoxFromThis(args)->currentText();
		args.rval().setString(JS_NewStringCopyN(cx, text.data(), text.size()));
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.items`: a copy of the item list, so a script can render its own readout.
bool js_combo_box_get_items(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		ReturnValueWrapper<std::vector<std::string>>::setReturnValue(cx, args.rval(),
			comboBoxFromThis(args)->items());
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.open`: true while the list is shown.
bool js_combo_box_get_open(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), comboBoxFromThis(args)->isOpen());
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.enabled`.
bool js_combo_box_get_enabled(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(),
			comboBoxFromThis(args)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.enabled = value`.
bool js_combo_box_set_enabled(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		comboBoxFromThis(args)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.hidden`.
bool js_combo_box_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), comboBoxFromThis(args)->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.hidden = value`.
bool js_combo_box_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		comboBoxFromThis(args)->setHidden(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `combo.remove()`: takes the widget off the screen.
bool js_combo_box_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.ComboBox.remove: graphics is not available");
		}
		host->gui->removeWidget(comboBoxFromThis(args).get());
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace

void RegisterGuiComboBoxClass(JSContext* cx, const JS::HandleObject& global,
							  Sandbox::ScriptHost& host)
{
	gHost = &host;

	std::memset(&ComboBoxClass.protoClass, 0, sizeof(JSClass));
	std::memset(&ComboBoxClass.ops, 0, sizeof(JSClassOps));
	ComboBoxClass.name = "ComboBox";
	ComboBoxClass.nargs = 1;
	ComboBoxClass.constructor = js_gui_combo_box_constructor;
	ComboBoxClass.ops.construct = js_gui_combo_box_constructor;
	ComboBoxClass.ops.finalize = js_gui_combo_box_finalizer;
	ComboBoxClass.protoClass.cOps = &ComboBoxClass.ops;
	ComboBoxClass.protoClass.name = "ComboBox";
	// Foreground finalization: the finalizer releases a shared widget whose signal owns a
	// JavaScript root.
	ComboBoxClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	ComboBoxClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &ComboBoxClass.protoClass));
	ComboBoxClass.ps.push_back(JS_PSGS("index", js_combo_box_get_index,
		js_combo_box_set_index, JSPROP_ENUMERATE));
	ComboBoxClass.ps.push_back(JS_PSG("text", js_combo_box_get_text, JSPROP_ENUMERATE));
	ComboBoxClass.ps.push_back(JS_PSG("items", js_combo_box_get_items, JSPROP_ENUMERATE));
	ComboBoxClass.ps.push_back(JS_PSG("open", js_combo_box_get_open, JSPROP_ENUMERATE));
	ComboBoxClass.ps.push_back(JS_PSGS("enabled", js_combo_box_get_enabled,
		js_combo_box_set_enabled, JSPROP_ENUMERATE));
	ComboBoxClass.ps.push_back(JS_PSGS("hidden", js_combo_box_get_hidden,
		js_combo_box_set_hidden, JSPROP_ENUMERATE));
	ComboBoxClass.ps.push_back(JS_PS_END);
	ComboBoxClass.static_ps.push_back(JS_PS_END);
	ComboBoxClass.fs.push_back(JS_FN("remove", js_combo_box_remove, 0, 0));
	ComboBoxClass.fs.push_back(JS_FS_END);
	ComboBoxClass.static_fs.push_back(JS_FS_END);
	ComboBoxClass.registerToJS(cx, global, *ComboBoxClass.prototype);
}

} // namespace JS
