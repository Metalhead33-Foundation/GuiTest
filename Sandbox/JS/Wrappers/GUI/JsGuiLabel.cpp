#include "JsGuiLabel.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Text/LteMarkupColour.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace JS {

namespace {

struct LabelHandle {
	std::shared_ptr<Sandbox::ScriptLabel> label;
	std::string key;
};

using LabelHolder = Mh::Scripting::Qjs::NativeHolder<
	LabelHandle, Mh::Scripting::Qjs::NativeOwnership::Unique>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gLabelClassId = 0;

LabelHandle* labelFromThis(JSContext* cx, JSValueConst thisVal)
{
	auto* handle = Mh::Scripting::Qjs::requireHolder<LabelHolder>(cx, gLabelClassId, thisVal)->raw();
	if (!handle->label) {
		throw std::runtime_error("GUI.Label: the label is not valid");
	}
	return handle;
}

std::string resolveText(Sandbox::ScriptHost& host, const std::optional<std::string>& literal,
						const std::optional<std::string>& key)
{
	if (key.has_value() && host.localization != nullptr) {
		return std::string(host.localization->text(*key));
	}
	if (literal.has_value()) {
		return *literal;
	}
	if (key.has_value()) {
		return *key;
	}
	return {};
}

Lotte::Text::TextAttributes resolveAttributes(JSContext* cx, JSValueConst options,
											  Sandbox::ScriptHost& host)
{
	Lotte::Text::TextAttributes attributes;
	if (host.theme != nullptr) {
		attributes = host.theme->textStyle(Lotte::Gui::ThemeTextRole::Label, 0u);
		if (const std::optional<std::string> elementName =
				Sandbox::JsGui::optOptionalString(cx, options, "element")) {
			Lotte::Gui::ThemeElement element = Lotte::Gui::ThemeElement::Count;
			if (Lotte::Gui::parseThemeElement(*elementName, element)) {
				if (const auto elementStyle = host.theme->elementTextStyle(element, 0u)) {
					attributes = *elementStyle;
				}
			}
		} else if (const std::optional<std::string> roleName =
					   Sandbox::JsGui::optOptionalString(cx, options, "role")) {
			Lotte::Gui::ThemeTextRole role = Lotte::Gui::ThemeTextRole::Count;
			if (Lotte::Gui::parseThemeTextRole(*roleName, role)) {
				attributes = host.theme->textStyle(role, 0u);
			}
		}
	}
	if (JS_IsObject(options)) {
		JSValue styleValue = JS_GetPropertyStr(cx, options, "style");
		if (!JS_IsException(styleValue) && JS_IsObject(styleValue)) {
			if (const std::optional<std::string> face =
					Sandbox::JsGui::optOptionalString(cx, styleValue, "face")) {
				attributes.familyName = *face;
			}
			attributes.size = static_cast<float>(
				Sandbox::JsGui::optNumber(cx, styleValue, "size", attributes.size));
			attributes.weight = static_cast<Lotte::Text::FontWeight>(static_cast<unsigned>(
				Sandbox::JsGui::optNumber(cx, styleValue, "weight",
										  static_cast<double>(static_cast<unsigned>(attributes.weight)))));
			attributes.italic = Sandbox::JsGui::optBool(cx, styleValue, "italic", attributes.italic);
			attributes.underline =
				Sandbox::JsGui::optBool(cx, styleValue, "underline", attributes.underline);
			if (const std::optional<std::string> colour =
					Sandbox::JsGui::optOptionalString(cx, styleValue, "colour")) {
				Lotte::Text::Colour parsed = attributes.colour;
				if (Lotte::Text::parseMarkupColour(*colour, parsed)) {
					attributes.colour = parsed;
				}
			}
		} else if (JS_IsException(styleValue)) {
			(void)JS_GetException(cx);
		}
		JS_FreeValue(cx, styleValue);
	}
	return attributes;
}

Sandbox::LabelAlign readAlign(JSContext* cx, JSValueConst options)
{
	const std::optional<std::string> name = Sandbox::JsGui::optOptionalString(cx, options, "align");
	if (!name.has_value() || *name == "centre" || *name == "center") {
		return Sandbox::LabelAlign::Centre;
	}
	if (*name == "left") {
		return Sandbox::LabelAlign::Left;
	}
	if (*name == "right") {
		return Sandbox::LabelAlign::Right;
	}
	throw std::runtime_error("GUI.Label: unknown align '" + *name + "'");
}

JSValue js_label_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Label: graphics is not available");
		}
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;
		const std::optional<std::string> literal = Sandbox::JsGui::optOptionalString(cx, options, "text");
		const std::optional<std::string> key = Sandbox::JsGui::optOptionalString(cx, options, "key");
		auto label = std::make_shared<Sandbox::ScriptLabel>(
			resolveText(*host, literal, key), resolveAttributes(cx, options, *host));
		label->setAlign(readAlign(cx, options));
		label->setScale(static_cast<float>(Sandbox::JsGui::optNumber(cx, options, "scale", 1.0)));
		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(240.0f, 32.0f));
		host->gui->setCanvasRect(*label, rect);
		label->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gLabelClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		auto handle = std::make_unique<LabelHandle>(LabelHandle{ label, key.value_or(std::string()) });
		JS_SetOpaque(obj, new LabelHolder(cx, std::move(handle)));
		host->gui->addLabel(label);
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<LabelHolder>(cx, gLabelClassId, thisVal);
}

