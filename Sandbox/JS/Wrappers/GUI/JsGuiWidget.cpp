#include "JsGuiWidget.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Log.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <Scripting/QuickJS/JsDelegate.hpp>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace JS {

namespace {

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gWidgetClassId = 0;

class JsCompositeWidget final : public Lotte::Gui::Widget
{
public:
	JsCompositeWidget(JSContext* cx, JSValueConst options)
		: impl(cx, options)
	{
		setFlag(true, Lotte::Gui::WidgetStateFlag::Enabled);
		refreshChildren(cx);
	}

	void releaseDelegate() noexcept
	{
		impl.release();
	}

	void refreshChildren(JSContext* cx)
	{
		for (Lotte::Gui::Widget* previous : childWidgets) {
			if (previous != nullptr && previous->parent() == this) {
				previous->setParent(nullptr);
			}
		}
		childWidgets.clear();
		if (!impl.alive()) {
			return;
		}
		JSValue value = JS_UNDEFINED;
		if (!impl.get("children", &value) || !JS_IsObject(value)
			|| Mh::Scripting::Qjs::qjsIsArray(cx, value) <= 0) {
			JS_FreeValue(cx, value);
			return;
		}
		JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
		std::uint32_t length = 0;
		if (!JS_IsException(lenVal) && JS_ToUint32(cx, &length, lenVal) >= 0) {
			for (std::uint32_t i = 0; i < length; ++i) {
				JSValue elem = JS_GetPropertyUint32(cx, value, i);
				if (JS_IsException(elem)) {
					(void)JS_GetException(cx);
					continue;
				}
				if (Lotte::Gui::Widget* direct = Sandbox::JsGui::widgetFromJsValue(cx, elem)) {
					direct->setParent(this);
					childWidgets.push_back(direct);
				}
				JS_FreeValue(cx, elem);
			}
		} else {
			(void)JS_GetException(cx);
		}
		JS_FreeValue(cx, lenVal);
		JS_FreeValue(cx, value);
	}

	void setChildren(JSContext* cx, JSValueConst value)
	{
		if (!impl.alive()) {
			return;
		}
		impl.set("children", JS_DupValue(cx, value));
		refreshChildren(cx);
		if (gHost != nullptr && gHost->gui != nullptr) {
			gHost->gui->refreshWidgetServices(*this);
		}
	}

	JSValue childrenValue(JSContext* cx)
	{
		JSValue val = JS_UNDEFINED;
		if (!impl.alive() || !impl.get("children", &val)) {
			JS_FreeValue(cx, val);
			return JS_UNDEFINED;
		}
		return val;
	}

	bool removeChild(JSContext* cx, JSValueConst child)
	{
		if (!impl.alive() || !JS_IsObject(child)) {
			return false;
		}
		JSValue current = JS_UNDEFINED;
		if (!impl.get("children", &current) || !JS_IsObject(current)
			|| Mh::Scripting::Qjs::qjsIsArray(cx, current) <= 0) {
			JS_FreeValue(cx, current);
			return false;
		}
		JSValue lenVal = JS_GetPropertyStr(cx, current, "length");
		std::uint32_t length = 0;
		if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
			(void)JS_GetException(cx);
			JS_FreeValue(cx, lenVal);
			JS_FreeValue(cx, current);
			return false;
		}
		JS_FreeValue(cx, lenVal);

		JSValue kept = JS_NewArray(cx);
		if (JS_IsException(kept)) {
			JS_FreeValue(cx, current);
			return false;
		}
		std::uint32_t keptIndex = 0;
		bool removed = false;
		void* targetPtr = JS_VALUE_GET_PTR(child);
		for (std::uint32_t i = 0; i < length; ++i) {
			JSValue elem = JS_GetPropertyUint32(cx, current, i);
			if (JS_IsException(elem)) {
				(void)JS_GetException(cx);
				continue;
			}
			if (JS_IsObject(elem) && JS_VALUE_GET_PTR(elem) == targetPtr) {
				removed = true;
				JS_FreeValue(cx, elem);
				continue;
			}
			JS_SetPropertyUint32(cx, kept, keptIndex++, elem);
		}
		JS_FreeValue(cx, current);
		if (removed) {
			setChildren(cx, kept);
		}
		JS_FreeValue(cx, kept);
		return removed;
	}

	void setClickHandler(JSContext* cx, JSValueConst value)
	{
		if (impl.alive()) {
			impl.set("onClick", JS_DupValue(cx, value));
		}
	}

