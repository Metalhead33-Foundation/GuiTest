#include "JsGuiWrappers.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <JS/Wrappers/System/JsSystem.hpp>
#include <Lotte/Text/LteMarkupColour.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

namespace JS {

namespace {

using ButtonHolder = Mh::Scripting::Qjs::NativeHolder<
	Sandbox::ScriptButton, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gButtonClassId = 0;

Sandbox::ScriptButton* buttonFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<ButtonHolder>(cx, gButtonClassId, thisVal)->raw();
}

Sandbox::CanvasRect canvasRectOf(Sandbox::ScriptButton* button)
{
	return gHost->gui->canvasRect(*button);
}

glm::fvec4 colourProperty(JSContext* cx, JSValueConst obj, const char* name, const glm::fvec4& fallback)
{
	const std::optional<std::string> text = Sandbox::JsGui::optOptionalString(cx, obj, name);
	if (!text.has_value()) {
		return fallback;
	}
	Lotte::Text::Colour colour = fallback;
	if (!Lotte::Text::parseMarkupColour(*text, colour)) {
		return fallback;
	}
	return colour;
}

bool readNumberArray(JSContext* cx, JSValueConst array, std::uint32_t count, double (&out)[4])
{
	if (!JS_IsObject(array) || Mh::Scripting::Qjs::qjsIsArray(cx, array) <= 0) {
		return false;
	}
	JSValue lenVal = JS_GetPropertyStr(cx, array, "length");
	std::uint32_t length = 0;
	if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
		JS_FreeValue(cx, lenVal);
		(void)JS_GetException(cx);
		return false;
	}
	JS_FreeValue(cx, lenVal);
	if (length < count) {
		return false;
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		JSValue elem = JS_GetPropertyUint32(cx, array, i);
		if (JS_IsException(elem) || !JS_IsNumber(elem) || JS_ToFloat64(cx, &out[i], elem) < 0) {
			JS_FreeValue(cx, elem);
			(void)JS_GetException(cx);
			return false;
		}
		JS_FreeValue(cx, elem);
	}
	return true;
}

Lotte::Gui::TextureCoordDuo makeQuad(const double (&numbers)[4])
{
	Lotte::Gui::TextureCoordDuo duo;
	duo.first = glm::fvec2(float(numbers[0]), float(numbers[1]));
	duo.second = glm::fvec2(float(numbers[2]), float(numbers[3]));
	return duo;
}

std::array<Lotte::Gui::TextureCoordDuo, Lotte::Gui::WidgetStateCount>
readAtlasTable(JSContext* cx, JSValueConst value)
{
	std::array<Lotte::Gui::TextureCoordDuo, Lotte::Gui::WidgetStateCount> table {};
	for (Lotte::Gui::TextureCoordDuo& entry : table) {
		entry.first = glm::fvec2(0.0f, 0.0f);
		entry.second = glm::fvec2(1.0f, 1.0f);
	}
	if (!JS_IsObject(value) || Mh::Scripting::Qjs::qjsIsArray(cx, value) <= 0) {
		return table;
	}
	JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
	std::uint32_t length = 0;
	if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
		JS_FreeValue(cx, lenVal);
		(void)JS_GetException(cx);
		return table;
	}
	JS_FreeValue(cx, lenVal);
	double numbers[4] = { 0.0, 0.0, 1.0, 1.0 };
	if (length == 4) {
		if (readNumberArray(cx, value, 4, numbers)) {
			std::fill(table.begin(), table.end(), makeQuad(numbers));
		}
		return table;
	}
	for (std::uint32_t i = 0; i < length && i < table.size(); ++i) {
		JSValue elem = JS_GetPropertyUint32(cx, value, i);
		if (JS_IsException(elem)) {
			(void)JS_GetException(cx);
			continue;
		}
		if (JS_IsObject(elem) && readNumberArray(cx, elem, 4, numbers)) {
			table[i] = makeQuad(numbers);
		}
		JS_FreeValue(cx, elem);
	}
	return table;
}