JSValue js_label_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<LabelHolder>(cx, gLabelClassId, thisVal);
}

JSValue js_label_get_text(JSContext* cx, JSValueConst thisVal)
{
	try {
		const std::string& text = labelFromThis(cx, thisVal)->label->text();
		return JS_NewStringLen(cx, text.data(), text.size());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_set_text(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		LabelHandle* handle = labelFromThis(cx, thisVal);
		handle->key.clear();
		handle->label->setText(Sandbox::JsGui::valueToUtf8(cx, val));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_get_key(JSContext* cx, JSValueConst thisVal)
{
	try {
		const std::string& key = labelFromThis(cx, thisVal)->key;
		return JS_NewStringLen(cx, key.data(), key.size());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_set_key(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		LabelHandle* handle = labelFromThis(cx, thisVal);
		handle->key = Sandbox::JsGui::valueToUtf8(cx, val);
		const Sandbox::ScriptHost* host = gHost;
		handle->label->setText(host != nullptr && host->localization != nullptr
			? std::string(host->localization->text(handle->key))
			: handle->key);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, labelFromThis(cx, thisVal)->label->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		labelFromThis(cx, thisVal)->label->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_set_box(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		auto label = labelFromThis(cx, thisVal)->label;
		if (gHost == nullptr || gHost->gui == nullptr) {
			throw std::runtime_error("GUI.Label.box: graphics is not available");
		}
		double coords[4] = { 0.0, 0.0, 0.0, 0.0 };
		for (int i = 0; i < 4 && i < argc; ++i) {
			if (JS_ToFloat64(cx, &coords[i], argv[i]) < 0) return JS_EXCEPTION;
		}
		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(coords[0]);
		rect.origin.y = static_cast<float>(coords[1]);
		rect.size.x = static_cast<float>(coords[2]);
		rect.size.y = static_cast<float>(coords[3]);
		gHost->gui->setCanvasRect(*label, rect);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_set_role(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Label.setRole: graphics is not available");
		}
		if (argc < 1 || !JS_IsString(argv[0])) {
			throw std::runtime_error("GUI.Label.setRole: expected a role name");
		}
		const std::string name = Sandbox::JsGui::valueToUtf8(cx, argv[0]);
		Lotte::Gui::ThemeTextRole role = Lotte::Gui::ThemeTextRole::Count;
		if (!Lotte::Gui::parseThemeTextRole(name, role)) {
			throw std::runtime_error("GUI.Label.setRole: unknown role '" + name + "'");
		}
		Sandbox::ScriptLabel* label = labelFromThis(cx, thisVal)->label.get();
		if (host->theme != nullptr) {
			label->setAttributes(host->theme->textStyle(role, 0u));
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_label_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.Label.remove: graphics is not available");
		}
		host->gui->removeLabel(labelFromThis(cx, thisVal)->label.get());
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiLabelClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_label_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_label_dispose),
		JS_CGETSET_DEF("text", js_label_get_text, js_label_set_text),
		JS_CGETSET_DEF("key", js_label_get_key, js_label_set_key),
		JS_CGETSET_DEF("hidden", js_label_get_hidden, js_label_set_hidden),
		JS_CFUNC_DEF("box", 4, js_label_set_box),
		JS_CFUNC_DEF("setRole", 1, js_label_set_role),
		JS_CFUNC_DEF("remove", 0, js_label_remove),
	};
	Sandbox::JsGui::registerDirectClass<LabelHolder>(
		cx, moduleObj, gLabelClassId, "Label", js_label_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])));
}

} // namespace JS
