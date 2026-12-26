#include "WasmPhysFsIo.hpp"
#include <Scripting/Binary/SandboxIoGuard.hpp>
#include <WasmBase/WasmMemory.hpp>
#include <WasmBase/WasmNativeImport.hpp>
#include <WasmBase/WasmTrap.hpp>
#include <WasmBase/WasmVMContext.hpp>

#include <cstddef>
#include <memory_resource>
#include <span>
#include <stdexcept>
#include <string>

namespace Mh::Scripting::Wasm {

namespace {

Elv::Io::Mode modeFromCode(std::int32_t code) noexcept
{
	switch (code) {
		case 1:  return Elv::Io::Mode::WRITE;
		case 2:  return Elv::Io::Mode::APPEND;
		case 3:  return Elv::Io::Mode::READ_WRITE;
		case 4:  return Elv::Io::Mode::READ_APPEND;
		default: return Elv::Io::Mode::READ;
	}
}

Elv::Io::SeekOrigin originFromCode(std::int32_t code) noexcept
{
	switch (code) {
		case 1:  return Elv::Io::SeekOrigin::CUR;
		case 2:  return Elv::Io::SeekOrigin::END;
		default: return Elv::Io::SeekOrigin::SET;
	}
}

WasmIoContext& requireIoContext(WASM::VMContext* ctx)
{
	if (ctx == nullptr || ctx->hostData == nullptr) {
		WASM::trap(WASM::TrapKind::Internal, "mh_io: missing WasmIoContext in VMContext::hostData");
	}
	return *static_cast<WasmIoContext*>(ctx->hostData);
}

std::span<std::byte> guestMemorySpan(WASM::VMContext* ctx, std::int32_t ptr, std::int32_t len)
{
	if (ctx == nullptr || ctx->memoryCount == 0 || ctx->memories == nullptr || ctx->memories[0] == nullptr) {
		WASM::trap(WASM::TrapKind::OutOfBoundsMemoryAccess, "mh_io: guest memory 0 is unavailable");
	}
	if (ptr < 0 || len < 0) {
		WASM::trap(WASM::TrapKind::OutOfBoundsMemoryAccess, "mh_io: negative memory offset or length");
	}
	const WASM::LinearMemory* mem = ctx->memories[0];
	const std::uint64_t up = static_cast<std::uint64_t>(static_cast<std::uint32_t>(ptr));
	const std::uint64_t ul = static_cast<std::uint64_t>(static_cast<std::uint32_t>(len));
	if (up > mem->memorySize || ul > mem->memorySize - up) {
		WASM::trap(WASM::TrapKind::OutOfBoundsMemoryAccess, "mh_io: guest memory range out of bounds");
	}
	return std::span<std::byte>(reinterpret_cast<std::byte*>(mem->memoryBase) + up,
								static_cast<std::size_t>(ul));
}

std::string readGuestPath(WASM::VMContext* ctx, std::int32_t ptr, std::int32_t len)
{
	const auto span = guestMemorySpan(ctx, ptr, len);
	std::string path(reinterpret_cast<const char*>(span.data()), span.size());
	Binary::validateSandboxPath(path);
	return path;
}

Elv::Util::Endian endianFromFlag(std::int32_t bigEndian) noexcept
{
	return bigEndian != 0 ? Elv::Util::Endian::Big : Elv::Util::Endian::Little;
}

// ─── Native import thunks ────────────────────────────────────────────────────

std::int32_t ioExists(WASM::VMContext* ctx, std::int32_t ptr, std::int32_t len)
{
	WasmIoContext& io = requireIoContext(ctx);
	const std::string path = readGuestPath(ctx, ptr, len);
	return io.physfs()->exists(path.c_str()) ? 1 : 0;
}

std::int32_t ioIsFile(WASM::VMContext* ctx, std::int32_t ptr, std::int32_t len)
{
	WasmIoContext& io = requireIoContext(ctx);
	const std::string path = readGuestPath(ctx, ptr, len);
	return io.physfs()->isFile(path.c_str()) ? 1 : 0;
}

std::int32_t ioIsDir(WASM::VMContext* ctx, std::int32_t ptr, std::int32_t len)
{
	WasmIoContext& io = requireIoContext(ctx);
	const std::string path = readGuestPath(ctx, ptr, len);
	return io.physfs()->isDirectory(path.c_str()) ? 1 : 0;
}

std::int32_t ioOpen(WASM::VMContext* ctx, std::int32_t ptr, std::int32_t len, std::int32_t mode)
{
	WasmIoContext& io = requireIoContext(ctx);
	const std::string path = readGuestPath(ctx, ptr, len);
	return io.openHandle(path, mode);
}

std::int32_t ioClose(WASM::VMContext* ctx, std::int32_t handle)
{
	return requireIoContext(ctx).closeHandle(handle);
}

std::int64_t ioSize(WASM::VMContext* ctx, std::int32_t handle)
{
	return static_cast<std::int64_t>(requireIoContext(ctx).requireHandle(handle).size());
}

std::int64_t ioTell(WASM::VMContext* ctx, std::int32_t handle)
{
	return static_cast<std::int64_t>(requireIoContext(ctx).requireHandle(handle).tell());
}

std::int64_t ioSeek(WASM::VMContext* ctx, std::int32_t handle, std::int64_t offset, std::int32_t origin)
{
	Elv::Io::Device& dev = requireIoContext(ctx).requireHandle(handle);
	if (dev.seek(static_cast<long>(offset), originFromCode(origin)) != 0) {
		WASM::trap(WASM::TrapKind::Internal, "mh_io: seek offset rejected by PhysFS device");
	}
	return static_cast<std::int64_t>(dev.tell());
}

std::int32_t ioFlush(WASM::VMContext* ctx, std::int32_t handle)
{
	return requireIoContext(ctx).requireHandle(handle).flush() ? 1 : 0;
}

std::int32_t ioRead(WASM::VMContext* ctx, std::int32_t handle, std::int32_t dstPtr, std::int32_t len)
{
	Elv::Io::Device& dev = requireIoContext(ctx).requireHandle(handle);
	const auto dst = guestMemorySpan(ctx, dstPtr, len);
	if (dst.empty()) return 0;
	return static_cast<std::int32_t>(dev.read(dst.data(), 1, dst.size()));
}

std::int32_t ioWrite(WASM::VMContext* ctx, std::int32_t handle, std::int32_t srcPtr, std::int32_t len)
{
	Elv::Io::Device& dev = requireIoContext(ctx).requireHandle(handle);
	const auto src = guestMemorySpan(ctx, srcPtr, len);
	if (src.empty()) return 0;
	return static_cast<std::int32_t>(dev.write(src.data(), 1, src.size()));
}

std::int32_t ioReadInt32(WASM::VMContext* ctx, std::int32_t handle, std::int32_t bigEndian)
{
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	return stream.readInt32();
}

std::int64_t ioReadInt64(WASM::VMContext* ctx, std::int32_t handle, std::int32_t bigEndian)
{
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	return stream.readInt64();
}

float ioReadFloat32(WASM::VMContext* ctx, std::int32_t handle, std::int32_t bigEndian)
{
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	return stream.readFloat32();
}

double ioReadFloat64(WASM::VMContext* ctx, std::int32_t handle, std::int32_t bigEndian)
{
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	return stream.readFloat64();
}

std::int32_t ioWriteInt32(WASM::VMContext* ctx, std::int32_t handle, std::int32_t value, std::int32_t bigEndian)
{
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	stream.writeInt32(value);
	return 4;
}

std::int32_t ioWriteInt64(WASM::VMContext* ctx, std::int32_t handle, std::int64_t value, std::int32_t bigEndian)
{
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	stream.writeInt64(value);
	return 8;
}

std::int32_t ioWriteFloat32(WASM::VMContext* ctx, std::int32_t handle, float value, std::int32_t bigEndian)
{
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	stream.writeFloat32(value);
	return 4;
}

std::int32_t ioWriteFloat64(WASM::VMContext* ctx, std::int32_t handle, double value, std::int32_t bigEndian)
{
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	stream.writeFloat64(value);
	return 8;
}

std::int32_t ioReadBatch(WASM::VMContext* ctx, std::int32_t handle, std::int32_t kindCode,
						 std::int32_t count, std::int32_t dstPtr, std::int32_t bigEndian)
{
	if (count < 0 || kindCode < 0 || kindCode > static_cast<std::int32_t>(Binary::ScalarKind::Float64)) {
		WASM::trap(WASM::TrapKind::Internal, "mh_io: invalid read_batch scalar kind or count");
	}
	const auto kind = static_cast<Binary::ScalarKind>(kindCode);
	const std::size_t byteLen = static_cast<std::size_t>(count) * Binary::scalarByteWidth(kind);
	const auto dst = guestMemorySpan(ctx, dstPtr, static_cast<std::int32_t>(byteLen));
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	stream.readScalarBatchBytes(kind, static_cast<std::size_t>(count), dst, endianFromFlag(bigEndian));
	return static_cast<std::int32_t>(byteLen);
}

std::int32_t ioWriteBatch(WASM::VMContext* ctx, std::int32_t handle, std::int32_t kindCode,
						  std::int32_t count, std::int32_t srcPtr, std::int32_t bigEndian)
{
	if (count < 0 || kindCode < 0 || kindCode > static_cast<std::int32_t>(Binary::ScalarKind::Float64)) {
		WASM::trap(WASM::TrapKind::Internal, "mh_io: invalid write_batch scalar kind or count");
	}
	const auto kind = static_cast<Binary::ScalarKind>(kindCode);
	const std::size_t byteLen = static_cast<std::size_t>(count) * Binary::scalarByteWidth(kind);
	const auto src = guestMemorySpan(ctx, srcPtr, static_cast<std::int32_t>(byteLen));
	Binary::BinaryStream stream(requireIoContext(ctx).requireHandle(handle), endianFromFlag(bigEndian));
	stream.writeScalarBatchBytes(kind, static_cast<std::size_t>(count), src, endianFromFlag(bigEndian));
	return static_cast<std::int32_t>(byteLen);
}

} // namespace

WasmIoContext::WasmIoContext(Elv::Io::System* io)
	: physfs_(Binary::requirePhysFs(io))
{
}

std::int32_t WasmIoContext::openHandle(std::string_view path, std::int32_t modeCode)
{
	Binary::validateSandboxPath(path);
	const std::string pathStr(path);
	Elv::Io::sDevice dev = physfs_->openShared(pathStr.c_str(), modeFromCode(modeCode),
											   std::pmr::get_default_resource());
	if (!dev || !dev->isValid()) {
		return -1;
	}
	const std::int32_t handle = nextHandle_++;
	handles_.emplace(handle, std::move(dev));
	return handle;
}

std::int32_t WasmIoContext::closeHandle(std::int32_t handle) noexcept
{
	auto it = handles_.find(handle);
	if (it == handles_.end()) {
		return 0;
	}
	handles_.erase(it);
	return 1;
}

Elv::Io::Device& WasmIoContext::requireHandle(std::int32_t handle)
{
	auto it = handles_.find(handle);
	if (it == handles_.end() || !it->second || !it->second->isValid()) {
		throw std::invalid_argument("mh_io: invalid or closed PhysFS file handle");
	}
	return *it->second;
}

void WasmIoContext::closeAll() noexcept
{
	handles_.clear();
}

std::int32_t WasmIoContext::registerSchema(Binary::SchemaType schema)
{
	const std::int32_t id = nextSchemaId_++;
	schemas_.emplace(id, std::move(schema));
	return id;
}

const Binary::SchemaType* WasmIoContext::findSchema(std::int32_t schemaId) const noexcept
{
	auto it = schemas_.find(schemaId);
	return it != schemas_.end() ? &it->second : nullptr;
}

void registerPhysFsIoImports(WASM::ImportRegistrar& registrar, std::string_view moduleName)
{
	registrar.registerFunction(moduleName, "exists",        WASM::nativeImport<&ioExists>());
	registrar.registerFunction(moduleName, "is_file",       WASM::nativeImport<&ioIsFile>());
	registrar.registerFunction(moduleName, "is_dir",        WASM::nativeImport<&ioIsDir>());
	registrar.registerFunction(moduleName, "open",          WASM::nativeImport<&ioOpen>());
	registrar.registerFunction(moduleName, "close",         WASM::nativeImport<&ioClose>());
	registrar.registerFunction(moduleName, "size",          WASM::nativeImport<&ioSize>());
	registrar.registerFunction(moduleName, "tell",          WASM::nativeImport<&ioTell>());
	registrar.registerFunction(moduleName, "seek",          WASM::nativeImport<&ioSeek>());
	registrar.registerFunction(moduleName, "flush",         WASM::nativeImport<&ioFlush>());
	registrar.registerFunction(moduleName, "read",          WASM::nativeImport<&ioRead>());
	registrar.registerFunction(moduleName, "write",         WASM::nativeImport<&ioWrite>());
	registrar.registerFunction(moduleName, "read_i32",      WASM::nativeImport<&ioReadInt32>());
	registrar.registerFunction(moduleName, "read_i64",      WASM::nativeImport<&ioReadInt64>());
	registrar.registerFunction(moduleName, "read_f32",      WASM::nativeImport<&ioReadFloat32>());
	registrar.registerFunction(moduleName, "read_f64",      WASM::nativeImport<&ioReadFloat64>());
	registrar.registerFunction(moduleName, "write_i32",     WASM::nativeImport<&ioWriteInt32>());
	registrar.registerFunction(moduleName, "write_i64",     WASM::nativeImport<&ioWriteInt64>());
	registrar.registerFunction(moduleName, "write_f32",     WASM::nativeImport<&ioWriteFloat32>());
	registrar.registerFunction(moduleName, "write_f64",     WASM::nativeImport<&ioWriteFloat64>());
	registrar.registerFunction(moduleName, "read_batch",    WASM::nativeImport<&ioReadBatch>());
	registrar.registerFunction(moduleName, "write_batch",   WASM::nativeImport<&ioWriteBatch>());
}

} // namespace Mh::Scripting::Wasm