JSValue js_button_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Button: graphics is not available");
		}
		if (argc < 1 || !JS_IsObject(argv[0])) {
			throw std::runtime_error("GUI.Button: expected an options object");
		}
		const JSValueConst options = argv[0];

		Sandbox::ButtonStyle style;
		JSValue coloursVal = JS_GetPropertyStr(cx, options, "colours");
		if (!JS_IsException(coloursVal) && JS_IsObject(coloursVal)) {
			style.colours[0] = colourProperty(cx, coloursVal, "idle", style.colours[0]);
			style.colours[1] = colourProperty(cx, coloursVal, "hover", style.colours[1]);
			style.colours[2] = colourProperty(cx, coloursVal, "active", style.colours[2]);
			style.colours[3] = colourProperty(cx, coloursVal, "disabled", style.colours[3]);
		} else if (JS_IsException(coloursVal)) {
			(void)JS_GetException(cx);
		}
		JS_FreeValue(cx, coloursVal);

		Lotte::Gui::GuiTextureBinding binding {};
		JSValue textureVal = JS_GetPropertyStr(cx, options, "texture");
		if (!JS_IsException(textureVal) && JS_IsObject(textureVal)) {
			if (auto texture = textureFromJsValue(cx, textureVal)) {
				binding = texture->binding();
			}
		} else if (JS_IsException(textureVal)) {
			(void)JS_GetException(cx);
		}
		JS_FreeValue(cx, textureVal);

		JSValue uvVal = JS_GetPropertyStr(cx, options, "uv");
		if (!JS_IsException(uvVal)) {
			style.coordinates = readAtlasTable(cx, uvVal);
		} else {
			(void)JS_GetException(cx);
		}
		JS_FreeValue(cx, uvVal);

		auto button = std::make_shared<Sandbox::ScriptButton>(binding, style);
		Lotte::Gui::ThemeElement element = Lotte::Gui::ThemeElement::Button;
		if (const auto elementName = Sandbox::JsGui::optOptionalString(cx, options, "element");
			elementName.has_value()) {
			if (!Lotte::Gui::parseThemeElement(*elementName, element)) {
				throw std::runtime_error("GUI.Button: unknown theme element '" + *elementName + "'");
			}
		}
		glm::fvec2 defaultSize(128.0f, 48.0f);
		if (host->theme != nullptr) {
			const Lotte::Gui::ThemeMetrics metrics = host->theme->metrics(element);
			if (metrics.minimumSize.x > 0.0f) defaultSize.x = metrics.minimumSize.x;
			if (metrics.minimumSize.y > 0.0f) defaultSize.y = metrics.minimumSize.y;
			button->setThemeElement(host->theme, element);
		}
		const Sandbox::CanvasRect rect = Sandbox::JsGui::optCanvasRect(cx, options, defaultSize);
		host->gui->setCanvasRect(*button, rect);
		button->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(
			Sandbox::JsGui::optBool(cx, options, "enabled", true));
		button->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));
		if (const auto tooltip = Sandbox::JsGui::optOptionalString(cx, options, "tooltip");
			tooltip.has_value()) {
			button->setToolTip(*tooltip);
		}
		if (const auto tooltipTitle = Sandbox::JsGui::optOptionalString(cx, options, "tooltipTitle");
			tooltipTitle.has_value()) {
			button->setToolTipTitle(*tooltipTitle);
		}
		JSValue showAlwaysVal = JS_GetPropertyStr(cx, options, "showTooltipAlways");
		if (!JS_IsException(showAlwaysVal) && JS_IsBool(showAlwaysVal)) {
			button->setShowToolTipAlways(JS_ToBool(cx, showAlwaysVal) != 0);
		} else if (JS_IsException(showAlwaysVal)) {
			(void)JS_GetException(cx);
		}
		JS_FreeValue(cx, showAlwaysVal);
		if (const auto icon = Sandbox::JsGui::optOptionalString(cx, options, "tooltipIcon");
			icon.has_value()) {
			button->setToolTipIcon(
				*icon == "info" ? Lotte::Gui::ToolTipIcon::Info
				: *icon == "warning" ? Lotte::Gui::ToolTipIcon::Warning
				: *icon == "error" ? Lotte::Gui::ToolTipIcon::Error
				: Lotte::Gui::ToolTipIcon::NoIcon);
		}

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gButtonClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		auto* holder = new ButtonHolder(cx, button);
		JS_SetOpaque(obj, holder);
		JS_DefinePropertyValueStr(cx, obj, "onClick", JS_UNDEFINED,
								  JS_PROP_ENUMERABLE | JS_PROP_WRITABLE);
		Mh::Scripting::Qjs::connectQjsSignal(cx, obj, "onClick", button->activated, *holder);
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addButton(button);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<ButtonHolder>(cx, gButtonClassId, thisVal);
}

