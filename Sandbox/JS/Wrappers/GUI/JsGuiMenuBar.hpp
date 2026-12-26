#ifndef JSGUIMENUBAR_HPP
#define JSGUIMENUBAR_HPP
/**
 * @file JsGuiMenuBar.hpp
 * @brief Declares `GUI.MenuBar`: a bar of titles, each opening a pop-up menu with submenus.
 *
 * The script describes the whole tree as data:
 *
 * ```js
 * const bar = new GUI.MenuBar({
 *     x: 0, y: 0, width: 800, height: 32, titleWidth: 140,
 *     menus: [{ title: 'Game', items: [
 *         { text: 'Settings', command: 'settings' },
 *         { separator: true },
 *         { text: 'Exit', command: 'quit' }
 *     ]}]
 * });
 * bar.onCommand = command => { ... };
 * ```
 *
 * An item with an `items` array is a submenu; an item with `separator: true` is a line. The
 * `command` never reaches the library - it is a sandbox-side identifier, and the wrapper forwards
 * the menu's `(Menu*, index)` signal to `onCommand(command)` through a table it keeps per menu.
 * That is why the library stays free of application vocabulary and the script stays free of
 * indices that would shift the moment an entry is inserted.
 */
#include <Scripting/QuickJS/JsUtil.hpp>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.MenuBar` on a module object.
 * @param cx Context that owns every object created here.
 * @param global Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiMenuBarClass(JSContext* cx, const JS::HandleObject& global, Sandbox::ScriptHost& host);

}

#endif // JSGUIMENUBAR_HPP