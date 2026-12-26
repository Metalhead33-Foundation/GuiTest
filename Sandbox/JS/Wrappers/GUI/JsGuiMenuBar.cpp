#include "JsGuiMenuBar.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace JS {

namespace {

using MenuBarHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::MenuBar, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gMenuBarClassId = 0;

struct BuiltMenu {
	std::shared_ptr<Lotte::Gui::Menu> menu;
	std::shared_ptr<std::vector<std::string>> commands;
};

BuiltMenu buildMenu(JSContext* cx, JSValueConst itemsObj, std::vector<BuiltMenu>& builtMenus)
{
	auto menu = std::make_shared<Lotte::Gui::Menu>();
	auto commands = std::make_shared<std::vector<std::string>>();
	std::vector<Lotte::Gui::MenuItem> items;

	std::uint32_t length = 0;
	if (JS_IsObject(itemsObj) && Mh::Scripting::Qjs::qjsIsArray(cx, itemsObj) > 0) {
		JSValue lenVal = JS_GetPropertyStr(cx, itemsObj, "length");
		if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
			(void)JS_GetException(cx);
			length = 0;
		}
		JS_FreeValue(cx, lenVal);
	}
	items.reserve(length);
	commands->resize(length);
	for (std::uint32_t i = 0; i < length; ++i) {
		JSValue entry = JS_GetPropertyUint32(cx, itemsObj, i);
		if (JS_IsException(entry)) {
			(void)JS_GetException(cx);
			items.push_back(Lotte::Gui::MenuItem::makeSeparator());
			continue;
		}
		if (!JS_IsObject(entry)) {
			JS_FreeValue(cx, entry);
			items.push_back(Lotte::Gui::MenuItem::makeSeparator());
			continue;
		}
		if (Sandbox::JsGui::optBool(cx, entry, "separator", false)) {
			JS_FreeValue(cx, entry);
			items.push_back(Lotte::Gui::MenuItem::makeSeparator());
			continue;
		}
		Lotte::Gui::MenuItem item;
		const std::string keyFallback = Sandbox::JsGui::optString(cx, entry, "key");
		item.text = Sandbox::JsGui::optString(cx, entry, "text", keyFallback);
		item.enabled = Sandbox::JsGui::optBool(cx, entry, "enabled", true);
		JSValue nested = JS_GetPropertyStr(cx, entry, "items");
		if (!JS_IsException(nested) && JS_IsObject(nested)) {
			BuiltMenu submenu = buildMenu(cx, nested, builtMenus);
			item.submenu = submenu.menu;
		} else if (JS_IsException(nested)) {
			(void)JS_GetException(cx);
		}
		JS_FreeValue(cx, nested);
		items.push_back(std::move(item));
		(*commands)[std::size_t(i)] = Sandbox::JsGui::optString(cx, entry, "command");
		JS_FreeValue(cx, entry);
	}
	menu->setItems(std::move(items));
	BuiltMenu result { menu, commands };
	builtMenus.push_back(result);
	return result;
}

Lotte::Gui::MenuBar* menuBarFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<MenuBarHolder>(cx, gMenuBarClassId, thisVal)->raw();
}

