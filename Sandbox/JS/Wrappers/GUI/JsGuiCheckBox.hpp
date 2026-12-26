#ifndef JSGUICHECKBOX_HPP
#define JSGUICHECKBOX_HPP
/**
 * @file JsGuiCheckBox.hpp
 * @brief Declares `GUI.CheckBox`: a boolean control with a caption.
 *
 * The wrapper is the whole point of the check box being a Lotte control rather than a script
 * class: the widget owns the tick, the hover state and the press/release rule, and the script
 * only names the rectangle, the caption and what to do when the value changes.
 */
#include <Scripting/QuickJS/JsUtil.hpp>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.CheckBox` on a module object.
 * @param cx Context that owns every object created here.
 * @param global Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiCheckBoxClass(JSContext* cx, const JS::HandleObject& global, Sandbox::ScriptHost& host);

}

#endif // JSGUICHECKBOX_HPP
