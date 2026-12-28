#ifndef MH_SCRIPTING_WASM_WASI_HOST_HPP
#define MH_SCRIPTING_WASM_WASI_HOST_HPP
/**
 * @file WasiHost.hpp
 * @brief Unified facade exposing WASI 0.1, 0.2, and 0.3 over one sandboxed `WasiHostCore`.
 */
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/Wasm/Wasi/WasiHostCore.hpp>
#include <Scripting/Wasm/Wasi/WasiPolicy.hpp>
#include <Scripting/Wasm/Wasi/WasiPreview1.hpp>
#include <Scripting/Wasm/Wasi/WasiPreview2.hpp>
#include <Scripting/Wasm/Wasi/WasiPreview3.hpp>
#include <WasmBase/WasmComponentInstance.hpp>
#include <WasmBase/WasmComponentValue.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>
#include <WasmBase/WasmStore.hpp>

#include <cstdint>

namespace Mh::Scripting::Wasm {

/**
 * @brief Single embedder entry point providing WASI Preview 1, Preview 2, and Preview 3.
 *
 * Security defaults match `WasiConfig`: PhysFS-only filesystem, deny-by-default networking,
 * and disabled terminal I/O unless an explicit `WasiTerminalSink` is supplied.
 */
class MH_SCRIPTING_API WasiHost {
public:
	explicit WasiHost(WasiConfig config = {});
	~WasiHost();

	WasiHost(const WasiHost&) = delete;
	WasiHost& operator=(const WasiHost&) = delete;

	/** @brief Returns the shared @ref WasiHostCore. */
	WasiHostCore& core() noexcept { return core_; }
	const WasiHostCore& core() const noexcept { return core_; }

	/** @brief Returns the Preview 1 FD context (pass to `VMContext::hostData`). */
	WasiPreview1Context& preview1Context() noexcept { return preview1_; }
	/** @brief Convenience void* pointer suitable for `VMContext::hostData`. */
	void* preview1HostData() noexcept { return &preview1_; }

	/** @brief Returns the Preview 2 Component Model host. */
	WasiPreview2Host& preview2() noexcept { return preview2_; }
	/** @brief Returns the Preview 3 async Component Model host. */
	WasiPreview3Host& preview3() noexcept { return preview3_; }

	/** @brief Registers `wasi_snapshot_preview1` imports on @p resolver. */
	void attachPreview1(WASM::RegistryImportResolver& resolver);
	/** @brief Registers all WASI 0.2 interfaces on @p imports. */
	void attachPreview2(WASM::Store& store, WASM::ComponentHostImports& imports);
	/** @brief Registers all WASI 0.3 interfaces on @p imports. */
	void attachPreview3(WASM::Store& store, WASM::ComponentHostImports& imports,
						WASM::ComponentInstanceHandle* asyncHandle = nullptr);
	/** @brief Registers both WASI 0.2 and WASI 0.3 interfaces on @p imports. */
	void attachAllComponents(WASM::Store& store, WASM::ComponentHostImports& imports,
							 WASM::ComponentInstanceHandle* asyncHandle = nullptr);

	/** @brief True if the guest invoked `proc_exit` or `wasi:cli/exit`. */
	bool exited() const noexcept { return core_.hasExited(); }
	/** @brief Exit code supplied by the guest. */
	std::int32_t exitCode() const noexcept { return core_.exitCode(); }

private:
	WasiHostCore core_;
	WasiPreview1Context preview1_;
	WasiPreview2Host preview2_;
	WasiPreview3Host preview3_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_WASI_HOST_HPP
