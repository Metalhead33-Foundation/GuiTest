#ifndef JSGUIDIAL_HPP
#define JSGUIDIAL_HPP
/**
 * @file JsGuiDial.hpp
 * @brief Declares `GUI.Dial`: a rotary range control exposed to scripts.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Adds the `Dial` class to an existing raw QuickJS `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiDialClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUIDIAL_HPP
