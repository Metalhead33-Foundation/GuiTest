#ifndef JSGUILAYOUT_HPP
#define JSGUILAYOUT_HPP
/**
 * @file JsGuiLayout.hpp
 * @brief Declares `GUI.Layout`: the virtual canvas a script lays its GUI out on.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Adds the `Layout` class to an existing raw QuickJS `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiLayoutClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUILAYOUT_HPP
