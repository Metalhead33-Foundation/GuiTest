#ifndef SANDBOX_JS_GUI_MODELS_HPP
#define SANDBOX_JS_GUI_MODELS_HPP
/**
 * @file JsGuiModels.hpp
 * @brief `GUI.ItemModel`, `GUI.ListModel`, `GUI.TableModel` and `GUI.ListBox`.
 *
 * The three model classes are the "abstract class implemented by a script" case: each
 * derives from a Lotte model base and forwards every virtual call to the JavaScript
 * object the constructor received. `ListBox` is the first consumer: it takes a model,
 * so a script can drive a native list without mirroring it into a `StringItemModel`.
 */
#include <JS/JsCompat.hpp>
#include <JS/JsCompat.hpp>

namespace Sandbox { struct ScriptHost; }

namespace JS {

/**
 * @brief Registers the three model constructors on the `GUI` module object.
 * @param cx Context to define the classes in.
 * @param global The `GUI` module object.
 * @param host Host the list box (and the model's script object) belongs to.
 */
void RegisterGuiModelClasses(JSContext* cx, const JS::HandleObject& global,
							 Sandbox::ScriptHost& host);

/**
 * @brief Registers `GUI.ListBox`.
 * @param cx Context to define the class in.
 * @param global The `GUI` module object.
 * @param host Host the scene and the theme come from.
 */
void RegisterGuiListBoxClass(JSContext* cx, const JS::HandleObject& global,
							 Sandbox::ScriptHost& host);

} // namespace JS

#endif // SANDBOX_JS_GUI_MODELS_HPP
