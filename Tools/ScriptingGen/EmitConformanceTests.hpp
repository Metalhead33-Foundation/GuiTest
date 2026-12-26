#ifndef MH_SCRIPTINGGEN_EMITCONFORMANCETESTS_HPP
#define MH_SCRIPTINGGEN_EMITCONFORMANCETESTS_HPP
/**
 * @file EmitConformanceTests.hpp
 * @brief Catch2 conformance test emitter verifying `mh.scripting/1` invariants across QuickJS and WasmJIT.
 *
 * Generates standalone C++20 Catch2 translation units with zero dependency on `nlohmann/json`,
 * `JsCompat`, or application-private headers. Covers signature/ABI parity, ownership/finalizer
 * teardown, cycle release, stale handles, signal projection/dispatch, continuation suspension/
 * rejection, multi-agent isolation, and boundary error/trap propagation.
 */
#include "DescriptorIr.hpp"
#include "EmitWasmJit.hpp"
#include <string>

namespace Mh::ScriptingGen {

/**
 * @brief Emits a deterministic Catch2 v3 conformance test source file for @p desc.
 * @param desc Validated module descriptor.
 * @param bothPreference Receiver mode chosen for objects declaring `wasmSelf: "both"`.
 * @return Generated C++20 Catch2 test source text.
 */
std::string emitConformanceTests(const ModuleDescriptor& desc,
								 WasmSelfPreference bothPreference = WasmSelfPreference::Handle);

} // namespace Mh::ScriptingGen

#endif // MH_SCRIPTINGGEN_EMITCONFORMANCETESTS_HPP
