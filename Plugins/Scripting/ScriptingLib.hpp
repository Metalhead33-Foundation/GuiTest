#ifndef SCRIPTINGLIB_HPP
#define SCRIPTINGLIB_HPP
/**
 * @file ScriptingLib.hpp
 * @brief Public export header for the canonical Scripting middleware plugin.
 *
 * `Plugins/Scripting` is the canonical home for the `WasmJIT + QuickJS`
 * scripting middleware stack and its automated binding-generator runtime helpers.
 * Phase 1 provides the extracted QuickJS embedding core under
 * `Plugins/Scripting/QuickJS/` when QuickJS (`quickjs-ng` or `QUICKJS_PREFIX`)
 * is detected at build time (`MH_SCRIPTING_HAS_QUICKJS`). See
 * `Plugins/Scripting/README.md` for the design analysis and phased TODO list.
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_SCRIPTING_EXPORT)
#define MH_SCRIPTING_API MH33_API_EXPORT
#else
/** @brief Symbol visibility macro for the `MhScriptingWasm` middleware plugin. */
#define MH_SCRIPTING_API MH33_API_IMPORT
#endif

#if defined(MH_SCRIPTING_QUICKJS_EXPORT)
#define MH_SCRIPTING_QUICKJS_API MH33_API_EXPORT
#else
/** @brief Symbol visibility macro for the `MhScriptingQuickJs` middleware plugin. */
#define MH_SCRIPTING_QUICKJS_API MH33_API_IMPORT
#endif

#if defined(MH_SCRIPTING_LUA_EXPORT)
#define MH_SCRIPTING_LUA_API MH33_API_EXPORT
#else
/** @brief Symbol visibility macro for the `MhScriptingLua` middleware plugin. */
#define MH_SCRIPTING_LUA_API MH33_API_IMPORT
#endif

#if defined(MH_SCRIPTING_RUBY_EXPORT)
#define MH_SCRIPTING_RUBY_API MH33_API_EXPORT
#else
/** @brief Symbol visibility macro for the `MhScriptingRuby` middleware plugin. */
#define MH_SCRIPTING_RUBY_API MH33_API_IMPORT
#endif

#if defined(MH_SCRIPTING_PYTHON_EXPORT)
#define MH_SCRIPTING_PYTHON_API MH33_API_EXPORT
#else
/** @brief Symbol visibility macro for the `MhScriptingPython` middleware plugin. */
#define MH_SCRIPTING_PYTHON_API MH33_API_IMPORT
#endif

namespace Mh::Scripting {

/**
 * @brief Returns the version string of the Scripting middleware plugin.
 * @return Static NUL-terminated semantic version string reflecting QuickJS availability.
 */
MH_SCRIPTING_API const char* scriptingPluginVersion() noexcept;

/**
 * @brief Reports whether `MhScriptingQuickJs` was built alongside `MhScriptingWasm`.
 * @return True when QuickJS runtime support was enabled during the build.
 */
MH_SCRIPTING_API bool scriptingHasQuickJs() noexcept;

/**
 * @brief Reports whether `MhScriptingLua` was built alongside `MhScriptingWasm`.
 * @return True when Lua/LuaJIT runtime support was enabled during the build.
 */
MH_SCRIPTING_API bool scriptingHasLua() noexcept;

/**
 * @brief Reports whether `MhScriptingRuby` was built alongside `MhScriptingWasm`.
 * @return True when CRuby runtime support was enabled during the build.
 */
MH_SCRIPTING_API bool scriptingHasRuby() noexcept;

/**
 * @brief Reports whether `MhScriptingPython` was built alongside `MhScriptingWasm`.
 * @return True when sandboxed CPython runtime support was enabled during the build.
 */
MH_SCRIPTING_API bool scriptingHasPython() noexcept;

} // namespace Mh::Scripting

#endif // SCRIPTINGLIB_HPP
