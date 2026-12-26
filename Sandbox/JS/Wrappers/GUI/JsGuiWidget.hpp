#ifndef SANDBOX_JS_GUI_WIDGET_HPP
#define SANDBOX_JS_GUI_WIDGET_HPP
/**
 * @file JsGuiWidget.hpp
 * @brief `GUI.Widget`: a composite widget whose children a script owns.
 */
#include <quickjs.h>

namespace Sandbox {
struct ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.Widget` on a raw QuickJS `GUI` module object.
 * @param cx Context to define the class in.
 * @param moduleObj The `GUI` module object.
 * @param host Host the scene is reached through.
 */
void RegisterGuiWidgetClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // SANDBOX_JS_GUI_WIDGET_HPP
