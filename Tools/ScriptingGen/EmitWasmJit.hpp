#ifndef MH_SCRIPTINGGEN_EMITWASMJIT_HPP
#define MH_SCRIPTINGGEN_EMITWASMJIT_HPP
/**
 * @file EmitWasmJit.hpp
 * @brief Lowering emitter producing `wasmjit.binding/2` JSON schemas and WasmJIT host glue.
 *
 * Output strictly obeys `WasmJIT/Tools/Bindings/BindingModel.cpp` validation rules:
 * `self: "handle"` objects carry no explicit `destructor`, `self: "externref"` objects
 * declare `destructor: "dispose"` alongside a matching method, `fields` is always empty
 * (`EN-8`/`EN-9`), and every property references getter/setter methods declared in `methods[]`.
 */
#include "DescriptorIr.hpp"
#include <string>

namespace Mh::ScriptingGen {

/** @brief Preferred receiver representation when an object declares `wasmSelf: "both"`. */
enum class WasmSelfPreference {
	Handle,
	ExternRef
};

/**
 * @brief Emits a validated `wasmjit.binding/2` JSON schema consumable by `wasmjit-bindings`.
 * @param desc Validated module descriptor.
 * @param bothPreference Receiver mode chosen for objects declaring `wasmSelf: "both"`.
 * @return Pretty-printed ordered JSON text.
 */
std::string emitWasmJitSchemaJson(const ModuleDescriptor& desc,
								  WasmSelfPreference bothPreference = WasmSelfPreference::Handle);

/**
 * @brief Emits a C++20 WasmJIT host-glue registration header for Phase 5 integration.
 * @param desc Validated module descriptor.
 * @param bothPreference Receiver mode chosen for objects declaring `wasmSelf: "both"`.
 * @return Generated C++20 header text.
 */
std::string emitWasmJitHostGlue(const ModuleDescriptor& desc,
								WasmSelfPreference bothPreference = WasmSelfPreference::Handle);

} // namespace Mh::ScriptingGen

#endif // MH_SCRIPTINGGEN_EMITWASMJIT_HPP
