#ifndef MH_SCRIPTINGGEN_EMITPYTHON_HPP
#define MH_SCRIPTINGGEN_EMITPYTHON_HPP
/**
 * @file EmitPython.hpp
 * @brief CPython C API binding emitter consuming `mh.scripting/1` IR.
 */
#include "DescriptorIr.hpp"

#include <string>

namespace Mh::ScriptingGen {

/**
 * @brief Emits the generated Python binding header (`<Module>Python.hpp`).
 * @param desc Validated module descriptor.
 * @return Generated C++ header source text.
 */
std::string emitPythonHeader(const ModuleDescriptor& desc);

/**
 * @brief Emits the generated Python binding implementation (`<Module>Python.cpp`).
 * @param desc Validated module descriptor.
 * @return Generated C++ source text.
 */
std::string emitPythonSource(const ModuleDescriptor& desc);

} // namespace Mh::ScriptingGen

#endif // MH_SCRIPTINGGEN_EMITPYTHON_HPP
