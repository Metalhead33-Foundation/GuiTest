#ifndef MH_SCRIPTING_WASM_WASI_PREVIEW1_HPP
#define MH_SCRIPTING_WASM_WASI_PREVIEW1_HPP
/**
 * @file WasiPreview1.hpp
 * @brief Sandboxed WASI 0.1 (`wasi_snapshot_preview1`) host backed by `WasiHostCore`.
 *
 * Implements every function declared by the build-time `wasmjit-bindings` generated header
 * `wasi/wasi_preview1_generated.hpp` (from `wit/preview1/wasi_snapshot_preview1.witx`).
 * All multi-byte guest linear-memory reads/writes go through `Elv::Io::DataStream<Little>`
 * with strict bounds checks.
 */
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/Wasm/Wasi/WasiHostCore.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace Mh::Scripting::Wasm {

/**
 * @brief Per-instance FD table & state installed in `WASM::VMContext::hostData`.
 */
class MH_SCRIPTING_API WasiPreview1Context {
public:
	/** @brief Binds this Preview 1 context to @p core and populates fds 0/1/2 + preopens. */
	explicit WasiPreview1Context(WasiHostCore& core);
	~WasiPreview1Context();

	WasiPreview1Context(const WasiPreview1Context&) = delete;
	WasiPreview1Context& operator=(const WasiPreview1Context&) = delete;

	/** @brief Returns the shared sandboxed @ref WasiHostCore. */
	WasiHostCore& core() noexcept { return core_; }
	const WasiHostCore& core() const noexcept { return core_; }

	/** @brief Descriptor entry kind inside the Preview 1 FD table. */
	enum class FdKind : std::uint8_t {
		Stdin,
		Stdout,
		Stderr,
		Preopen,
		File,
		Socket,
	};

	struct FdEntry {
		FdKind kind = FdKind::File;
		std::size_t preopenIndex = 0;
		std::uint64_t rightsBase = 0xFFFFFFFFFFFFFFFFull;
		std::uint64_t rightsInheriting = 0xFFFFFFFFFFFFFFFFull;
		std::uint16_t fdFlags = 0;
		std::shared_ptr<WasiOpenFile> file;
		std::shared_ptr<WasiOpenSocket> socket;
	};

	/** @brief Looks up a descriptor or returns null. */
	FdEntry* findFd(std::int32_t fd);
	const FdEntry* findFd(std::int32_t fd) const;
	/** @brief Inserts a new descriptor and returns its FD number (>= 3). */
	std::int32_t allocateFd(FdEntry entry);
	/** @brief Removes and closes a descriptor (flushing dirty PhysFS files). */
	WasiError closeFd(std::int32_t fd);
	/** @brief Renumbers @p from onto @p to. */
	WasiError renumberFd(std::int32_t from, std::int32_t to);
	/** @brief Registers a pre-existing connected/listening socket into the FD table. */
	std::int32_t insertSocket(std::shared_ptr<WasiOpenSocket> sock);
	/** @brief Closes all open guest descriptors (flushing dirty edits). */
	void closeAll();

private:
	WasiHostCore& core_;
	std::int32_t nextFd_ = 3;
	std::unordered_map<std::int32_t, FdEntry> fds_;
};

/**
 * @brief Registers all 45 `wasi_snapshot_preview1` imports via generated `wasmjit-bindings` glue.
 * @param resolver Import resolver receiving the `wasi_snapshot_preview1` synthetic module.
 */
MH_SCRIPTING_API void registerWasiPreview1(WASM::RegistryImportResolver& resolver);

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_WASI_PREVIEW1_HPP
