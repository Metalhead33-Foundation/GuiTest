#include "JsGuiMenuBar.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace JS {

namespace {

/// @brief The host the registered functions talk to; see `JsSystem.cpp`.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief The `GUI.MenuBar` wrapper class.
ClassCreator MenuBarClass;

/// @brief The native half of one wrapper object.
struct MenuBarHolder {
	/// @brief The bar; its menus live inside it.
	std::shared_ptr<Lotte::Gui::MenuBar> bar;
};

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

/// @brief A menu built from one `items` array, plus the command table that indexes it.
struct BuiltMenu {
	/// @brief The menu itself.
	std::shared_ptr<Lotte::Gui::Menu> menu;
	/// @brief `commands[i]` is the identifier of item `i`; an empty string means "no command".
	std::shared_ptr<std::vector<std::string>> commands;
};

/// @brief Builds one menu (and its submenus) from a JavaScript `items` array.
BuiltMenu buildMenu(JSContext* cx, JS::HandleObject itemsObject,
					std::vector<BuiltMenu>& builtMenus)
{
	auto menu = std::make_shared<Lotte::Gui::Menu>();
	auto commands = std::make_shared<std::vector<std::string>>();
	std::vector<Lotte::Gui::MenuItem> items;

	bool isArray = false;
	uint32_t length = 0;
	if (JS::IsArrayObject(cx, itemsObject, &isArray) && isArray) {
		JS::GetArrayLength(cx, itemsObject, &length);
	}
	items.reserve(length);
	commands->resize(length);
	for (uint32_t index = 0; index < length; ++index) {
		JS::RootedValue entry(cx);
		JS_GetElement(cx, itemsObject, index, &entry);
		if (!entry.isObject()) {
			items.push_back(Lotte::Gui::MenuItem::makeSeparator());
			continue;
		}
		JS::RootedObject definition(cx, &entry.toObject());
		if (boolProperty(cx, definition, "separator", false)) {
			items.push_back(Lotte::Gui::MenuItem::makeSeparator());
			continue;
		}
		Lotte::Gui::MenuItem item;
		// `key` is accepted so a script can hand over a localization key instead of a resolved
		// string; the label wrapper uses the same two names, and `text` wins when both are set.
		item.text = stringProperty(cx, definition, "text",
			stringProperty(cx, definition, "key", std::string()));
		item.enabled = boolProperty(cx, definition, "enabled", true);
		JS::RootedValue nested(cx);
		if (JS_GetProperty(cx, definition, "items", &nested) && nested.isObject()) {
			JS::RootedObject nestedObject(cx, &nested.toObject());
			BuiltMenu submenu = buildMenu(cx, nestedObject, builtMenus);
			item.submenu = submenu.menu;
		}
		items.push_back(std::move(item));
		(*commands)[std::size_t(index)] = stringProperty(cx, definition, "command", std::string());
	}
	menu->setItems(std::move(items));
	BuiltMenu result { menu, commands };
	builtMenus.push_back(result);
	return result;
}

/// @brief The holder behind `this`, never null.
MenuBarHolder* holderFromThis(JS::CallArgs& args)
{
	MenuBarHolder* holder = getNativePointer<MenuBarHolder>(args.thisv().toObjectOrNull());
	if (holder == nullptr || !holder->bar) {
		throw std::runtime_error("GUI.MenuBar: the widget is not valid");
	}
	return holder;
}

/// @brief `new GUI.MenuBar(options)`.
bool js_gui_menu_bar_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.MenuBar: graphics is not available");
		}
		JS::RootedObject options(cx, JS_NewPlainObject(cx));
		if (argc >= 1 && args.get(0).isObject()) {
			options = &args.get(0).toObject();
		}

		auto bar = std::make_shared<Lotte::Gui::MenuBar>();
		Lotte::Gui::MenuBarStyle style;
		style.titleWidth = static_cast<float>(numberProperty(cx, options, "titleWidth", 0.0));
		style.barHeight = static_cast<float>(numberProperty(cx, options, "height", 30.0));
		bar->setMenuBarStyle(style);
		bar->setTextPainter(host->gui->textPainter());
		bar->setPopupHost(&host->gui->popups());
		if (host->theme != nullptr) {
			bar->setTheme(host->theme);
		}

		// Each menu is built as data and kept in `builtMenus`, so the command tables can be
		// connected to `onCommand` once the wrapper object exists.
		std::vector<BuiltMenu> builtMenus;
		JS::RootedValue menusValue(cx);
		bool isArray = false;
		if (JS_GetProperty(cx, options, "menus", &menusValue) && menusValue.isObject()) {
			JS::RootedObject menus(cx, &menusValue.toObject());
			if (JS::IsArrayObject(cx, menus, &isArray) && isArray) {
				uint32_t count = 0;
				JS::GetArrayLength(cx, menus, &count);
				for (uint32_t index = 0; index < count; ++index) {
					JS::RootedValue entry(cx);
					JS_GetElement(cx, menus, index, &entry);
					if (!entry.isObject()) {
						continue;
					}
					JS::RootedObject definition(cx, &entry.toObject());
					const std::string title = stringProperty(cx, definition, "title",
						stringProperty(cx, definition, "key", std::string()));
					JS::RootedValue items(cx);
					if (!JS_GetProperty(cx, definition, "items", &items) || !items.isObject()) {
						continue;
					}
					JS::RootedObject itemsObject(cx, &items.toObject());
					BuiltMenu built = buildMenu(cx, itemsObject, builtMenus);
					bar->addMenu(title, built.menu);
				}
			}
		}

		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 800.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", 30.0));
		host->gui->setCanvasRect(*bar, rect);
		bar->setHidden(boolProperty(cx, options, "hidden", false));

		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &MenuBarClass.protoClass, *MenuBarClass.prototype));
		auto* holder = new MenuBarHolder { bar };
		setNativePointer(object, holder);
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(bar.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		JS_DefineProperty(cx, object, "onCommand", JS::UndefinedHandleValue,
						  JSPROP_ENUMERATE | JSPROP_PERMANENT);

		// Every menu (submenus included) reports its row index; the projector turns it into the
		// command string the script wrote for that row.
		for (const BuiltMenu& built : builtMenus) {
			std::shared_ptr<std::vector<std::string>> commands = built.commands;
			connectProjectedSignalToJS(cx, object, "onCommand", built.menu->triggered,
				[commands](Lotte::Gui::Menu*, int index) -> std::string {
					if (index >= 0 && index < int(commands->size())) {
						return (*commands)[std::size_t(index)];
					}
					return std::string();
				});
		}

		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addWidget(bar);
		}
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Destroys the native half.
void js_gui_menu_bar_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<MenuBarHolder>(gcx, obj);
}