JSValue js_menu_bar_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.MenuBar: graphics is not available");
		}
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;

		auto bar = std::make_shared<Lotte::Gui::MenuBar>();
		Lotte::Gui::MenuBarStyle style;
		style.titleWidth = static_cast<float>(Sandbox::JsGui::optNumber(cx, options, "titleWidth", 0.0));
		style.barHeight = static_cast<float>(Sandbox::JsGui::optNumber(cx, options, "height", 30.0));
		bar->setMenuBarStyle(style);
		bar->setTextPainter(host->gui->textPainter());
		bar->setPopupHost(&host->gui->popups());
		if (host->theme != nullptr) {
			bar->setTheme(host->theme);
		}

		std::vector<BuiltMenu> builtMenus;
		if (JS_IsObject(options)) {
			JSValue menusVal = JS_GetPropertyStr(cx, options, "menus");
			if (!JS_IsException(menusVal) && JS_IsObject(menusVal)
				&& Mh::Scripting::Qjs::qjsIsArray(cx, menusVal) > 0) {
				JSValue lenVal = JS_GetPropertyStr(cx, menusVal, "length");
				std::uint32_t count = 0;
				if (!JS_IsException(lenVal) && JS_ToUint32(cx, &count, lenVal) >= 0) {
					for (std::uint32_t i = 0; i < count; ++i) {
						JSValue entry = JS_GetPropertyUint32(cx, menusVal, i);
						if (JS_IsException(entry)) {
							(void)JS_GetException(cx);
							continue;
						}
						if (!JS_IsObject(entry)) {
							JS_FreeValue(cx, entry);
							continue;
						}
						const std::string keyFallback = Sandbox::JsGui::optString(cx, entry, "key");
						const std::string title = Sandbox::JsGui::optString(cx, entry, "title", keyFallback);
						JSValue items = JS_GetPropertyStr(cx, entry, "items");
						if (!JS_IsException(items) && JS_IsObject(items)) {
							BuiltMenu built = buildMenu(cx, items, builtMenus);
							bar->addMenu(title, built.menu);
						} else if (JS_IsException(items)) {
							(void)JS_GetException(cx);
						}
						JS_FreeValue(cx, items);
						JS_FreeValue(cx, entry);
					}
				} else {
					(void)JS_GetException(cx);
				}
				JS_FreeValue(cx, lenVal);
			} else if (JS_IsException(menusVal)) {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, menusVal);
		}

		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(800.0f, 30.0f));
		host->gui->setCanvasRect(*bar, rect);
		bar->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gMenuBarClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		auto* holder = new MenuBarHolder(cx, bar);
		JS_SetOpaque(obj, holder);
		JS_DefinePropertyValueStr(cx, obj, "onCommand", JS_UNDEFINED,
								  JS_PROP_ENUMERABLE | JS_PROP_WRITABLE);
		for (const BuiltMenu& built : builtMenus) {
			std::shared_ptr<std::vector<std::string>> commands = built.commands;
			Mh::Scripting::Qjs::connectProjectedQjsSignal(
				cx, obj, "onCommand", built.menu->triggered,
				[commands](Lotte::Gui::Menu*, int index) -> std::string {
					if (index >= 0 && index < int(commands->size())) {
						return (*commands)[std::size_t(index)];
					}
					return {};
				}, *holder);
		}
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addWidget(bar);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_menu_bar_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<MenuBarHolder>(cx, gMenuBarClassId, thisVal);
}

JSValue js_menu_bar_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<MenuBarHolder>(cx, gMenuBarClassId, thisVal);
}

JSValue js_menu_bar_get_open(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, menuBarFromThis(cx, thisVal)->openIndex() >= 0);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_menu_bar_get_index(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewInt32(cx, menuBarFromThis(cx, thisVal)->openIndex());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_menu_bar_get_menu_count(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewInt32(cx, int(menuBarFromThis(cx, thisVal)->menuCount()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_menu_bar_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, menuBarFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_menu_bar_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		auto* bar = menuBarFromThis(cx, thisVal);
		if (b != 0) {
			bar->closeMenu();
		}
		bar->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_menu_bar_open_menu(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		std::int32_t idx = 0;
		if (argc >= 1 && JS_ToInt32(cx, &idx, argv[0]) < 0) {
			return JS_EXCEPTION;
		}
		menuBarFromThis(cx, thisVal)->openMenu(idx);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_menu_bar_close_menu(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		menuBarFromThis(cx, thisVal)->closeMenu();
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_menu_bar_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.MenuBar.remove: graphics is not available");
		}
		auto* bar = menuBarFromThis(cx, thisVal);
		bar->closeMenu();
		host->gui->removeWidget(bar);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiMenuBarClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_menu_bar_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_menu_bar_dispose),
		JS_CGETSET_DEF("open", js_menu_bar_get_open, nullptr),
		JS_CGETSET_DEF("index", js_menu_bar_get_index, nullptr),
		JS_CGETSET_DEF("menuCount", js_menu_bar_get_menu_count, nullptr),
		JS_CGETSET_DEF("hidden", js_menu_bar_get_hidden, js_menu_bar_set_hidden),
		JS_CFUNC_DEF("openMenu", 1, js_menu_bar_open_menu),
		JS_CFUNC_DEF("closeMenu", 0, js_menu_bar_close_menu),
		JS_CFUNC_DEF("remove", 0, js_menu_bar_remove),
	};
	Sandbox::JsGui::registerDirectClass<MenuBarHolder>(
		cx, moduleObj, gMenuBarClassId, "MenuBar", js_menu_bar_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
