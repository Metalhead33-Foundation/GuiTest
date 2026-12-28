#ifndef MH_SCRIPTING_WASM_WASI_PREVIEW2_HPP
#define MH_SCRIPTING_WASM_WASI_PREVIEW2_HPP
/**
 * @file WasiPreview2.hpp
 * @brief Sandboxed WASI 0.2 (Preview 2) Component Model host backed by `WasiHostCore`.
 *
 * Registers every WASI 0.2 interface (`wasi:io`, `wasi:clocks`, `wasi:random`, `wasi:cli`,
 * `wasi:filesystem`, `wasi:sockets`, `wasi:http`) with host-owned resource tables and
 * version aliases (`@0.2.0`..`@0.2.6`, unversioned, and `wasi:preview2/<iface>@0.2.0`
 * verified against `wasi_preview2_generated.hpp`).
 */
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/Wasm/Wasi/WasiHostCore.hpp>
#include <WasmBase/WasmComponentValue.hpp>
#include <WasmBase/WasmStore.hpp>

#include <memory>
#include <string>

namespace Mh::Scripting::Wasm {

/**
 * @brief Host-side WASI 0.2 Component Model provider bound to a @ref WasiHostCore.
 */
class MH_SCRIPTING_API WasiPreview2Host {
public:
	explicit WasiPreview2Host(WasiHostCore& core);
	~WasiPreview2Host();

	WasiPreview2Host(const WasiPreview2Host&) = delete;
	WasiPreview2Host& operator=(const WasiPreview2Host&) = delete;

	/** @brief Returns the shared sandboxed @ref WasiHostCore. */
	WasiHostCore& core() noexcept { return core_; }

	/**
	 * @brief Interns resource types in @p store and registers all WASI 0.2 interfaces into @p imports.
	 */
	void attach(WASM::Store& store, WASM::ComponentHostImports& imports);

	/**
	 * @brief Verifies @p imports covers every function declared in `wasi_preview2_generated.hpp`.
	 */
	static bool verifyBindings(const WASM::ComponentHostImports& imports,
							   std::string* missingOut = nullptr);

private:
	struct Impl;
	WasiHostCore& core_;
	std::unique_ptr<Impl> impl_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_WASI_PREVIEW2_HPP
