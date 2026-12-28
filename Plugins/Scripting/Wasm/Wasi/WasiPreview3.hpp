#ifndef MH_SCRIPTING_WASM_WASI_PREVIEW3_HPP
#define MH_SCRIPTING_WASM_WASI_PREVIEW3_HPP
/**
 * @file WasiPreview3.hpp
 * @brief Sandboxed WASI 0.3 (Preview 3) async Component Model host backed by `WasiHostCore`.
 *
 * Implements WASI 0.3 interfaces using host-owned stream/future endpoints compatible with
 * WasmJIT's Component Model async engine (`ComponentInstanceHandle` / `MhComponentExecutor`).
 * Verified against the build-time `wasmjit-bindings` header `wasi_preview3_generated.hpp`.
 */
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/Wasm/Wasi/WasiHostCore.hpp>
#include <WasmBase/WasmComponentInstance.hpp>
#include <WasmBase/WasmComponentValue.hpp>
#include <WasmBase/WasmStore.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Mh::Scripting::Wasm {

/**
 * @brief Host-side WASI 0.3 async Component Model provider bound to a @ref WasiHostCore.
 */
class MH_SCRIPTING_API WasiPreview3Host {
public:
	explicit WasiPreview3Host(WasiHostCore& core);
	~WasiPreview3Host();

	WasiPreview3Host(const WasiPreview3Host&) = delete;
	WasiPreview3Host& operator=(const WasiPreview3Host&) = delete;

	/** @brief Returns the shared sandboxed @ref WasiHostCore. */
	WasiHostCore& core() noexcept { return core_; }

	/**
	 * @brief Interns resource types in @p store and registers all WASI 0.3 interfaces into @p imports.
	 * @param store Store owning interned WASI 0.3 resource types.
	 * @param imports Host import map populated with WASI 0.3 interfaces and aliases.
	 * @param asyncHandle Optional live component instance handle for native CM stream/future bridging.
	 */
	void attach(WASM::Store& store, WASM::ComponentHostImports& imports,
				WASM::ComponentInstanceHandle* asyncHandle = nullptr);

	/** @brief Verifies @p imports covers every function declared in `wasi_preview3_generated.hpp`. */
	static bool verifyBindings(const WASM::ComponentHostImports& imports,
							   std::string* missingOut = nullptr);

	/** @brief Reads all currently queued bytes from a host-managed WASI 0.3 byte stream handle. */
	std::vector<std::byte> readStreamBytes(std::uint32_t streamHandle);
	/** @brief Writes bytes into a host-managed WASI 0.3 byte stream handle. */
	void writeStreamBytes(std::uint32_t streamHandle, std::span<const std::byte> data);
	/** @brief Closes a host-managed WASI 0.3 byte stream handle. */
	void closeStream(std::uint32_t streamHandle);
	/** @brief Creates a host-managed byte stream with optional initial payload and returns its handle. */
	std::uint32_t createByteStream(std::span<const std::byte> initial = {}, bool closed = false);
	/** @brief Reads directory entries from a host-managed WASI 0.3 directory stream handle. */
	std::vector<WasiDirEntry> readDirectoryStream(std::uint32_t streamHandle);
	/** @brief Reads the resolved status/value from a host-managed WASI 0.3 future handle. */
	WASM::ComponentValue readFutureValue(std::uint32_t futureHandle);

private:
	struct Impl;
	WasiHostCore& core_;
	std::unique_ptr<Impl> impl_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_WASI_PREVIEW3_HPP