/// @brief `bar.open`: true while one of its menus is on screen.
bool js_gui_menu_bar_get_open(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), holderFromThis(args)->bar->openIndex() >= 0);
		return true;
	}, cx, argc, vp);
}

/// @brief `bar.index`: the open menu's index, or `-1`.
bool js_gui_menu_bar_get_index(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), holderFromThis(args)->bar->openIndex());
		return true;
	}, cx, argc, vp);
}

/// @brief `bar.menuCount`.
bool js_gui_menu_bar_get_menu_count(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), int(holderFromThis(args)->bar->menuCount()));
		return true;
	}, cx, argc, vp);
}


/// @brief `bar.hidden`.
bool js_gui_menu_bar_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), holderFromThis(args)->bar->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `bar.hidden = value`: a hidden bar closes its menu first.
bool js_gui_menu_bar_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		MenuBarHolder* holder = getNativePointer<MenuBarHolder>(args.thisv().toObjectOrNull());
		if (holder == nullptr || !holder->bar) {
			throw std::runtime_error("GUI.MenuBar: the widget is not valid");
		}
		const bool hidden = args.get(0).toBoolean();
		if (hidden) {
			holder->bar->closeMenu();
		}
		holder->bar->setHidden(hidden);
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `bar.openMenu(index)`.
bool js_gui_menu_bar_open_menu(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		MenuBarHolder* holder = holderFromThis(args);
		holder->bar->openMenu(args.get(0).toInt32());
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

/// @brief `bar.closeMenu()`.
bool js_gui_menu_bar_close_menu(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		holderFromThis(args)->bar->closeMenu();
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

/// @brief `bar.remove()`: closes the open menu and takes the bar off the screen.
bool js_gui_menu_bar_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.MenuBar.remove: graphics is not available");
		}
		MenuBarHolder* holder = holderFromThis(args);
		holder->bar->closeMenu();
		host->gui->removeWidget(holder->bar.get());
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace

void RegisterGuiMenuBarClass(JSContext* cx, const JS::HandleObject& global,
							 Sandbox::ScriptHost& host)
{
	gHost = &host;

	std::memset(&MenuBarClass.protoClass, 0, sizeof(JSClass));
	std::memset(&MenuBarClass.ops, 0, sizeof(JSClassOps));
	MenuBarClass.name = "MenuBar";
	MenuBarClass.nargs = 1;
	MenuBarClass.constructor = js_gui_menu_bar_constructor;
	MenuBarClass.ops.construct = js_gui_menu_bar_constructor;
	MenuBarClass.ops.finalize = js_gui_menu_bar_finalizer;
	MenuBarClass.protoClass.cOps = &MenuBarClass.ops;
	MenuBarClass.protoClass.name = "MenuBar";
	// Foreground finalization: the finalizer releases a bar whose menus own JavaScript roots.
	MenuBarClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	MenuBarClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &MenuBarClass.protoClass));
	MenuBarClass.ps.push_back(JS_PSG("open", js_gui_menu_bar_get_open, JSPROP_ENUMERATE));
	MenuBarClass.ps.push_back(JS_PSG("index", js_gui_menu_bar_get_index, JSPROP_ENUMERATE));
	MenuBarClass.ps.push_back(JS_PSG("menuCount", js_gui_menu_bar_get_menu_count,
		JSPROP_ENUMERATE));
	MenuBarClass.ps.push_back(JS_PSGS("hidden", js_gui_menu_bar_get_hidden,
		js_gui_menu_bar_set_hidden, JSPROP_ENUMERATE));
	MenuBarClass.ps.push_back(JS_PS_END);
	MenuBarClass.static_ps.push_back(JS_PS_END);
	MenuBarClass.fs.push_back(JS_FN("openMenu", js_gui_menu_bar_open_menu, 1, 0));
	MenuBarClass.fs.push_back(JS_FN("closeMenu", js_gui_menu_bar_close_menu, 0, 0));
	MenuBarClass.fs.push_back(JS_FN("remove", js_gui_menu_bar_remove, 0, 0));
	MenuBarClass.fs.push_back(JS_FS_END);
	MenuBarClass.static_fs.push_back(JS_FS_END);
	MenuBarClass.registerToJS(cx, global, *MenuBarClass.prototype);
}

} // namespace JS
