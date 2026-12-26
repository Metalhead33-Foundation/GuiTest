#include "JsSystem.hpp"
#include <GuiScene.hpp>
#include <JS/Wrappers/GUI/GuiWidgetBridge.hpp>
#include <JS/Wrappers/Io/IoHost.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace JS {

namespace {

using TextureHolder = Mh::Scripting::Qjs::NativeHolder<
	Sandbox::ScriptTexture, Mh::Scripting::Qjs::NativeOwnership::Shared>;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gTextureClassId = 0;

Sandbox::ScriptTexture* textureFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<TextureHolder>(cx, gTextureClassId, thisVal)->raw();
}

/// @brief Formats a linear colour as `#RRGGBBAA`, the shape the GUI wrappers accept.
std::string colourToHex(const glm::fvec4& colour)
{
	const auto byte = [](float value) {
		const float clamped = glm::clamp(value, 0.0f, 1.0f);
		return static_cast<unsigned>(clamped * 255.0f + 0.5f);
	};
	char text[10] = {};
	std::snprintf(text, sizeof(text), "#%02x%02x%02x%02x", byte(colour.r), byte(colour.g),
				  byte(colour.b), byte(colour.a));
	return text;
}

/// @brief Publishes text attributes as a plain JavaScript object.
void defineTextStyle(JSContext* cx, JSValue target, const Lotte::Text::TextAttributes& attributes)
{
	const std::string colour = colourToHex(attributes.colour);
	JS_SetPropertyStr(cx, target, "face",
		JS_NewStringLen(cx, attributes.familyName.data(), attributes.familyName.size()));
	JS_SetPropertyStr(cx, target, "colour",
		JS_NewStringLen(cx, colour.data(), colour.size()));
	JS_SetPropertyStr(cx, target, "size", JS_NewFloat64(cx, static_cast<double>(attributes.size)));
	JS_SetPropertyStr(cx, target, "weight",
		JS_NewFloat64(cx, static_cast<double>(static_cast<unsigned>(attributes.effectiveWeight()))));
	JS_SetPropertyStr(cx, target, "italic", JS_NewBool(cx, attributes.italic));
	JS_SetPropertyStr(cx, target, "underline", JS_NewBool(cx, attributes.underline));
}

JSValue js_texture_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("System.Texture: graphics is not available");
		}
		if (argc < 1) {
			throw std::runtime_error("System.Texture: expected an image path");
		}
		const std::string path = Sandbox::JsGui::valueToUtf8(cx, argv[0]);
		Sandbox::JsIo::validateSandboxPath(path);
		PhysFS::System* physfs = Sandbox::JsIo::requirePhysFs(host);
		auto texture = host->gui->loadTexture(*physfs, path);
		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gTextureClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		JS_SetOpaque(obj, new TextureHolder(cx, std::move(texture)));
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_texture_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<TextureHolder>(cx, gTextureClassId, thisVal);
}

JSValue js_texture_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<TextureHolder>(cx, gTextureClassId, thisVal);
}