JSValue js_button_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<ButtonHolder>(cx, gButtonClassId, thisVal);
}

JSValue js_button_get_x(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(canvasRectOf(buttonFromThis(cx, thisVal)).origin.x));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_set_x(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		auto* button = buttonFromThis(cx, thisVal);
		Sandbox::CanvasRect rect = canvasRectOf(button);
		rect.origin.x = static_cast<float>(d);
		gHost->gui->setCanvasRect(*button, rect);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_get_y(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(canvasRectOf(buttonFromThis(cx, thisVal)).origin.y));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_set_y(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		auto* button = buttonFromThis(cx, thisVal);
		Sandbox::CanvasRect rect = canvasRectOf(button);
		rect.origin.y = static_cast<float>(d);
		gHost->gui->setCanvasRect(*button, rect);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_get_width(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(canvasRectOf(buttonFromThis(cx, thisVal)).size.x));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_set_width(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		auto* button = buttonFromThis(cx, thisVal);
		Sandbox::CanvasRect rect = canvasRectOf(button);
		rect.size.x = static_cast<float>(d);
		gHost->gui->setCanvasRect(*button, rect);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_get_height(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, double(canvasRectOf(buttonFromThis(cx, thisVal)).size.y));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_set_height(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
		auto* button = buttonFromThis(cx, thisVal);
		Sandbox::CanvasRect rect = canvasRectOf(button);
		rect.size.y = static_cast<float>(d);
		gHost->gui->setCanvasRect(*button, rect);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_get_enabled(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, buttonFromThis(cx, thisVal)->getFlag(Lotte::Gui::WidgetStateFlag::Enabled));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_set_enabled(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		buttonFromThis(cx, thisVal)->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, buttonFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		buttonFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_get_hovered(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, buttonFromThis(cx, thisVal)->getFlag(Lotte::Gui::WidgetStateFlag::InMouseFocus));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_get_pressed(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, buttonFromThis(cx, thisVal)->pressed());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_button_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Button.remove: graphics is not available");
		}
		host->gui->removeWidget(buttonFromThis(cx, thisVal));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiClasses(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_button_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_button_dispose),
		JS_CGETSET_DEF("x", js_button_get_x, js_button_set_x),
		JS_CGETSET_DEF("y", js_button_get_y, js_button_set_y),
		JS_CGETSET_DEF("width", js_button_get_width, js_button_set_width),
		JS_CGETSET_DEF("height", js_button_get_height, js_button_set_height),
		JS_CGETSET_DEF("enabled", js_button_get_enabled, js_button_set_enabled),
		JS_CGETSET_DEF("hidden", js_button_get_hidden, js_button_set_hidden),
		JS_CGETSET_DEF("hovered", js_button_get_hovered, nullptr),
		JS_CGETSET_DEF("pressed", js_button_get_pressed, nullptr),
		JS_CFUNC_DEF("remove", 0, js_button_remove),
	};
	Sandbox::JsGui::registerDirectClass<ButtonHolder>(
		cx, moduleObj, gButtonClassId, "Button", js_button_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
