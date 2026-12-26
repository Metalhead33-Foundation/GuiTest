#ifndef JSGUILABEL_HPP
#define JSGUILABEL_HPP
/**
 * @file JsGuiLabel.hpp
 * @brief Declares `GUI.Label`: a text block the script creates and updates.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Adds the `Label` class to an existing raw QuickJS `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiLabelClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUILABEL_HPP
