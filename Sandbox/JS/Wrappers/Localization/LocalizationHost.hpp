#ifndef SANDBOX_JS_WRAPPERS_LOCALIZATION_HOST_HPP
#define SANDBOX_JS_WRAPPERS_LOCALIZATION_HOST_HPP
/**
 * @file LocalizationHost.hpp
 * @brief Native host bridge backing the generated `Localization` QuickJS module.
 */
#include <ScriptHost.hpp>
#include <quickjs.h>
#include <cstdint>
#include <string>

namespace Sandbox::JsLoc {

/// @brief Returns or sets the active script host pointer for `Localization`.
inline Sandbox::ScriptHost*& activeHost() noexcept
{
	static Sandbox::ScriptHost* host = nullptr;
	return host;
}

/// @brief Installs the active script host pointer for `Localization`.
/// @param host Script host outliving the JS context.
inline void setHost(Sandbox::ScriptHost& host) noexcept
{
	activeHost() = &host;
}

/// @brief Looks up a localized caption by @p key, falling back to @p key itself.
/// @param key Localization key.
/// @return Resolved UTF-8 string.
inline std::string get(std::string key)
{
	const Sandbox::ScriptHost* host = activeHost();
	return (host != nullptr && host->localization != nullptr)
		? std::string(host->localization->text(key))
		: key;
}

/// @brief Exports dynamic localization keys and `count` directly onto @p targetObj.
/// @param cx Active QuickJS context.
/// @param targetObj Module exports object.
/// @param host Active script host.
inline void exportDynamicKeys(JSContext* cx, JSValueConst targetObj, Sandbox::ScriptHost& host)
{
	setHost(host);
	if (host.localization != nullptr) {
		for (const auto& [key, value] : host.localization->all()) {
			JS_SetPropertyStr(cx, targetObj, key.c_str(),
							  JS_NewStringLen(cx, value.data(), value.size()));
		}
	}
	const double count = static_cast<double>(host.localization != nullptr ? host.localization->size() : 0u);
	JS_SetPropertyStr(cx, targetObj, "count", JS_NewFloat64(cx, count));
}

} // namespace Sandbox::JsLoc

#endif // SANDBOX_JS_WRAPPERS_LOCALIZATION_HOST_HPP
