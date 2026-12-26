#ifndef JSGUICOMBOBOX_HPP
#define JSGUICOMBOBOX_HPP
/**
 * @file JsGuiComboBox.hpp
 * @brief Declares `GUI.ComboBox`: a header button with a drop-down list of choices.
 *
 * The list is a `ScrollArea` of `Button`s inside the combo's own rectangle, so the wrapper's
 * `height` is the height the control occupies **while the list is open**. That is the one piece of
 * geometry a script has to know, and the constructor derives it from the row count when it is not
 * given, so `new GUI.ComboBox({ items })` is already usable.
 */
#include <Scripting/QuickJS/JsUtil.hpp>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.ComboBox` on a module object.
 * @param cx Context that owns every object created here.
 * @param global Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiComboBoxClass(JSContext* cx, const JS::HandleObject& global, Sandbox::ScriptHost& host);

}

#endif // JSGUICOMBOBOX_HPP
