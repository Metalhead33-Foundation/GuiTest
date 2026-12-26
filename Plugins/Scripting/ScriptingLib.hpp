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
/** @brief Symbol visibility macro for the Scripting middleware plugin. */
#define MH_SCRIPTING_API MH33_API_IMPORT
#endif

namespace Mh::Scripting {

/**
 * @brief Returns the version string of the Scripting middleware plugin.
 * @return Static NUL-terminated semantic version string reflecting QuickJS availability.
 */
MH_SCRIPTING_API const char* scriptingPluginVersion() noexcept;

/**
 * @brief Reports whether QuickJS runtime support was compiled into `libMhScripting`.
 * @return True when `MH_SCRIPTING_HAS_QUICKJS` was enabled during the build.
 */
MH_SCRIPTING_API bool scriptingHasQuickJs() noexcept;

} // namespace Mh::Scripting

#endif // SCRIPTINGLIB_HPP
