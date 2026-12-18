#include "JsGuiSplitter.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace JS {

namespace {

/// @brief The host the registered functions talk to; see `JsSystem.cpp`.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief The `GUI.Splitter` wrapper class.
ClassCreator SplitterClass;

/// @brief The native half of one wrapper object.
struct SplitterHolder {
	/// @brief The splitter; its two label panes live inside it.
	std::shared_ptr<Lotte::Gui::Splitter> splitter;
};

/// @brief Reads a numeric property, falling back when it is missing or not a number.
double numberProperty(JSContext* cx, JS::HandleObject object, const char* name, double fallback)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || !value.isNumber()) {
		return fallback;
	}
	return value.toNumber();
}

/// @brief Reads a boolean property, falling back when it is missing.
bool boolProperty(JSContext* cx, JS::HandleObject object, const char* name, bool fallback)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || value.isUndefined()) {
		return fallback;
	}
	return value.toBoolean();
}

/// @brief Reads a string property, falling back when it is missing or not a string.
std::string stringProperty(JSContext* cx, JS::HandleObject object, const char* name,
						   const std::string& fallback)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || !value.isString()) {
		return fallback;
	}
	return JsToNativeString(cx, value.toString());
}

/// @brief The alignment a pane caption asks for; centre is the default.
Lotte::Gui::LabelAlign alignProperty(JSContext* cx, JS::HandleObject object)
{
	const std::string align = stringProperty(cx, object, "align", "centre");
	if (align == "left") {
		return Lotte::Gui::LabelAlign::Left;
	}
	if (align == "right") {
		return Lotte::Gui::LabelAlign::Right;
	}
	return Lotte::Gui::LabelAlign::Centre;
}

/// @brief Builds one pane label from `{text | key, align?}`.
std::shared_ptr<Lotte::Gui::Label> makePane(JSContext* cx, JS::HandleObject definition)
{
	Sandbox::ScriptHost* host = gHost;
	auto label = std::make_shared<Lotte::Gui::Label>();
	label->setContent(Lotte::Gui::LabelContent::Text);
	label->setText(stringProperty(cx, definition, "text",
		stringProperty(cx, definition, "key", std::string())));
	label->setAlign(alignProperty(cx, definition));
	label->setPainter(host->gui->textPainter());
	label->setTextMeasurer(host->gui->textMeasurer());
	if (host->theme != nullptr) {
		const auto enabled = static_cast<Lotte::Gui::WidgetState>(
			Lotte::Gui::WidgetStateFlag::Enabled);
		if (const std::optional<Lotte::Text::TextAttributes> style =
				host->theme->textStyle(Lotte::Gui::ThemeTextRole::Label, enabled)) {
			label->setAttributes(*style);
		}
	}
	return label;
}

/// @brief The holder behind `this`, never null.
SplitterHolder* holderFromThis(JS::CallArgs& args)
{
	SplitterHolder* holder = getNativePointer<SplitterHolder>(args.thisv().toObjectOrNull());
	if (holder == nullptr || !holder->splitter) {
		throw std::runtime_error("GUI.Splitter: the widget is not valid");
	}
	return holder;
}

/// @brief `new GUI.Splitter(options)`.
bool js_gui_splitter_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Splitter: graphics is not available");
		}
		JS::RootedObject options(cx, JS_NewPlainObject(cx));
		if (argc >= 1 && args.get(0).isObject()) {
			options = &args.get(0).toObject();
		}

		auto splitter = std::make_shared<Lotte::Gui::Splitter>();
		Lotte::Gui::SplitterStyle style;
		style.dividerThickness = static_cast<float>(
			numberProperty(cx, options, "thickness", style.dividerThickness));
		style.minSize = static_cast<float>(numberProperty(cx, options, "minSize", style.minSize));
		style.minExtra = static_cast<float>(
			numberProperty(cx, options, "minExtra", style.minExtra));
		splitter->setSplitterStyle(style);
		splitter->setOrientation(
			stringProperty(cx, options, "orientation", "vertical") == "horizontal"
				? Lotte::Gui::SplitOrientation::Horizontal
				: Lotte::Gui::SplitOrientation::Vertical);
		splitter->setTabStop(boolProperty(cx, options, "tabStop", true));
		if (host->theme != nullptr) {
			splitter->setTheme(host->theme);
		}

		JS::RootedValue firstValue(cx);
		JS::RootedValue secondValue(cx);
		std::shared_ptr<Lotte::Gui::Label> first;
		std::shared_ptr<Lotte::Gui::Label> second;
		if (JS_GetProperty(cx, options, "first", &firstValue) && firstValue.isObject()) {
			JS::RootedObject definition(cx, &firstValue.toObject());
			first = makePane(cx, definition);
		}
		if (JS_GetProperty(cx, options, "second", &secondValue) && secondValue.isObject()) {
			JS::RootedObject definition(cx, &secondValue.toObject());
			second = makePane(cx, definition);
		}
		splitter->setPanes(first, second);

		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 400.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", 200.0));
		host->gui->setCanvasRect(*splitter, rect);
		splitter->setHidden(boolProperty(cx, options, "hidden", false));
		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addWidget(splitter);
		}

		// The ratio is applied after the placement: the movable span is a property of the final
		// rectangle, and a style or pane call made before it must not count as the first layout.
		JS::RootedValue ratioValue(cx);
		if (JS_GetProperty(cx, options, "ratio", &ratioValue) && ratioValue.isNumber()) {
			splitter->setSplitRatio(static_cast<float>(ratioValue.toNumber()));
		} else {
			JS::RootedValue positionValue(cx);
			if (JS_GetProperty(cx, options, "position", &positionValue)
				&& positionValue.isNumber()) {
				splitter->setSplitPosition(static_cast<float>(positionValue.toNumber()));
			}
		}

		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &SplitterClass.protoClass, *SplitterClass.prototype));
		auto* holder = new SplitterHolder { splitter };
		setNativePointer(object, holder);
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(splitter.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Destroys the native half.
void js_gui_splitter_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<SplitterHolder>(gcx, obj);
}

