#ifndef JSGUIWRAPPERS_HPP
#define JSGUIWRAPPERS_HPP
/**
 * @file JsGuiWrappers.hpp
 * @brief Declares `GUI.Button`: buttons the script creates and clicks.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.Button` on a raw QuickJS `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the module talks to; must outlive the context.
 */
void RegisterGuiClasses(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUIWRAPPERS_HPP
