#include "JsGuiWidget.hpp"
#include "GuiWidgetBridge.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <Log.hpp>
#include <Scripting/QuickJS/JsDelegate.hpp>
#include <Scripting/QuickJS/JsUtil.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Scripting/QuickJS/Compat/JsCompat.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace JS {

namespace {

/// @brief The host every wrapper in this translation unit talks to.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief A widget composed of native children and script callbacks.
class JsCompositeWidget final : public Lotte::Gui::Widget
{
public:
	/**
	 * @brief Reads the child list from the implementation object.
	 * @param cx Context the object belongs to.
	 * @param implementation The wrapper object (`this` in the script).
	 */
	JsCompositeWidget(JSContext* cx, JS::HandleObject implementation)
		: impl(cx, implementation)
	{
		// A widget starts with no state bits; a control's constructor sets `Enabled`. A composite
		// must too, or the focus router treats its whole subtree as disabled and refuses to focus
		// a child even though the child was returned by `focusTargetAt()`.
		setFlag(true, Lotte::Gui::WidgetStateFlag::Enabled);
		refreshChildren(cx);
	}

	/** @brief Re-reads `implementation.children`. */
	void refreshChildren(JSContext* cx)
	{
		for (Lotte::Gui::Widget* previous : childWidgets) {
			if (previous != nullptr && previous->parent() == this) {
				previous->setParent(nullptr);
			}
		}
		childWidgets.clear();
		JS::RootedObject target(cx);
		target.set(impl.object());
		JSAutoRealm realm(cx, target);
		JS::RootedValue value(cx);
		if (!JS_GetProperty(cx, target, "children", &value) || !value.isObject()) {
			return;
		}
		JS::RootedObject array(cx, &value.toObject());
		bool isArray = false;
		if (!JS::IsArrayObject(cx, array, &isArray) || !isArray) {
			return;
		}
		uint32_t length = 0;
		JS::GetArrayLength(cx, array, &length);
		for (uint32_t index = 0; index < length; ++index) {
			JS::RootedValue element(cx);
			JS_GetElement(cx, array, index, &element);
			if (!element.isObject()) continue;
			if (Lotte::Gui::Widget* direct = Sandbox::JsGui::widgetFromJsValue(cx, element.raw())) {
				direct->setParent(this);
				childWidgets.push_back(direct);
				continue;
			}
			JS::RootedObject child(cx, &element.toObject());
			JS::RootedValue marker(cx);
			if (!JS_GetProperty(cx, child, "__isWidget", &marker) ||
				!marker.isBoolean() || !marker.toBoolean()) {
				continue;
			}
			auto* widget = static_cast<Lotte::Gui::Widget*>(
				JS::GetMaybePtrFromReservedSlot<void>(child, 1));
			if (widget != nullptr) {
				widget->setParent(this);
				childWidgets.push_back(widget);
			}
		}
	}

	/** @brief Replaces the child array and refreshes the C++ view of it. */
	void setChildren(JSContext* cx, JS::HandleValue value)
	{
		JS::RootedObject target(cx);
		target.set(impl.object());
		JSAutoRealm realm(cx, target);
		JS_SetProperty(cx, target, "children", value);
		refreshChildren(cx);
		if (gHost != nullptr && gHost->gui != nullptr) {
			gHost->gui->refreshWidgetServices(*this);
		}
	}

	/** @brief Reads the script-visible child array. */
	bool childrenValue(JSContext* cx, JS::MutableHandleValue value)
	{
		JS::RootedObject target(cx);
		target.set(impl.object());
		JSAutoRealm realm(cx, target);
		return JS_GetProperty(cx, target, "children", value);
	}

	/** @brief Removes one child from the array; true when the array changed. */
	bool removeChild(JSContext* cx, JS::HandleObject child)
	{
		JS::RootedObject target(cx);
		target.set(impl.object());
		JSAutoRealm realm(cx, target);
		JS::RootedValue current(cx);
		if (!JS_GetProperty(cx, target, "children", &current) || !current.isObject()) {
			return false;
		}
		JS::RootedObject array(cx, &current.toObject());
		bool isArray = false;
		if (!JS::IsArrayObject(cx, array, &isArray) || !isArray) {
			return false;
		}
		uint32_t length = 0;
		JS::GetArrayLength(cx, array, &length);
		JS::RootedObject kept(cx, JS::NewArrayObject(cx, 0));
		uint32_t keptIndex = 0;
		bool removed = false;
		for (uint32_t index = 0; index < length; ++index) {
			JS::RootedValue element(cx);
			JS_GetElement(cx, array, index, &element);
			if (element.isObject() && &element.toObject() == child) {
				removed = true;
				continue;
			}
			JS_SetElement(cx, kept, keptIndex++, element);
		}
		if (removed) {
			JS::RootedValue next(cx, JS::ObjectValue(*kept));
			setChildren(cx, next);
		}
		return removed;
	}

