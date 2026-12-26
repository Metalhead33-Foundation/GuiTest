#ifndef JSGUICOMBOBOX_HPP
#define JSGUICOMBOBOX_HPP
/**
 * @file JsGuiComboBox.hpp
 * @brief Declares `GUI.ComboBox`: a header button with a drop-down list of choices.
 *
 * The list is a popup surface hanging below the header button, so the control's default height is
 * just its header height.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.ComboBox` on a raw QuickJS module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiComboBoxClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUICOMBOBOX_HPP
