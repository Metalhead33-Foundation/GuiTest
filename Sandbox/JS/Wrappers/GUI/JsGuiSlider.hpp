#ifndef JSGUISLIDER_HPP
#define JSGUISLIDER_HPP
/**
 * @file JsGuiSlider.hpp
 * @brief Declares `GUI.Slider`: a continuous or stop-snapped range control.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Adds the `Slider` class to an existing raw QuickJS `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiSliderClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUISLIDER_HPP
