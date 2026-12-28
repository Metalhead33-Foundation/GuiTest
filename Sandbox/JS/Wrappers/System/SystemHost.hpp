#ifndef SANDBOX_JS_WRAPPERS_SYSTEM_SYSTEMHOST_HPP
#define SANDBOX_JS_WRAPPERS_SYSTEM_SYSTEMHOST_HPP
/**
 * @file SystemHost.hpp
 * @brief Header-only native host facade backing the generated `System` QuickJS module.
 *
 * Replaces the hand-written `JsSystem.{hpp,cpp}` wrapper with descriptor-driven
 * code generation (`Sandbox/JS/Descriptors/System.json`).
 */
#include <GuiScene.hpp>
#include <JS/Wrappers/Io/IoHost.hpp>
#include <Lotte/GFX/LteKaldiContext.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#ifdef MH_SCRIPTING_HAS_WASMJIT
#include <WasmBase/WasmBackendRegistry.hpp>
#endif
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Sandbox::JsSystem {

/** @brief Returns a mutable reference to the active script host pointer for `System`. */
inline Sandbox::ScriptHost*& activeHost() noexcept
{
	static Sandbox::ScriptHost* host = nullptr;
	return host;
}

/** @brief Installs the active script host pointer for `System`. */
inline void setHost(Sandbox::ScriptHost& host) noexcept
{
	activeHost() = &host;
}

/** @brief Stores the generated QuickJS class ID for `System.Texture`. */
inline JSClassID& textureClassIdSlot() noexcept
{
	static JSClassID id = 0;
	return id;
}

/** @brief Serialised theme text attributes returned by `System.textStyle()`. */
struct TextStyle {
	std::string face;
	std::string colour;
	double size = 0.0;
	double weight = 0.0;
	bool italic = false;
	bool underline = false;
};

/** @brief Optional layout parameters passed to `System.setRichText()`. */
struct RichTextOptions {
	double x = 0.0;
	double y = 0.0;
	double spacing = 0.0;
	double wordSpacing = 0.0;
	double scale = 1.0;
};

/** @brief Window dimensions exposed by `System.viewport`. */
struct Viewport {
	double width = 0.0;
	double height = 0.0;
};

/** @brief Dynamically discovered renderer or WasmJIT backend metadata. */
struct BackendInfo {
	std::string fileName;
	std::string name;
	std::string version;
};

/** @brief Formats a linear colour as `#RRGGBBAA`. */
inline std::string colourToHex(const glm::fvec4& colour)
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

/** @brief Native handle backing generated `System.Texture` wrappers. */
class TextureHandle {
public:
	/** @brief Loads a PhysFS-sandboxed texture image into the active `GuiScene`. */
	explicit TextureHandle(std::string path)
	{
		Sandbox::ScriptHost* host = activeHost();
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("System.Texture: graphics is not available");
		}
		Sandbox::JsIo::validateSandboxPath(path);
		PhysFS::System* physfs = Sandbox::JsIo::requirePhysFs(host);
		texture_ = host->gui->loadTexture(*physfs, path);
	}

	/** @brief Reports whether the loaded texture is valid. */
	bool isValid() const noexcept { return static_cast<bool>(texture_); }
	/** @brief Returns the virtual path of this texture. */
	std::string path() const { return requireTexture()->path(); }
	/** @brief Returns texture width in pixels. */
	double width() const { return static_cast<double>(requireTexture()->width()); }
	/** @brief Returns texture height in pixels. */
	double height() const { return static_cast<double>(requireTexture()->height()); }
	/** @brief Returns the underlying shared `ScriptTexture`. */
	std::shared_ptr<Sandbox::ScriptTexture> texture() const noexcept { return texture_; }

private:
	Sandbox::ScriptTexture* requireTexture() const
	{
		if (!texture_) {
			throw std::runtime_error("System.Texture: texture is not valid");
		}
		return texture_.get();
	}

	std::shared_ptr<Sandbox::ScriptTexture> texture_;
};