	JSValue clickHandler(JSContext* cx)
	{
		JSValue val = JS_UNDEFINED;
		if (!impl.alive() || !impl.get("onClick", &val)) {
			JS_FreeValue(cx, val);
			return JS_UNDEFINED;
		}
		return val;
	}

	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override
	{
		const glm::fvec2 position = topLeft() + offset;
		for (auto it = childWidgets.rbegin(); it != childWidgets.rend(); ++it) {
			Lotte::Gui::Widget* child = *it;
			if (child == nullptr || child->hidden() || !child->contains(position)) {
				continue;
			}
			child->onClick(position - child->topLeft(), button, state, clicks);
			return true;
		}
		if (!impl.alive()) {
			return false;
		}
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[5] = {
				JS_NewFloat64(cx, double(offset.x)),
				JS_NewFloat64(cx, double(offset.y)),
				JS_NewFloat64(cx, double(button)),
				JS_NewFloat64(cx, double(state)),
				JS_NewFloat64(cx, double(clicks))
			};
			JSValue result = JS_UNDEFINED;
			const bool called = impl.call("onClick", 5, argv, &result);
			for (JSValueConst v : argv) {
				JS_FreeValue(cx, v);
			}
			if (!called) {
				return false;
			}
			const bool ok = JS_ToBool(cx, result) > 0;
			JS_FreeValue(cx, result);
			return ok;
		} catch (const std::exception& error) {
			Sandbox::log("GUI.Widget: onClick failed: %s", error.what());
			return false;
		}
	}

	void render(Lotte::Gui::GuiRenderer& renderer) override { (void)renderer; }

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
	Delegate impl;
	std::vector<Lotte::Gui::Widget*> childWidgets;
};

using WidgetHolder = Mh::Scripting::Qjs::NativeHolder<
	JsCompositeWidget, Mh::Scripting::Qjs::NativeOwnership::Shared>;

JsCompositeWidget* widgetFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<WidgetHolder>(cx, gWidgetClassId, thisVal)->raw();
}

JSValue js_widget_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Widget: graphics is not available");
		}
		JSValue ownedOptions = JS_UNDEFINED;
		JSValueConst options = JS_UNDEFINED;
		if (argc >= 1 && JS_IsObject(argv[0])) {
			options = argv[0];
		} else {
			ownedOptions = JS_NewObjectProto(cx, JS_NULL);
			if (JS_IsException(ownedOptions)) {
				return JS_EXCEPTION;
			}
			options = ownedOptions;
		}
		auto widget = std::make_shared<JsCompositeWidget>(cx, options);
		if (!JS_IsUndefined(ownedOptions)) {
			JS_FreeValue(cx, ownedOptions);
		}
		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(0.0f, 0.0f));
		host->gui->setCanvasRect(*widget, rect);
		widget->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));
		widget->setTabStop(Sandbox::JsGui::optBool(cx, options, "tabStop", false));

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gWidgetClassId);
		if (JS_IsException(obj)) {
			widget->releaseDelegate();
			return JS_EXCEPTION;
		}
		auto* holder = new WidgetHolder(cx, widget);
		holder->connections().add(Mh::Scripting::AnyScopedConnection(
			[widget]() { widget->releaseDelegate(); }));
		JS_SetOpaque(obj, holder);
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addWidget(widget);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_widget_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<WidgetHolder>(cx, gWidgetClassId, thisVal);
}

JSValue js_widget_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<WidgetHolder>(cx, gWidgetClassId, thisVal);
}

JSValue js_widget_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, widgetFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_widget_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		widgetFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_widget_get_children(JSContext* cx, JSValueConst thisVal)
{
	try {
		return widgetFromThis(cx, thisVal)->childrenValue(cx);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_widget_set_children(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		widgetFromThis(cx, thisVal)->setChildren(cx, val);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_widget_remove_child(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		bool removed = false;
		if (argc >= 1 && JS_IsObject(argv[0])) {
			removed = widgetFromThis(cx, thisVal)->removeChild(cx, argv[0]);
		}
		return JS_NewBool(cx, removed);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_widget_get_on_click(JSContext* cx, JSValueConst thisVal)
{
	try {
		return widgetFromThis(cx, thisVal)->clickHandler(cx);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_widget_set_on_click(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		widgetFromThis(cx, thisVal)->setClickHandler(cx, val);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_widget_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		if (gHost != nullptr && gHost->gui != nullptr) {
			gHost->gui->removeWidget(widgetFromThis(cx, thisVal));
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiWidgetClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_widget_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_widget_dispose),
		JS_CGETSET_DEF("hidden", js_widget_get_hidden, js_widget_set_hidden),
		JS_CGETSET_DEF("children", js_widget_get_children, js_widget_set_children),
		JS_CGETSET_DEF("onClick", js_widget_get_on_click, js_widget_set_on_click),
		JS_CFUNC_DEF("remove", 0, js_widget_remove),
		JS_CFUNC_DEF("removeChild", 1, js_widget_remove_child),
	};
	Sandbox::JsGui::registerDirectClass<WidgetHolder>(
		cx, moduleObj, gWidgetClassId, "Widget", js_widget_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