	/** @brief The children, in yield order. */
	const std::vector<Lotte::Gui::Widget*>& children() const noexcept { return childWidgets; }

	/** @brief Stores the script's click handler on the rooted options object. */
	void setClickHandler(JSContext* cx, JS::HandleValue value)
	{
		JS::RootedObject target(cx);
		target.set(impl.object());
		JSAutoRealm realm(cx, target);
		JS_SetProperty(cx, target, "onClick", value);
	}

	/** @brief Reads the script's click handler into @p value. */
	bool clickHandler(JSContext* cx, JS::MutableHandleValue value)
	{
		JS::RootedObject target(cx);
		target.set(impl.object());
		JSAutoRealm realm(cx, target);
		return JS_GetProperty(cx, target, "onClick", value);
	}

	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override
	{
		// A composite is one click target for the scene, so it forwards to the child under
		// the pointer. Reverse order is the paint order: the topmost widget wins.
		const glm::fvec2 position = topLeft() + offset;
		for (auto it = childWidgets.rbegin(); it != childWidgets.rend(); ++it) {
			Lotte::Gui::Widget* child = *it;
			if (child == nullptr || child->hidden() || !child->contains(position)) {
				continue;
			}
			child->onClick(position - child->topLeft(), button, state, clicks);
			return true;
		}
		try {
			JSContext* cx = impl.context();
			JS::RootedObject target(cx);
		target.set(impl.object());
		JSAutoRealm realm(cx, target);
			JS::RootedValue result(cx);
			JS::Value argv[5] = {
				JS::NumberValue(offset.x), JS::NumberValue(offset.y),
				JS::NumberValue(double(button)), JS::NumberValue(double(state)),
				JS::NumberValue(double(clicks))
			};
			if (!impl.call("onClick", JS::HandleValueArray::fromMarkedLocation(5, argv), &result)) {
				return false;
			}
			return result.toBoolean();
		} catch (const std::exception& error) {
			Sandbox::log("GUI.Widget: onClick failed: %s", error.what());
			return false;
		}
	}

	/** @brief A composite draws nothing itself; the render list draws its children. */
	void render(Lotte::Gui::GuiRenderer& renderer) override { (void)renderer; }

	/** @brief Finds the deepest focusable child under a widget-local point. */
	Lotte::Gui::Widget* focusTargetAt(const glm::fvec2& offset) override
	{
		const glm::fvec2 position = topLeft() + offset;
		for (auto it = childWidgets.rbegin(); it != childWidgets.rend(); ++it) {
			Lotte::Gui::Widget* child = *it;
			if (child == nullptr || child->hidden() || !child->contains(position)) {
				continue;
			}
			if (Lotte::Gui::Widget* target = child->focusTargetAt(position - child->topLeft())) {
				return target;
			}
		}
		return selectable() ? this : nullptr;
	}

	/** @brief A composite has no animation of its own. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

	void iterateOverChildren(const ChildIterator& iterator) override
	{
		for (Lotte::Gui::Widget* child : childWidgets) {
			if (child != nullptr) iterator(*child);
		}
	}

	void iterateOverChildren(const ConstChildIterator& iterator) const override
	{
		for (const Lotte::Gui::Widget* child : childWidgets) {
			if (child != nullptr) iterator(*child);
		}
	}

private:
	/** @brief The rooted wrapper object; `children` and `onClick` live on it. */
	Delegate impl;
	/** @brief The native children, in yield order. */
	std::vector<Lotte::Gui::Widget*> childWidgets;
};

/// @brief The `GUI.Widget` class.
ClassCreator WidgetClass;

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

/// @brief The composite behind `this`, never null.
std::shared_ptr<JsCompositeWidget> widgetFromThis(JS::CallArgs& args)
{
	auto holder = getNativePointer<std::shared_ptr<JsCompositeWidget>>(
		args.thisv().toObjectOrNull());
	if (!holder || !*holder) {
		throw std::runtime_error("GUI.Widget: the widget is not valid");
	}
	return *holder;
}

/// @brief `new GUI.Widget(options)`.
bool js_gui_widget_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Widget: graphics is not available");
		}
		JS::RootedObject options(cx, JS_NewPlainObject(cx));
		if (argc >= 1 && args.get(0).isObject()) {
			options = &args.get(0).toObject();
		}
		// The options object is the implementation target, not the wrapper: the wrapper
		// owns the native widget, so rooting the wrapper from the widget would be a
		// reference cycle the collector cannot see. `children` and `onClick` stay on the
		// options object, which the widget roots for its lifetime.
		auto widget = std::make_shared<JsCompositeWidget>(cx, options);
		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &WidgetClass.protoClass, *WidgetClass.prototype));
		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 0.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", 0.0));
		host->gui->setCanvasRect(*widget, rect);
		widget->setHidden(boolProperty(cx, options, "hidden", false));
		widget->setTabStop(boolProperty(cx, options, "tabStop", false));
		setNativePointer(object, new std::shared_ptr<JsCompositeWidget>(widget));
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(widget.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addWidget(widget);
		}
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Finalizer of `GUI.Widget`: drops the composite.
void js_gui_widget_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<std::shared_ptr<JsCompositeWidget>>(gcx, obj);
}