/** @brief Extracts the native `ScriptTexture` from a generated `System.Texture` JS wrapper. */
inline std::shared_ptr<Sandbox::ScriptTexture> textureFromJsValue(JSContext*, JSValueConst value)
{
	const JSClassID cid = textureClassIdSlot();
	if (!JS_IsObject(value) || cid == 0 || JS_GetClassID(value) != cid) {
		return nullptr;
	}
	using Holder = Mh::Scripting::Qjs::NativeHolder<TextureHandle, Mh::Scripting::Qjs::NativeOwnership::Unique>;
	auto* holder = static_cast<Holder*>(JS_GetOpaque(value, cid));
	if (holder == nullptr || holder->isDisposed()) {
		return nullptr;
	}
	return holder->raw()->texture();
}

/** @brief Replaces the rendered rich text block. */
inline void setRichText(std::string mml, std::optional<RichTextOptions> opts = std::nullopt)
{
	Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr || !host->setRichText) {
		throw std::runtime_error("System.setRichText: text is not available");
	}
	Sandbox::RichTextRequest req;
	req.mml = std::move(mml);
	if (opts.has_value()) {
		req.origin.x = static_cast<float>(opts->x);
		req.origin.y = static_cast<float>(opts->y);
		req.spacing = static_cast<float>(opts->spacing);
		req.wordSpacing = static_cast<float>(opts->wordSpacing);
		req.scale = static_cast<float>(opts->scale);
	}
	host->setRichText(req);
}

/** @brief Resolves a theme element or text role into a @ref TextStyle record. */
inline TextStyle textStyle(std::string name)
{
	Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr || host->theme == nullptr) {
		throw std::runtime_error("System.textStyle: no theme is loaded");
	}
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
	return TextStyle {
		attributes.familyName,
		colourToHex(attributes.colour),
		static_cast<double>(attributes.size),
		static_cast<double>(static_cast<unsigned>(attributes.effectiveWeight())),
		attributes.italic,
		attributes.underline
	};
}

/** @brief Requests that the application open the named 3D scene. */
inline bool newGame(std::string scene = "Sponza Demo")
{
	Sandbox::ScriptHost* host = activeHost();
	return (host != nullptr && host->requestNewGame) ? host->requestNewGame(scene) : false;
}

/** @brief Requests that the application resume the paused 3D scene. */
inline bool continueGame()
{
	Sandbox::ScriptHost* host = activeHost();
	return (host != nullptr && host->requestContinueGame) ? host->requestContinueGame() : false;
}

/** @brief Lists selectable 3D scene names. */
inline std::vector<std::string> scenes()
{
	const Sandbox::ScriptHost* host = activeHost();
	if (host != nullptr && host->sceneNames != nullptr) {
		return *host->sceneNames;
	}
	return {};
}

/** @brief Sets the tiled menu background atlas alias (empty clears). */
inline void setBackground(std::string alias = "")
{
	Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr || host->gui == nullptr) {
		throw std::runtime_error("System.setBackground: graphics is not available");
	}
	host->gui->setBackgroundAtlas(std::move(alias));
}

/** @brief Requests that the application exit its main loop. */
inline void quit()
{
	Sandbox::ScriptHost* host = activeHost();
	if (host != nullptr && host->requestQuit) {
		host->requestQuit();
	}
}

/** @brief Switches fullscreen mode and records `Video.bFullscreen`. */
inline void setFullscreen(bool fullscreen = false)
{
	Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr) {
		throw std::runtime_error("System.setFullscreen: the host is not available");
	}
	if (host->setFullscreen) {
		host->setFullscreen(fullscreen);
	}
	if (host->config != nullptr) {
		host->config->getSections()["Video"].setBool("bFullscreen", fullscreen ? 1u : 0u);
	}
}

/** @brief Stores a string configuration entry. */
inline void setConfigString(std::string section, std::string key, std::string value)
{
	Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr || host->config == nullptr) {
		throw std::runtime_error("System.setConfig: the configuration is not writable");
	}
	host->config->getSections()[section].setString(key, value);
}

/** @brief Stores a boolean configuration entry. */
inline void setConfigBool(std::string section, std::string key, bool value)
{
	Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr || host->config == nullptr) {
		throw std::runtime_error("System.setConfig: the configuration is not writable");
	}
	host->config->getSections()[section].setBool(key, value ? 1u : 0u);
}

/** @brief Stores a numeric configuration entry using the Sandbox key prefix convention. */
inline void setConfigNumber(std::string section, std::string key, double number)
{
	Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr || host->config == nullptr) {
		throw std::runtime_error("System.setConfig: the configuration is not writable");
	}
	auto& target = host->config->getSections()[section];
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
}

