#ifndef MH_SCRIPTINGGEN_EMITTYPESCRIPT_HPP
#define MH_SCRIPTINGGEN_EMITTYPESCRIPT_HPP
/**
 * @file EmitTypeScript.hpp
 * @brief TypeScript declaration (`.d.ts`) emitter for `mh.scripting/1` descriptors.
 */
#include "DescriptorIr.hpp"
#include <string>

namespace Mh::ScriptingGen {

/**
 * @brief Emits deterministic TypeScript ambient module declarations for @p desc.
 * @param desc Validated module descriptor.
 * @return Generated `.d.ts` source text.
 */
std::string emitTypeScriptDeclarations(const ModuleDescriptor& desc);

} // namespace Mh::ScriptingGen

#endif // MH_SCRIPTINGGEN_EMITTYPESCRIPT_HPP
