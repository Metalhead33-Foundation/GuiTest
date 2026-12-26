#ifndef SCRIPTINGLIB_HPP
#define SCRIPTINGLIB_HPP
/**
 * @file ScriptingLib.hpp
 * @brief Public export header for the canonical Scripting middleware plugin stub.
 *
 * `Plugins/Scripting` is the planned home for the canonical `WasmJIT + QuickJS`
 * scripting middleware stack and its automated binding-generator runtime helpers.
 * While the plugin is a stub, it links only `Elvavena` and exports a single
 * version query so downstream builds and docs checks stay green. See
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
 * @brief Returns the version string of the Scripting middleware plugin stub.
 * @return Static NUL-terminated semantic version string (`"0.0.0-stub"`).
 */
MH_SCRIPTING_API const char* scriptingPluginVersion() noexcept;

} // namespace Mh::Scripting

#endif // SCRIPTINGLIB_HPP
