#ifndef JSGUISPLITTER_HPP
#define JSGUISPLITTER_HPP
/**
 * @file JsGuiSplitter.hpp
 * @brief Declares `GUI.Splitter`: a draggable divider between two labelled panes.
 */
#include <quickjs.h>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Registers `GUI.Splitter` on a raw QuickJS `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param moduleObj Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiSplitterClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host);

} // namespace JS

#endif // JSGUISPLITTER_HPP
