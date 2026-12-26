#ifndef MH_SCRIPTINGGEN_EMITQUICKJS_HPP
#define MH_SCRIPTINGGEN_EMITQUICKJS_HPP
/**
 * @file EmitQuickJs.hpp
 * @brief Direct-QuickJS C++ wrapper emitter targeting `Plugins/Scripting/QuickJS/JsBindingRuntime.hpp`.
 *
 * Emits zero references to deprecated `Compat/JsCompat.hpp`. Output is deterministic:
 * the same @ref Mh::ScriptingGen::ModuleDescriptor always produces byte-identical `.hpp` and `.cpp` files.
 */
#include "DescriptorIr.hpp"
#include <string>

namespace Mh::ScriptingGen {

/**
 * @brief Emits the generated QuickJS C++ header for @p desc.
 * @param desc Validated module descriptor.
 * @return Generated C++20 header source text.
 */
std::string emitQuickJsHeader(const ModuleDescriptor& desc);

/**
 * @brief Emits the generated QuickJS C++ implementation for @p desc.
 * @param desc Validated module descriptor.
 * @return Generated C++20 source text.
 */
std::string emitQuickJsSource(const ModuleDescriptor& desc);

} // namespace Mh::ScriptingGen

#endif // MH_SCRIPTINGGEN_EMITQUICKJS_HPP
