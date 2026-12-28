#ifndef MH_SCRIPTINGGEN_EMITLUA_HPP
#define MH_SCRIPTINGGEN_EMITLUA_HPP
/**
 * @file EmitLua.hpp
 * @brief Lua / LuaJIT C API binding emitter consuming `mh.scripting/1` IR.
 */
#include "DescriptorIr.hpp"

#include <string>

namespace Mh::ScriptingGen {

/**
 * @brief Emits the generated Lua binding header (`<Module>Lua.hpp`).
 * @param desc Validated module descriptor.
 * @return Generated C++ header source text.
 */
std::string emitLuaHeader(const ModuleDescriptor& desc);

/**
 * @brief Emits the generated Lua binding implementation (`<Module>Lua.cpp`).
 * @param desc Validated module descriptor.
 * @return Generated C++ source text.
 */
std::string emitLuaSource(const ModuleDescriptor& desc);

} // namespace Mh::ScriptingGen

#endif // MH_SCRIPTINGGEN_EMITLUA_HPP
