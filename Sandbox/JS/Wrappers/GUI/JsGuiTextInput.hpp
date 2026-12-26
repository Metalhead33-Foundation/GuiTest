#ifndef JSGUITEXTINPUT_HPP
#define JSGUITEXTINPUT_HPP
/**
 * @file JsGuiTextInput.hpp
 * @brief Declares `GUI.TextInput`: a `Lotte::Gui::TextInput` the script creates.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Adds the `TextInput` class to an existing raw QuickJS `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiTextInputClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUITEXTINPUT_HPP
