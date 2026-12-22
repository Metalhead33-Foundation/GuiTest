#ifndef SANDBOX_JS_GUI_WIDGET_HPP
#define SANDBOX_JS_GUI_WIDGET_HPP
/**
 * @file JsGuiWidget.hpp
 * @brief `GUI.Widget`: a composite widget whose children a script owns.
 *
 * The widget is the second half of the delegation idea. It is a real
 * @ref Lotte::Gui::Widget in the scene's render tree and hit-test path, but its children
 * are ordinary native widgets the script created with `attach: false`, and its click
 * handler is a JavaScript function. That is enough to build a control (a spin box,
 * a toolbar, a badge) out of existing controls without a C++ class per composition.
 */
#include <JS/JsCompat.hpp>
#include <JS/JsCompat.hpp>

namespace Sandbox { struct ScriptHost; }

namespace JS {

/**
 * @brief Registers `GUI.Widget`.
 * @param cx Context to define the class in.
 * @param global The `GUI` module object.
 * @param host Host the scene is reached through.
 */
void RegisterGuiWidgetClass(JSContext* cx, const JS::HandleObject& global,
							Sandbox::ScriptHost& host);

} // namespace JS

#endif // SANDBOX_JS_GUI_WIDGET_HPP
