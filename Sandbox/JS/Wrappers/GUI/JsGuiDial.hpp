#ifndef JSGUIDIAL_HPP
#define JSGUIDIAL_HPP
/**
 * @file JsGuiDial.hpp
 * @brief Declares `GUI.Dial`: a rotary range control exposed to scripts.
 *
 * The wrapper is the JavaScript surface of `Lotte::Gui::Dial`; the angle mapping, snapping,
 * stops and theme lookup all stay in Lotte. `GUI.Slider` and `GUI.Dial` send their values through
 * the same `RangeValue`, so a script can switch between a track and a knob without learning a
 * second range model.
 */
#include <Scripting/QuickJS/JsUtil.hpp>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Adds the `Dial` class to an existing `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param global Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiDialClass(JSContext* cx, const JS::HandleObject& global, Sandbox::ScriptHost& host);

}

#endif // JSGUIDIAL_HPP