JSValue js_texture_get_path(JSContext* cx, JSValueConst thisVal)
{
	try {
		const std::string& path = textureFromThis(cx, thisVal)->path();
		return JS_NewStringLen(cx, path.data(), path.size());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_texture_get_width(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(textureFromThis(cx, thisVal)->width()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_texture_get_height(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(textureFromThis(cx, thisVal)->height()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_load_texture(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	return js_texture_constructor(cx, JS_UNDEFINED, argc, argv);
}

JSValue js_system_set_rich_text(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || !host->setRichText) {
			throw std::runtime_error("System.setRichText: text is not available");
		}
		if (argc < 1) {
			throw std::runtime_error("System.setRichText: expected an MML string");
		}
		Sandbox::RichTextRequest request;
		request.mml = Sandbox::JsGui::valueToUtf8(cx, argv[0]);
		if (argc >= 2 && JS_IsObject(argv[1])) {
			request.origin.x = static_cast<float>(Sandbox::JsGui::optNumber(cx, argv[1], "x", 0.0));
			request.origin.y = static_cast<float>(Sandbox::JsGui::optNumber(cx, argv[1], "y", 0.0));
			request.spacing = static_cast<float>(Sandbox::JsGui::optNumber(cx, argv[1], "spacing", 0.0));
			request.wordSpacing =
				static_cast<float>(Sandbox::JsGui::optNumber(cx, argv[1], "wordSpacing", 0.0));
			request.scale = static_cast<float>(Sandbox::JsGui::optNumber(cx, argv[1], "scale", 1.0));
		}
		host->setRichText(request);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_text_style(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->theme == nullptr) {
			throw std::runtime_error("System.textStyle: no theme is loaded");
		}
		if (argc < 1 || !JS_IsString(argv[0])) {
			throw std::runtime_error("System.textStyle: expected a role or element name");
		}
		const std::string name = Sandbox::JsGui::valueToUtf8(cx, argv[0]);
		Lotte::Text::TextAttributes attributes;
		Lotte::Gui::ThemeElement element = Lotte::Gui::ThemeElement::Count;
		Lotte::Gui::ThemeTextRole role = Lotte::Gui::ThemeTextRole::Count;
		if (Lotte::Gui::parseThemeElement(name, element)) {
			const auto elementStyle = host->theme->elementTextStyle(element, 0u);
			attributes = elementStyle.has_value()
				? *elementStyle
				: host->theme->textStyle(Lotte::Gui::ThemeTextRole::Label, 0u);
		} else if (Lotte::Gui::parseThemeTextRole(name, role)) {
			attributes = host->theme->textStyle(role, 0u);
		} else {
			throw std::runtime_error("System.textStyle: unknown role or element '" + name + "'");
		}
		JSValue obj = JS_NewObject(cx);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		defineTextStyle(cx, obj, attributes);
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_quit(JSContext* cx, JSValueConst, int, JSValueConst*)
{
	try {
		if (gHost != nullptr && gHost->requestQuit) {
			gHost->requestQuit();
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_new_game(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		std::string scene = "Sponza Demo";
		if (argc >= 1 && JS_IsString(argv[0])) {
			scene = Sandbox::JsGui::valueToUtf8(cx, argv[0]);
		}
		bool started = false;
		if (gHost != nullptr && gHost->requestNewGame) {
			started = gHost->requestNewGame(scene);
		}
		return JS_NewBool(cx, started);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_continue_game(JSContext* cx, JSValueConst, int, JSValueConst*)
{
	try {
		bool resumed = false;
		if (gHost != nullptr && gHost->requestContinueGame) {
			resumed = gHost->requestContinueGame();
		}
		return JS_NewBool(cx, resumed);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_scenes(JSContext* cx, JSValueConst, int, JSValueConst*)
{
	try {
		static const std::vector<std::string> empty;
		const std::vector<std::string>* names =
			gHost != nullptr && gHost->sceneNames != nullptr ? gHost->sceneNames : &empty;
		return Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::string>>::toJs(cx, *names);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_set_background(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("System.setBackground: graphics is not available");
		}
		std::string alias;
		if (argc >= 1 && JS_IsString(argv[0])) {
			alias = Sandbox::JsGui::valueToUtf8(cx, argv[0]);
		}
		host->gui->setBackgroundAtlas(std::move(alias));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_set_config(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->config == nullptr) {
			throw std::runtime_error("System.setConfig: the configuration is not writable");
		}
		if (argc < 3 || !JS_IsString(argv[0]) || !JS_IsString(argv[1])) {
			throw std::runtime_error(
				"System.setConfig: expected (section, key, number or string)");
		}
		const std::string section = Sandbox::JsGui::valueToUtf8(cx, argv[0]);
		const std::string key = Sandbox::JsGui::valueToUtf8(cx, argv[1]);
		auto& target = host->config->getSections()[section];
		const JSValueConst value = argv[2];
		if (JS_IsString(value)) {
			target.setString(key, Sandbox::JsGui::valueToUtf8(cx, value));
		} else if (JS_IsBool(value)) {
			target.setBool(key, JS_ToBool(cx, value) != 0 ? 1u : 0u);
		} else if (JS_IsNumber(value)) {
			double number = 0.0;
			if (JS_ToFloat64(cx, &number, value) < 0) {
				return JS_EXCEPTION;
			}
			const char prefix = key.empty() ? '\0' : key.front();
			if (prefix == 'u' || prefix == 'U') {
				target.setUint(key, static_cast<Euph::Conf::ConfUint>(number));
			} else if (prefix == 'i' || prefix == 'I') {
				target.setInt(key, static_cast<Euph::Conf::ConfInt>(number));
			} else if (prefix == 'b' || prefix == 'B') {
				target.setBool(key, number != 0.0 ? 1u : 0u);
			} else {
				target.setFloat(key, static_cast<float>(number));
			}
		} else {
			throw std::runtime_error(
				"System.setConfig: the value must be a number, boolean or string");
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_system_set_fullscreen(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr) {
			throw std::runtime_error("System.setFullscreen: the host is not available");
		}
		bool fullscreen = false;
		if (argc >= 1) {
			const int b = JS_ToBool(cx, argv[0]);
			if (b < 0) {
				return JS_EXCEPTION;
			}
			fullscreen = (b != 0);
		}
		if (host->setFullscreen) {
			host->setFullscreen(fullscreen);
		}
		if (host->config != nullptr) {
			host->config->getSections()["Video"].setBool("bFullscreen", fullscreen ? 1u : 0u);
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

std::shared_ptr<Sandbox::ScriptTexture> textureFromJsValue(JSContext* cx, JSValueConst value)
{
	(void)cx;
	if (!JS_IsObject(value) || gTextureClassId == 0 || JS_GetClassID(value) != gTextureClassId) {
		return nullptr;
	}
	auto* holder = static_cast<TextureHolder*>(JS_GetOpaque(value, gTextureClassId));
	if (holder == nullptr || holder->isDisposed()) {
		return nullptr;
	}
	return holder->shared();
}

void RegisterSystemModule(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;

	static const JSCFunctionListEntry kTextureProto[] = {
		JS_CGETSET_DEF("valid", js_texture_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_texture_dispose),
		JS_CGETSET_DEF("path", js_texture_get_path, nullptr),
		JS_CGETSET_DEF("width", js_texture_get_width, nullptr),
		JS_CGETSET_DEF("height", js_texture_get_height, nullptr),
	};
	Sandbox::JsGui::registerDirectClass<TextureHolder>(
		cx, moduleObj, gTextureClassId, "Texture", js_texture_constructor, 1,
		kTextureProto, static_cast<int>(sizeof(kTextureProto) / sizeof(kTextureProto[0])));

	JS_SetPropertyStr(cx, moduleObj, "loadTexture",
		JS_NewCFunction(cx, js_system_load_texture, "loadTexture", 1));
	JS_SetPropertyStr(cx, moduleObj, "setRichText",
		JS_NewCFunction(cx, js_system_set_rich_text, "setRichText", 2));
	JS_SetPropertyStr(cx, moduleObj, "textStyle",
		JS_NewCFunction(cx, js_system_text_style, "textStyle", 1));
	JS_SetPropertyStr(cx, moduleObj, "newGame",
		JS_NewCFunction(cx, js_system_new_game, "newGame", 1));
	JS_SetPropertyStr(cx, moduleObj, "continueGame",
		JS_NewCFunction(cx, js_system_continue_game, "continueGame", 0));
	JS_SetPropertyStr(cx, moduleObj, "scenes",
		JS_NewCFunction(cx, js_system_scenes, "scenes", 0));
	JS_SetPropertyStr(cx, moduleObj, "setBackground",
		JS_NewCFunction(cx, js_system_set_background, "setBackground", 1));
	JS_SetPropertyStr(cx, moduleObj, "quit",
		JS_NewCFunction(cx, js_system_quit, "quit", 0));
	JS_SetPropertyStr(cx, moduleObj, "setConfig",
		JS_NewCFunction(cx, js_system_set_config, "setConfig", 3));
	JS_SetPropertyStr(cx, moduleObj, "setFullscreen",
		JS_NewCFunction(cx, js_system_set_fullscreen, "setFullscreen", 1));

	JSValue viewport = JS_NewObject(cx);
	JS_DefinePropertyValueStr(cx, viewport, "width",
		JS_NewFloat64(cx, static_cast<double>(host.viewport.x)), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, viewport, "height",
		JS_NewFloat64(cx, static_cast<double>(host.viewport.y)), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, moduleObj, "viewport", viewport, JS_PROP_ENUMERABLE);
}

} // namespace JS
