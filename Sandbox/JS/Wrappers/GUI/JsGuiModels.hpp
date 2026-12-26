#ifndef SANDBOX_JS_GUI_MODELS_HPP
#define SANDBOX_JS_GUI_MODELS_HPP
/**
 * @file JsGuiModels.hpp
 * @brief `GUI.ItemModel`, `GUI.ListModel`, `GUI.TableModel` and `GUI.ListBox`.
 */
#include <quickjs.h>

namespace Sandbox {
struct ScriptHost;
}

namespace JS {

/**
 * @brief Registers the three model constructors and role/flag enums on `GUI`.
 * @param cx Context to define the classes in.
 * @param moduleObj The `GUI` module object.
 * @param host Host the list box (and the model's script object) belongs to.
 */
void RegisterGuiModelClasses(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

/**
 * @brief Registers `GUI.ListBox` on `GUI`.
 * @param cx Context to define the class in.
 * @param moduleObj The `GUI` module object.
 * @param host Host the scene and the theme come from.
 */
void RegisterGuiListBoxClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // SANDBOX_JS_GUI_MODELS_HPP