/// @brief `splitter.ratio`: the divider position as a fraction of the movable span.
bool js_gui_splitter_get_ratio(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), holderFromThis(args)->splitter->splitRatio());
		return true;
	}, cx, argc, vp);
}

/// @brief `splitter.ratio = value`.
bool js_gui_splitter_set_ratio(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		holderFromThis(args)->splitter->setSplitRatio(args.get(0).toNumber());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `splitter.position`: the divider's pixel position from the start edge.
bool js_gui_splitter_get_position(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), holderFromThis(args)->splitter->splitPosition());
		return true;
	}, cx, argc, vp);
}

/// @brief `splitter.position = value`: pixels, clamped by the splitter.
bool js_gui_splitter_set_position(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		holderFromThis(args)->splitter->setSplitPosition(args.get(0).toNumber());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}


/// @brief `splitter.hidden`.
bool js_gui_splitter_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		setReturnValue(cx, args.rval(), holderFromThis(args)->splitter->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `splitter.hidden = value`.
bool js_gui_splitter_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		holderFromThis(args)->splitter->setHidden(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `splitter.remove()`: takes the splitter and its panes off the screen.
bool js_gui_splitter_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext*, unsigned argc, JS::Value* vp) {
		(void)argc;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Splitter.remove: graphics is not available");
		}
		host->gui->removeWidget(holderFromThis(args)->splitter.get());
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace

void RegisterGuiSplitterClass(JSContext* cx, const JS::HandleObject& global,
							  Sandbox::ScriptHost& host)
{
	gHost = &host;

	std::memset(&SplitterClass.protoClass, 0, sizeof(JSClass));
	std::memset(&SplitterClass.ops, 0, sizeof(JSClassOps));
	SplitterClass.name = "Splitter";
	SplitterClass.nargs = 1;
	SplitterClass.constructor = js_gui_splitter_constructor;
	SplitterClass.ops.construct = js_gui_splitter_constructor;
	SplitterClass.ops.finalize = js_gui_splitter_finalizer;
	SplitterClass.protoClass.cOps = &SplitterClass.ops;
	SplitterClass.protoClass.name = "Splitter";
	SplitterClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	SplitterClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &SplitterClass.protoClass));
	SplitterClass.ps.push_back(JS_PSGS("ratio", js_gui_splitter_get_ratio,
		js_gui_splitter_set_ratio, JSPROP_ENUMERATE));
	SplitterClass.ps.push_back(JS_PSGS("position", js_gui_splitter_get_position,
		js_gui_splitter_set_position, JSPROP_ENUMERATE));
	SplitterClass.ps.push_back(JS_PSGS("hidden", js_gui_splitter_get_hidden,
		js_gui_splitter_set_hidden, JSPROP_ENUMERATE));
	SplitterClass.ps.push_back(JS_PS_END);
	SplitterClass.static_ps.push_back(JS_PS_END);
	SplitterClass.fs.push_back(JS_FN("remove", js_gui_splitter_remove, 0, 0));
	SplitterClass.fs.push_back(JS_FS_END);
	SplitterClass.static_fs.push_back(JS_FS_END);
	SplitterClass.registerToJS(cx, global, *SplitterClass.prototype);
}

} // namespace JS
