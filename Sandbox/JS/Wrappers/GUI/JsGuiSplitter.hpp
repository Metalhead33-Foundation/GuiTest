#ifndef JSGUISPLITTER_HPP
#define JSGUISPLITTER_HPP
/**
 * @file JsGuiSplitter.hpp
 * @brief Declares `GUI.Splitter`: a draggable divider between two labelled panes.
 *
 * The native splitter accepts any two widgets. The script wrapper keeps the demo honest without a
 * cross-wrapper native-handle protocol: each pane is described by `{text | key, align?}` and the
 * wrapper creates a `Label` for it, so the divider, the clamp and the drag are the real control
 * while the panes are something the script can author.
 *
 * ```js
 * const splitter = new GUI.Splitter({
 *     x: 48, y: 554, width: 704, height: 36,
 *     orientation: 'vertical', ratio: 0.5, minSize: 120, minExtra: 120,
 *     first: { text: 'Left pane', align: 'centre' },
 *     second: { text: 'Right pane', align: 'centre' }
 * });
 * splitter.ratio = 0.25;   // read back the divider's position as a fraction
 * ```
 */
#include <Scripting/QuickJS/JsUtil.hpp>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.Splitter` on a module object.
 * @param cx Context that owns every object created here.
 * @param global Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiSplitterClass(JSContext* cx, const JS::HandleObject& global, Sandbox::ScriptHost& host);

}

#endif // JSGUISPLITTER_HPP