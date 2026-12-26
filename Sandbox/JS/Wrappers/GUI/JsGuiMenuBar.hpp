#ifndef JSGUIMENUBAR_HPP
#define JSGUIMENUBAR_HPP
/**
 * @file JsGuiMenuBar.hpp
 * @brief Declares `GUI.MenuBar`: a bar of titles, each opening a pop-up menu with submenus.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.MenuBar` on a raw QuickJS `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiMenuBarClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUIMENUBAR_HPP
