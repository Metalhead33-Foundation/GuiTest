#ifndef JSGUITEXTINPUT_HPP
#define JSGUITEXTINPUT_HPP
/**
 * @file JsGuiTextInput.hpp
 * @brief Declares `GUI.TextInput`: a `Lotte::Gui::TextInput` the script creates.
 *
 * This is the first script-visible *Lotte* control (as opposed to the sandbox's own
 * `ScriptButton`/`ScriptLabel`), and it is the one that proves the whole chain: the widget draws
 * its frame through `GuiRenderer`, its text and caret travel through the scene's
 * `TextPainter` into the existing label/text pass, and committed text and key events reach it
 * through `GuiScene::handleTextInput`/`handleKeyEvent`. The wrapper only translates options and
 * properties; nothing about the control lives in JavaScript except its placement and its text.
 *
 * @section js_gui_text_input_deferred Deferred
 *
 * Changing the text from a script is `text = "..."`; *reacting* to a user's edit needs a
 * per-frame poll (the sandbox has no frame callback) or an `onChange` bridge, which needs a
 * string-argument converter in `JsUtil`. Both are follow-ups; the field is usable without them.
 */
#include <Scripting/QuickJS/JsUtil.hpp>

namespace Sandbox {
class ScriptHost;
}

namespace JS {

/**
 * @brief Adds the `TextInput` class to an existing `GUI` module object.
 * @param cx Context that owns every object created here.
 * @param global Module object to define the class on.
 * @param host Engine services the class talks to; must outlive the context.
 */
void RegisterGuiTextInputClass(JSContext* cx, const JS::HandleObject& global, Sandbox::ScriptHost& host);

}

#endif // JSGUITEXTINPUT_HPP
