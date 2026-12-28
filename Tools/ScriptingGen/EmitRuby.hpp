#ifndef MH_SCRIPTINGGEN_EMITRUBY_HPP
#define MH_SCRIPTINGGEN_EMITRUBY_HPP
/**
 * @file EmitRuby.hpp
 * @brief CRuby C API binding emitter consuming `mh.scripting/1` IR.
 */
#include "DescriptorIr.hpp"

#include <string>

namespace Mh::ScriptingGen {

/**
 * @brief Emits the generated Ruby binding header (`<Module>Ruby.hpp`).
 * @param desc Validated module descriptor.
 * @return Generated C++ header source text.
 */
std::string emitRubyHeader(const ModuleDescriptor& desc);

/**
 * @brief Emits the generated Ruby binding implementation (`<Module>Ruby.cpp`).
 * @param desc Validated module descriptor.
 * @return Generated C++ source text.
 */
std::string emitRubySource(const ModuleDescriptor& desc);

} // namespace Mh::ScriptingGen

#endif // MH_SCRIPTINGGEN_EMITRUBY_HPP
