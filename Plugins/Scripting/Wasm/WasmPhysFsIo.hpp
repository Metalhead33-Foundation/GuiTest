#ifndef MH_SCRIPTING_WASM_PHYSFSIO_HPP
#define MH_SCRIPTING_WASM_PHYSFSIO_HPP
/**
 * @file WasmPhysFsIo.hpp
 * @brief PhysFS-only sandboxed Wasm file and endian-aware scalar/batch binary I/O imports.
 *
 * Strictly enforces `Plugins/Scripting/README.md` §6 Decision #8: Wasm guests can only
 * access virtual files through a validated `PhysFS::System` with path-traversal checks
 * and linear-memory bounds checking. Multi-byte scalar and batch I/O delegate exclusively
 * to @ref Mh::Scripting::Binary::BinaryStream (`Elv::Io::DataStream<Little|Big>`).
 */
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <Scripting/Binary/BinaryIo.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmImport.hpp>

#include <cstdint>
#include <string_view>
#include <unordered_map>

namespace Mh::Scripting::Wasm {

/**
 * @brief Per-instance host context backing the `"mh_io"` sandboxed Wasm import module.
 *
 * Must be installed in `VMContext::hostData` (or retrieved via `setActiveIoContext` fallback
 * only in single-threaded tests). Never accepts non-PhysFS `Elv::Io::System` implementations.
 */
class MH_SCRIPTING_API WasmIoContext {
public:
	/**
	 * @brief Constructs a context after asserting @p io is backed by `PhysFS::System`.
	 * @param io Candidate filesystem (must dynamically cast to `PhysFS::System`).
	 * @throws std::runtime_error When @p io is null or not backed by PhysFS.
	 */
	explicit WasmIoContext(Elv::Io::System* io);

	/** @brief Returns the validated `PhysFS::System*`. */
	PhysFS::System* physfs() const noexcept { return physfs_; }

	/** @brief Opens a validated virtual path and returns a handle >= 1 (or throws on error). */
	std::int32_t openHandle(std::string_view path, std::int32_t modeCode);
	/** @brief Closes and releases an open handle; returns 1 if closed, 0 if unknown. */
	std::int32_t closeHandle(std::int32_t handle) noexcept;
	/** @brief Resolves an open handle or throws `std::invalid_argument`. */
	Elv::Io::Device& requireHandle(std::int32_t handle);
	/** @brief Closes every open handle owned by this context. */
	void closeAll() noexcept;
	/** @brief Number of currently open handles. */
	std::size_t openCount() const noexcept { return handles_.size(); }

	/** @brief Registers a dynamic @ref Mh::Scripting::Binary::SchemaType for batch/schema operations. */
	std::int32_t registerSchema(Binary::SchemaType schema);
	/** @brief Looks up a previously registered schema, or null if invalid. */
	const Binary::SchemaType* findSchema(std::int32_t schemaId) const noexcept;

private:
	PhysFS::System* physfs_ = nullptr;
	std::int32_t nextHandle_ = 1;
	std::int32_t nextSchemaId_ = 1;
	std::unordered_map<std::int32_t, Elv::Io::sDevice> handles_;
	std::unordered_map<std::int32_t, Binary::SchemaType> schemas_;
};

/**
 * @brief Registers sandboxed PhysFS-only file and endian-aware binary imports under @p moduleName.
 *
 * Registered functions (all taking `ctx->hostData` as a `WasmIoContext*`):
 * - `exists(ptr, len) -> i32`, `is_file(ptr, len) -> i32`, `is_dir(ptr, len) -> i32`
 * - `open(ptr, len, mode) -> i32`, `close(handle) -> i32`
 * - `size(handle) -> i64`, `tell(handle) -> i64`, `seek(handle, offset, origin) -> i64`, `flush(handle) -> i32`
 * - `read(handle, dstPtr, len) -> i32`, `write(handle, srcPtr, len) -> i32`
 * - `read_i32(handle, bigEndian) -> i32`, `read_i64(handle, bigEndian) -> i64`
 * - `read_f32(handle, bigEndian) -> f32`, `read_f64(handle, bigEndian) -> f64`
 * - `write_i32(handle, val, bigEndian) -> i32`, `write_i64(handle, val, bigEndian) -> i32`
 * - `write_f32(handle, val, bigEndian) -> i32`, `write_f64(handle, val, bigEndian) -> i32`
 * - `read_batch(handle, kindCode, count, dstPtr, bigEndian) -> i32`
 * - `write_batch(handle, kindCode, count, srcPtr, bigEndian) -> i32`
 *
 * @param registrar Import registrar receiving the native imports.
 * @param moduleName Module namespace (default `"mh_io"`).
 */
MH_SCRIPTING_API void registerPhysFsIoImports(WASM::ImportRegistrar& registrar,
											  std::string_view moduleName = "mh_io");

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_PHYSFSIO_HPP