/// @brief `widget.hidden`.
bool js_gui_widget_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)cx;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		args.rval().setBoolean(widgetFromThis(args)->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `widget.hidden = value`.
bool js_gui_widget_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)cx;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		widgetFromThis(args)->setHidden(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `widget.children`.
bool js_gui_widget_get_children(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (!widgetFromThis(args)->childrenValue(cx, args.rval())) {
			args.rval().setUndefined();
		}
		return true;
	}, cx, argc, vp);
}

/// @brief `widget.children = [...]`.
bool js_gui_widget_set_children(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		widgetFromThis(args)->setChildren(cx, args.get(0));
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `widget.removeChild(child)`.
bool js_gui_widget_remove_child(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		bool removed = false;
		if (args.get(0).isObject()) {
			JS::RootedObject child(cx, &args.get(0).toObject());
			removed = widgetFromThis(args)->removeChild(cx, child);
		}
		args.rval().setBoolean(removed);
		return true;
	}, cx, argc, vp);
}

/// @brief `widget.onClick`.
bool js_gui_widget_get_on_click(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (!widgetFromThis(args)->clickHandler(cx, args.rval())) {
			args.rval().setUndefined();
		}
		return true;
	}, cx, argc, vp);
}

/// @brief `widget.onClick = value`.
bool js_gui_widget_set_on_click(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		widgetFromThis(args)->setClickHandler(cx, args.get(0));
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `widget.remove()`.
bool js_gui_widget_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)cx;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (gHost != nullptr && gHost->gui != nullptr) {
			gHost->gui->removeWidget(widgetFromThis(args).get());
		}
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace

void RegisterGuiWidgetClass(JSContext* cx, const JS::HandleObject& global,
							Sandbox::ScriptHost& host)
{
	gHost = &host;
	std::memset(&WidgetClass.protoClass, 0, sizeof(JSClass));
	std::memset(&WidgetClass.ops, 0, sizeof(JSClassOps));
	WidgetClass.name = "Widget";
	WidgetClass.nargs = 1;
	WidgetClass.constructor = js_gui_widget_constructor;
	WidgetClass.ops.construct = js_gui_widget_constructor;
	WidgetClass.ops.finalize = js_gui_widget_finalizer;
	WidgetClass.protoClass.cOps = &WidgetClass.ops;
	WidgetClass.protoClass.name = "Widget";
	WidgetClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	WidgetClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &WidgetClass.protoClass));
	WidgetClass.ps.push_back(JS_PSGS("hidden", js_gui_widget_get_hidden,
		js_gui_widget_set_hidden, JSPROP_ENUMERATE));
	WidgetClass.ps.push_back(JS_PSGS("children", js_gui_widget_get_children,
		js_gui_widget_set_children, JSPROP_ENUMERATE));
	WidgetClass.ps.push_back(JS_PSGS("onClick", js_gui_widget_get_on_click,
		js_gui_widget_set_on_click, JSPROP_ENUMERATE));
	WidgetClass.ps.push_back(JS_PS_END);
	WidgetClass.static_ps.push_back(JS_PS_END);
	WidgetClass.fs.push_back(JS_FN("remove", js_gui_widget_remove, 0, 0));
	WidgetClass.fs.push_back(JS_FN("removeChild", js_gui_widget_remove_child, 1, 0));
	WidgetClass.fs.push_back(JS_FS_END);
	WidgetClass.static_fs.push_back(JS_FS_END);
	WidgetClass.registerToJS(cx, global, *WidgetClass.prototype);
}

} // namespace JS