/** @brief Dynamically discovers Kaldi renderer backends next to the executable. */
inline std::vector<BackendInfo> kaldiBackends()
{
	std::vector<BackendInfo> out;
	for (const Lotte::Gfx::KaldiBackendInfo& info : Lotte::Gfx::discoverKaldiBackends()) {
		out.push_back(BackendInfo { info.fileName, info.rendererName, info.version });
	}
	return out;
}

/** @brief Dynamically discovers WasmJIT backend plugins and registered in-process backends. */
inline std::vector<BackendInfo> wasmBackends()
{
	std::vector<BackendInfo> out;
#ifdef MH_SCRIPTING_HAS_WASMJIT
	std::vector<std::string> seenNames;
	for (const WASM::BackendPluginInfo& info : WASM::listBackendPlugins()) {
		const std::string fileName = std::filesystem::path(info.path).filename().string();
		out.push_back(BackendInfo { fileName, info.name, info.version });
		seenNames.push_back(info.name);
	}
	for (const std::string& name : WASM::backendNames()) {
		if (std::find(seenNames.begin(), seenNames.end(), name) == seenNames.end()) {
			out.push_back(BackendInfo { std::string(), name, std::string() });
		}
	}
#endif
	return out;
}

/** @brief Returns the current window viewport dimensions. */
inline Viewport viewport()
{
	const Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr) return Viewport{};
	return Viewport { static_cast<double>(host->viewport.x), static_cast<double>(host->viewport.y) };
}

namespace detail {

inline JSValue jsLoadTexture(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	JSValue ctor = JS_GetPropertyStr(cx, thisVal, "Texture");
	if (JS_IsException(ctor) || !JS_IsFunction(cx, ctor)) {
		JS_FreeValue(cx, ctor);
		return JS_ThrowTypeError(cx, "System.loadTexture: Texture constructor is not registered");
	}
	JSValue res = JS_CallConstructor(cx, ctor, argc, argv);
	JS_FreeValue(cx, ctor);
	return res;
}

inline JSValue jsSetConfig(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		if (argc < 3 || !JS_IsString(argv[0]) || !JS_IsString(argv[1])) {
			throw std::runtime_error("System.setConfig: expected (section, key, number or string)");
		}
		const std::string section = Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[0]);
		const std::string key = Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[1]);
		if (JS_IsString(argv[2])) {
			setConfigString(section, key, Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[2]));
		} else if (JS_IsBool(argv[2])) {
			setConfigBool(section, key, JS_ToBool(cx, argv[2]) != 0);
		} else if (JS_IsNumber(argv[2])) {
			double number = 0.0;
			if (JS_ToFloat64(cx, &number, argv[2]) < 0) return JS_EXCEPTION;
			setConfigNumber(section, key, number);
		} else {
			throw std::runtime_error("System.setConfig: value must be a number, boolean, or string");
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace detail

/**
 * @brief Installs dynamic `viewport` constant, `loadTexture()` alias, and polymorphic `setConfig()`.
 */
inline void exportExtras(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	setHost(host);
	JS_SetPropertyStr(cx, moduleObj, "loadTexture", JS_NewCFunction(cx, &detail::jsLoadTexture, "loadTexture", 1));
	JS_SetPropertyStr(cx, moduleObj, "setConfig", JS_NewCFunction(cx, &detail::jsSetConfig, "setConfig", 3));
	JSValue vp = JS_NewObject(cx);
	JS_DefinePropertyValueStr(cx, vp, "width", JS_NewFloat64(cx, static_cast<double>(host.viewport.x)), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, vp, "height", JS_NewFloat64(cx, static_cast<double>(host.viewport.y)), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, moduleObj, "viewport", vp, JS_PROP_ENUMERABLE);
}

} // namespace Sandbox::JsSystem

namespace Mh::Scripting::Qjs {

template <>
struct QjsClassHooks<Sandbox::JsSystem::TextureHandle> {
	static void onRegistered(JSContext*, JSClassID classId) noexcept
	{
		Sandbox::JsSystem::textureClassIdSlot() = classId;
	}
};

} // namespace Mh::Scripting::Qjs

#endif // SANDBOX_JS_WRAPPERS_SYSTEM_SYSTEMHOST_HPP
