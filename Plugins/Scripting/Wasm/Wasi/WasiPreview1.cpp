#include <Scripting/Wasm/Wasi/WasiPreview1.hpp>

#include "wasi/wasi_preview1_generated.hpp"

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Platform/EuphEventPollerFactory.hpp>
#include <WasmBase/WasmMemory.hpp>
#include <WasmBase/WasmNativeImport.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>
#include <WasmBase/WasmTrap.hpp>
#include <WasmBase/WasmVMContext.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Mh::Scripting::Wasm {

namespace {

constexpr std::int32_t kEsSuccess = 0;
constexpr std::int32_t kEsBadf = 8;
constexpr std::int32_t kEsFault = 21;
constexpr std::int32_t kEsInval = 28;
constexpr std::int32_t kEsIo = 29;
constexpr std::int32_t kEsNoent = 44;
constexpr std::int32_t kEsNosys = 52;
constexpr std::int32_t kEsNotsock = 57;
constexpr std::int32_t kEsNotsup = 58;
constexpr std::int32_t kEsNotty = 59;
constexpr std::int32_t kEsOverflow = 61;

constexpr std::uint8_t kFiletypeUnknown = 0;
constexpr std::uint8_t kFiletypeCharDevice = 2;
constexpr std::uint8_t kFiletypeDirectory = 3;
constexpr std::uint8_t kFiletypeRegular = 4;
constexpr std::uint8_t kFiletypeSocketDgram = 5;
constexpr std::uint8_t kFiletypeSocketStream = 6;
constexpr std::uint8_t kFiletypeSymlink = 7;

constexpr std::uint16_t kFdFlagAppend = 1u << 0;
constexpr std::uint16_t kOFlagCreat = 1u << 0;
constexpr std::uint16_t kOFlagDirectory = 1u << 1;
constexpr std::uint16_t kOFlagExcl = 1u << 2;
constexpr std::uint16_t kOFlagTrunc = 1u << 3;

constexpr std::uint64_t kRightFdRead = 1ull << 1;
constexpr std::uint64_t kRightFdWrite = 1ull << 6;

WasiPreview1Context* contextOf(WASM::VMContext* vm) noexcept
{
	if (vm == nullptr || vm->hostData == nullptr) {
		return nullptr;
	}
	return static_cast<WasiPreview1Context*>(vm->hostData);
}

WASM::LinearMemory* guestMemory(WASM::VMContext* vm) noexcept
{
	if (vm == nullptr || vm->memoryCount == 0 || vm->memories == nullptr
		|| vm->memories[0] == nullptr || vm->memories[0]->memoryBase == nullptr) {
		return nullptr;
	}
	return vm->memories[0];
}

bool checkRange(WASM::LinearMemory* mem, std::uint32_t offset, std::uint32_t len) noexcept
{
	if (mem == nullptr) {
		return false;
	}
	const std::uint64_t total = static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(len);
	return total <= static_cast<std::uint64_t>(mem->memorySize);
}

bool readBytes(WASM::LinearMemory* mem, std::uint32_t offset, std::span<std::byte> out) noexcept
{
	if (!checkRange(mem, offset, static_cast<std::uint32_t>(out.size()))) {
		return false;
	}
	if (!out.empty()) {
		std::memcpy(out.data(), mem->memoryBase + offset, out.size());
	}
	return true;
}

bool writeBytes(WASM::LinearMemory* mem, std::uint32_t offset, std::span<const std::byte> data) noexcept
{
	if (!checkRange(mem, offset, static_cast<std::uint32_t>(data.size()))) {
		return false;
	}
	if (!data.empty()) {
		std::memcpy(mem->memoryBase + offset, data.data(), data.size());
	}
	return true;
}

bool loadGuestU32(WASM::LinearMemory* mem, std::uint32_t offset, std::uint32_t& out) noexcept
{
	std::array<std::byte, 4> buf {};
	if (!readBytes(mem, offset, buf)) {
		return false;
	}
	Euph::Io::ConstBufferDevice dev(buf);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);
	stream >> out;
	return true;
}

bool storeGuestU32(WASM::LinearMemory* mem, std::uint32_t offset, std::uint32_t value) noexcept
{
	std::array<std::byte, 4> buf {};
	Euph::Io::StaticBufferWrapper dev(buf.data(), buf.size());
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> stream(dev);
	stream << value;
	return writeBytes(mem, offset, buf);
}

bool storeGuestU64(WASM::LinearMemory* mem, std::uint32_t offset, std::uint64_t value) noexcept
{
	std::array<std::byte, 8> buf {};
	Euph::Io::StaticBufferWrapper dev(buf.data(), buf.size());
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> stream(dev);
	stream << value;
	return writeBytes(mem, offset, buf);
}

bool readString(WASM::LinearMemory* mem, std::uint32_t ptr, std::uint32_t len, std::string& out)
{
	if (!checkRange(mem, ptr, len)) {
		return false;
	}
	out.assign(reinterpret_cast<const char*>(mem->memoryBase + ptr), len);
	return true;
}

std::uint8_t preview1Filetype(WasiFileStat::Type type) noexcept
{
	switch (type) {
	case WasiFileStat::Type::CharacterDevice: return kFiletypeCharDevice;
	case WasiFileStat::Type::Directory: return kFiletypeDirectory;
	case WasiFileStat::Type::RegularFile: return kFiletypeRegular;
	case WasiFileStat::Type::Socket: return kFiletypeSocketStream;
	case WasiFileStat::Type::Symlink: return kFiletypeSymlink;
	default: return kFiletypeUnknown;
	}
}

bool writeFilestat(WASM::LinearMemory* mem, std::uint32_t dst, const WasiFileStat& st) noexcept
{
	// WASI Preview 1 filestat: 64 bytes (dev u64, ino u64, filetype u8 + 7 pad, nlink u64, size u64, atim u64, mtim u64, ctim u64).
	std::array<std::byte, 64> buf {};
	Euph::Io::StaticBufferWrapper dev(buf.data(), buf.size());
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> stream(dev);
	const std::uint64_t devId = 1ull;
	const std::array<std::byte, 7> pad {};
	const std::uint64_t atimNs = static_cast<std::uint64_t>(std::max<std::int64_t>(0, st.accessTimeSec)) * 1'000'000'000ull;
	const std::uint64_t mtimNs = static_cast<std::uint64_t>(std::max<std::int64_t>(0, st.modTimeSec)) * 1'000'000'000ull;
	const std::uint64_t ctimNs = static_cast<std::uint64_t>(std::max<std::int64_t>(0, st.createTimeSec)) * 1'000'000'000ull;
	stream << devId << st.inode << preview1Filetype(st.type) << pad
		   << st.linkCount << st.size << atimNs << mtimNs << ctimNs;
	return writeBytes(mem, dst, buf);
}

bool writeFdstat(WASM::LinearMemory* mem, std::uint32_t dst,
				 std::uint8_t filetype, std::uint16_t fdFlags,
				 std::uint64_t rightsBase, std::uint64_t rightsInheriting) noexcept
{
	// WASI Preview 1 fdstat: 24 bytes (filetype u8, pad u8, flags u16, pad u32, rights_base u64, rights_inheriting u64).
	std::array<std::byte, 24> buf {};
	Euph::Io::StaticBufferWrapper dev(buf.data(), buf.size());
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> stream(dev);
	const std::uint8_t pad1 = 0;
	const std::uint32_t pad4 = 0;
	stream << filetype << pad1 << fdFlags << pad4 << rightsBase << rightsInheriting;
	return writeBytes(mem, dst, buf);
}

bool readIovec(WASM::LinearMemory* mem, std::uint32_t iovsPtr, std::uint32_t index,
			   std::uint32_t& bufPtr, std::uint32_t& bufLen) noexcept
{
	std::array<std::byte, 8> raw {};
	if (!readBytes(mem, iovsPtr + index * 8u, raw)) {
		return false;
	}
	Euph::Io::ConstBufferDevice dev(raw);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);
	stream >> bufPtr >> bufLen;
	return checkRange(mem, bufPtr, bufLen);
}

std::int32_t writeStringList(WASM::LinearMemory* mem, std::uint32_t ptrTable,
							 std::uint32_t bufPtr, const std::vector<std::string>& items) noexcept
{
	std::uint32_t cursor = bufPtr;
	for (std::size_t i = 0; i < items.size(); ++i) {
		if (!storeGuestU32(mem, ptrTable + static_cast<std::uint32_t>(i * 4u), cursor)) {
			return kEsFault;
		}
		const auto bytes = std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(items[i].data()), items[i].size());
		if (!writeBytes(mem, cursor, bytes)) {
			return kEsFault;
		}
		cursor += static_cast<std::uint32_t>(items[i].size());
		const std::byte nul { 0 };
		if (!writeBytes(mem, cursor, std::span<const std::byte>(&nul, 1))) {
			return kEsFault;
		}
		++cursor;
	}
	return kEsSuccess;
}

} // namespace

// ---------------------------------------------------------------------------
// WasiPreview1Context
// ---------------------------------------------------------------------------

WasiPreview1Context::WasiPreview1Context(WasiHostCore& core)
	: core_(core)
{
	FdEntry in {};
	in.kind = FdKind::Stdin;
	in.rightsBase = kRightFdRead;
	fds_.emplace(0, std::move(in));

	FdEntry out {};
	out.kind = FdKind::Stdout;
	out.rightsBase = kRightFdWrite;
	fds_.emplace(1, std::move(out));

	FdEntry err {};
	err.kind = FdKind::Stderr;
	err.rightsBase = kRightFdWrite;
	fds_.emplace(2, std::move(err));

	for (std::size_t i = 0; i < core_.preopens().size(); ++i) {
		auto opened = core_.openPreopen(i);
		if (!opened.ok()) {
			continue;
		}
		FdEntry pre {};
		pre.kind = FdKind::Preopen;
		pre.preopenIndex = i;
		pre.file = std::move(opened.value);
		fds_.emplace(nextFd_++, std::move(pre));
	}
}

WasiPreview1Context::~WasiPreview1Context()
{
	closeAll();
}

WasiPreview1Context::FdEntry* WasiPreview1Context::findFd(std::int32_t fd)
{
	const auto it = fds_.find(fd);
	return it == fds_.end() ? nullptr : &it->second;
}

const WasiPreview1Context::FdEntry* WasiPreview1Context::findFd(std::int32_t fd) const
{
	const auto it = fds_.find(fd);
	return it == fds_.end() ? nullptr : &it->second;
}

std::int32_t WasiPreview1Context::allocateFd(FdEntry entry)
{
	const std::int32_t fd = nextFd_++;
	fds_.emplace(fd, std::move(entry));
	return fd;
}

WasiError WasiPreview1Context::closeFd(std::int32_t fd)
{
	const auto it = fds_.find(fd);
	if (it == fds_.end()) {
		return WasiError::BadDescriptor;
	}
	WasiError err = WasiError::Success;
	if (it->second.file) {
		err = core_.closeFile(*it->second.file).error;
	}
	if (it->second.socket) {
		core_.closeSocket(*it->second.socket);
	}
	fds_.erase(it);
	return err;
}

WasiError WasiPreview1Context::renumberFd(std::int32_t from, std::int32_t to)
{
	auto fromIt = fds_.find(from);
	if (fromIt == fds_.end()) {
		return WasiError::BadDescriptor;
	}
	if (from == to) {
		return WasiError::Success;
	}
	(void)closeFd(to);
	fds_.emplace(to, std::move(fromIt->second));
	fds_.erase(fromIt);
	return WasiError::Success;
}

std::int32_t WasiPreview1Context::insertSocket(std::shared_ptr<WasiOpenSocket> sock)
{
	FdEntry entry {};
	entry.kind = FdKind::Socket;
	entry.socket = std::move(sock);
	return allocateFd(std::move(entry));
}

void WasiPreview1Context::closeAll()
{
	for (auto& [fd, entry] : fds_) {
		(void)fd;
		if (entry.file) {
			(void)core_.closeFile(*entry.file);
		}
		if (entry.socket) {
			core_.closeSocket(*entry.socket);
		}
	}
	fds_.clear();
}

void registerWasiPreview1(WASM::RegistryImportResolver& resolver)
{
	(void)::wasmjit_wasi_snapshot_preview1_register_imports(resolver);
}

} // namespace Mh::Scripting::Wasm

// ---------------------------------------------------------------------------
// Generated extern "C" Preview 1 implementations
// ---------------------------------------------------------------------------

using namespace Mh::Scripting::Wasm;

extern "C" {

int32_t wasmjit_wasi_snapshot_preview1_args_get(
	WASM::VMContext* context, int32_t argv, int32_t argv_buf)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	return writeStringList(mem, static_cast<std::uint32_t>(argv),
						   static_cast<std::uint32_t>(argv_buf), ctx->core().args());
}

int32_t wasmjit_wasi_snapshot_preview1_args_sizes_get(
	WASM::VMContext* context, int32_t retptr0, int32_t retptr1)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	const auto& args = ctx->core().args();
	std::uint32_t bytes = 0;
	for (const auto& a : args) bytes += static_cast<std::uint32_t>(a.size() + 1u);
	if (!storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), static_cast<std::uint32_t>(args.size()))
		|| !storeGuestU32(mem, static_cast<std::uint32_t>(retptr1), bytes)) {
		return kEsFault;
	}
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_environ_get(
	WASM::VMContext* context, int32_t environ, int32_t environ_buf)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	std::vector<std::string> formatted;
	formatted.reserve(ctx->core().env().size());
	for (const auto& [k, v] : ctx->core().env()) {
		formatted.push_back(k + "=" + v);
	}
	return writeStringList(mem, static_cast<std::uint32_t>(environ),
						   static_cast<std::uint32_t>(environ_buf), formatted);
}

int32_t wasmjit_wasi_snapshot_preview1_environ_sizes_get(
	WASM::VMContext* context, int32_t retptr0, int32_t retptr1)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	const auto& env = ctx->core().env();
	std::uint32_t bytes = 0;
	for (const auto& [k, v] : env) bytes += static_cast<std::uint32_t>(k.size() + 1u + v.size() + 1u);
	if (!storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), static_cast<std::uint32_t>(env.size()))
		|| !storeGuestU32(mem, static_cast<std::uint32_t>(retptr1), bytes)) {
		return kEsFault;
	}
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_clock_res_get(
	WASM::VMContext* context, int32_t id, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	std::uint64_t res = 1000ull;
	if (id == 0) res = ctx->core().wallClockResolution().second;
	else if (id == 1) res = ctx->core().monotonicResolutionNs();
	else if (id != 2 && id != 3) return kEsInval;
	return storeGuestU64(mem, static_cast<std::uint32_t>(retptr0), res) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_clock_time_get(
	WASM::VMContext* context, int32_t id, int64_t precision, int32_t retptr0)
{
	(void)precision;
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	std::uint64_t ns = 0;
	if (id == 0) {
		const auto [sec, nsec] = ctx->core().wallClockNow();
		ns = sec * 1'000'000'000ull + nsec;
	} else if (id == 1 || id == 2 || id == 3) {
		ns = ctx->core().monotonicNowNs();
	} else {
		return kEsInval;
	}
	return storeGuestU64(mem, static_cast<std::uint32_t>(retptr0), ns) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_advise(
	WASM::VMContext* context, int32_t fd, int64_t offset, int64_t len, int32_t advice)
{
	(void)offset; (void)len; (void)advice;
	auto* ctx = contextOf(context);
	if (ctx == nullptr || ctx->findFd(fd) == nullptr) return kEsBadf;
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_allocate(
	WASM::VMContext* context, int32_t fd, int64_t offset, int64_t len)
{
	auto* ctx = contextOf(context);
	if (ctx == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	if (offset < 0 || len < 0) return kEsInval;
	const auto st = ctx->core().statFile(*entry->file);
	if (!st.ok()) return WasiHostCore::toPreview1Errno(st.error);
	const std::uint64_t target = static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(len);
	if (target > st.value.size) {
		return WasiHostCore::toPreview1Errno(ctx->core().setFileSize(*entry->file, target).error);
	}
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_close(WASM::VMContext* context, int32_t fd)
{
	auto* ctx = contextOf(context);
	if (ctx == nullptr) return kEsBadf;
	return WasiHostCore::toPreview1Errno(ctx->closeFd(fd));
}

int32_t wasmjit_wasi_snapshot_preview1_fd_datasync(WASM::VMContext* context, int32_t fd)
{
	auto* ctx = contextOf(context);
	if (ctx == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr) return kEsBadf;
	if (entry->file) return WasiHostCore::toPreview1Errno(ctx->core().flushFile(*entry->file).error);
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_fdstat_get(
	WASM::VMContext* context, int32_t fd, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr) return kEsBadf;
	std::uint8_t ft = kFiletypeUnknown;
	if (entry->kind == WasiPreview1Context::FdKind::Stdin
		|| entry->kind == WasiPreview1Context::FdKind::Stdout
		|| entry->kind == WasiPreview1Context::FdKind::Stderr) {
		ft = kFiletypeCharDevice;
	} else if (entry->kind == WasiPreview1Context::FdKind::Preopen) {
		ft = kFiletypeDirectory;
	} else if (entry->kind == WasiPreview1Context::FdKind::Socket && entry->socket) {
		ft = entry->socket->type == Euph::Io::SocketType::UDP
			? kFiletypeSocketDgram : kFiletypeSocketStream;
	} else if (entry->file) {
		ft = entry->file->isDirectory ? kFiletypeDirectory : kFiletypeRegular;
	}
	return writeFdstat(mem, static_cast<std::uint32_t>(retptr0), ft, entry->fdFlags,
					   entry->rightsBase, entry->rightsInheriting) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_fdstat_set_flags(
	WASM::VMContext* context, int32_t fd, int32_t flags)
{
	auto* ctx = contextOf(context);
	if (ctx == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr) return kEsBadf;
	entry->fdFlags = static_cast<std::uint16_t>(flags);
	if (entry->file) {
		entry->file->append = (flags & kFdFlagAppend) != 0;
	}
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_fdstat_set_rights(
	WASM::VMContext* context, int32_t fd, int64_t fs_rights_base, int64_t fs_rights_inheriting)
{
	auto* ctx = contextOf(context);
	if (ctx == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr) return kEsBadf;
	entry->rightsBase &= static_cast<std::uint64_t>(fs_rights_base);
	entry->rightsInheriting &= static_cast<std::uint64_t>(fs_rights_inheriting);
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_filestat_get(
	WASM::VMContext* context, int32_t fd, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr) return kEsBadf;
	if (entry->kind == WasiPreview1Context::FdKind::Stdin
		|| entry->kind == WasiPreview1Context::FdKind::Stdout
		|| entry->kind == WasiPreview1Context::FdKind::Stderr) {
		WasiFileStat st {};
		st.type = WasiFileStat::Type::CharacterDevice;
		return writeFilestat(mem, static_cast<std::uint32_t>(retptr0), st) ? kEsSuccess : kEsFault;
	}
	if (entry->kind == WasiPreview1Context::FdKind::Socket) {
		WasiFileStat st {};
		st.type = WasiFileStat::Type::Socket;
		return writeFilestat(mem, static_cast<std::uint32_t>(retptr0), st) ? kEsSuccess : kEsFault;
	}
	if (!entry->file) return kEsBadf;
	const auto res = ctx->core().statFile(*entry->file);
	if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
	return writeFilestat(mem, static_cast<std::uint32_t>(retptr0), res.value) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_filestat_set_size(
	WASM::VMContext* context, int32_t fd, int64_t size)
{
	auto* ctx = contextOf(context);
	if (ctx == nullptr || size < 0) return kEsInval;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	return WasiHostCore::toPreview1Errno(
		ctx->core().setFileSize(*entry->file, static_cast<std::uint64_t>(size)).error);
}

int32_t wasmjit_wasi_snapshot_preview1_fd_filestat_set_times(
	WASM::VMContext* context, int32_t fd, int64_t atim, int64_t mtim, int32_t fst_flags)
{
	(void)atim; (void)mtim; (void)fst_flags;
	auto* ctx = contextOf(context);
	if (ctx == nullptr || ctx->findFd(fd) == nullptr) return kEsBadf;
	return kEsNotsup;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_pread(
	WASM::VMContext* context, int32_t fd, int32_t iovs_ptr, int32_t iovs_len,
	int64_t offset, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr || offset < 0) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	std::uint64_t cur = static_cast<std::uint64_t>(offset);
	std::uint32_t total = 0;
	for (int32_t i = 0; i < iovs_len; ++i) {
		std::uint32_t ptr = 0, len = 0;
		if (!readIovec(mem, static_cast<std::uint32_t>(iovs_ptr), static_cast<std::uint32_t>(i), ptr, len)) {
			return kEsFault;
		}
		auto dst = std::span<std::byte>(reinterpret_cast<std::byte*>(mem->memoryBase + ptr), len);
		const auto res = ctx->core().preadFile(*entry->file, dst, cur);
		if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
		total += static_cast<std::uint32_t>(res.value);
		cur += res.value;
		if (res.value < len) break;
	}
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), total) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_prestat_get(
	WASM::VMContext* context, int32_t fd, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || entry->kind != WasiPreview1Context::FdKind::Preopen) {
		return kEsBadf;
	}
	const auto& pre = ctx->core().preopens()[entry->preopenIndex];
	std::array<std::byte, 8> buf {};
	Euph::Io::StaticBufferWrapper dev(buf.data(), buf.size());
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> stream(dev);
	const std::uint32_t tag = 0u; // __WASI_PREOPENTYPE_DIR
	const std::uint32_t nameLen = static_cast<std::uint32_t>(pre.guestPath.size());
	stream << tag << nameLen;
	return writeBytes(mem, static_cast<std::uint32_t>(retptr0), buf) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_prestat_dir_name(
	WASM::VMContext* context, int32_t fd, int32_t path, int32_t path_len)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || entry->kind != WasiPreview1Context::FdKind::Preopen) {
		return kEsBadf;
	}
	const std::string& guestPath = ctx->core().preopens()[entry->preopenIndex].guestPath;
	if (static_cast<std::uint32_t>(path_len) < guestPath.size()) {
		return kEsOverflow;
	}
	const auto bytes = std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(guestPath.data()), guestPath.size());
	return writeBytes(mem, static_cast<std::uint32_t>(path), bytes) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_pwrite(
	WASM::VMContext* context, int32_t fd, int32_t iovs_ptr, int32_t iovs_len,
	int64_t offset, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr || offset < 0) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	std::uint64_t cur = static_cast<std::uint64_t>(offset);
	std::uint32_t total = 0;
	for (int32_t i = 0; i < iovs_len; ++i) {
		std::uint32_t ptr = 0, len = 0;
		if (!readIovec(mem, static_cast<std::uint32_t>(iovs_ptr), static_cast<std::uint32_t>(i), ptr, len)) {
			return kEsFault;
		}
		auto src = std::span<const std::byte>(reinterpret_cast<const std::byte*>(mem->memoryBase + ptr), len);
		const auto res = ctx->core().pwriteFile(*entry->file, src, cur);
		if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
		total += static_cast<std::uint32_t>(res.value);
		cur += res.value;
	}
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), total) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_read(
	WASM::VMContext* context, int32_t fd, int32_t iovs_ptr, int32_t iovs_len, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr) return kEsBadf;
	std::uint32_t total = 0;
	for (int32_t i = 0; i < iovs_len; ++i) {
		std::uint32_t ptr = 0, len = 0;
		if (!readIovec(mem, static_cast<std::uint32_t>(iovs_ptr), static_cast<std::uint32_t>(i), ptr, len)) {
			return kEsFault;
		}
		auto dst = std::span<std::byte>(reinterpret_cast<std::byte*>(mem->memoryBase + ptr), len);
		std::size_t got = 0;
		if (entry->kind == WasiPreview1Context::FdKind::Stdin) {
			const auto res = ctx->core().readStdin(dst);
			if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
			got = res.value;
		} else if (entry->kind == WasiPreview1Context::FdKind::Socket && entry->socket) {
			const auto res = ctx->core().recvSocket(*entry->socket, dst);
			if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
			got = res.value;
		} else if (entry->file) {
			const auto res = ctx->core().readFile(*entry->file, dst);
			if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
			got = res.value;
		} else {
			return kEsBadf;
		}
		total += static_cast<std::uint32_t>(got);
		if (got < len) break;
	}
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), total) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_readdir(
	WASM::VMContext* context, int32_t fd, int32_t buf, int32_t buf_len,
	int64_t cookie, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr || cookie < 0 || buf_len < 0) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	const auto dirRes = ctx->core().readDirectory(*entry->file);
	if (!dirRes.ok()) return WasiHostCore::toPreview1Errno(dirRes.error);
	if (!checkRange(mem, static_cast<std::uint32_t>(buf), static_cast<std::uint32_t>(buf_len))) {
		return kEsFault;
	}
	std::uint32_t written = 0;
	const std::uint32_t cap = static_cast<std::uint32_t>(buf_len);
	for (std::size_t i = static_cast<std::size_t>(cookie); i < dirRes.value.size(); ++i) {
		const WasiDirEntry& de = dirRes.value[i];
		std::array<std::byte, 24> hdr {};
		Euph::Io::StaticBufferWrapper dev(hdr.data(), hdr.size());
		Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> stream(dev);
		const std::uint64_t nextCookie = static_cast<std::uint64_t>(i + 1u);
		const std::uint64_t ino = WasiHostCore::pathInode(de.name);
		const std::uint32_t nameLen = static_cast<std::uint32_t>(de.name.size());
		const std::array<std::byte, 3> pad {};
		stream << nextCookie << ino << nameLen << preview1Filetype(de.type) << pad;

		const std::uint32_t hdrCopy = std::min<std::uint32_t>(24u, cap - written);
		std::memcpy(mem->memoryBase + static_cast<std::uint32_t>(buf) + written, hdr.data(), hdrCopy);
		written += hdrCopy;
		if (hdrCopy < 24u) break;

		const std::uint32_t nameCopy = std::min<std::uint32_t>(nameLen, cap - written);
		if (nameCopy > 0) {
			std::memcpy(mem->memoryBase + static_cast<std::uint32_t>(buf) + written, de.name.data(), nameCopy);
			written += nameCopy;
		}
		if (nameCopy < nameLen) break;
	}
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), written) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_renumber(
	WASM::VMContext* context, int32_t fd, int32_t to)
{
	auto* ctx = contextOf(context);
	if (ctx == nullptr) return kEsBadf;
	return WasiHostCore::toPreview1Errno(ctx->renumberFd(fd, to));
}

int32_t wasmjit_wasi_snapshot_preview1_fd_seek(
	WASM::VMContext* context, int32_t fd, int64_t offset, int32_t whence, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	const auto res = ctx->core().seekFile(*entry->file, offset, whence);
	if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
	return storeGuestU64(mem, static_cast<std::uint32_t>(retptr0), res.value) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_sync(WASM::VMContext* context, int32_t fd)
{
	return wasmjit_wasi_snapshot_preview1_fd_datasync(context, fd);
}

int32_t wasmjit_wasi_snapshot_preview1_fd_tell(
	WASM::VMContext* context, int32_t fd, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	const auto res = ctx->core().tellFile(*entry->file);
	if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
	return storeGuestU64(mem, static_cast<std::uint32_t>(retptr0), res.value) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_fd_write(
	WASM::VMContext* context, int32_t fd, int32_t iovs_ptr, int32_t iovs_len, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr) return kEsBadf;
	std::uint32_t total = 0;
	for (int32_t i = 0; i < iovs_len; ++i) {
		std::uint32_t ptr = 0, len = 0;
		if (!readIovec(mem, static_cast<std::uint32_t>(iovs_ptr), static_cast<std::uint32_t>(i), ptr, len)) {
			return kEsFault;
		}
		auto src = std::span<const std::byte>(reinterpret_cast<const std::byte*>(mem->memoryBase + ptr), len);
		std::size_t wrote = 0;
		if (entry->kind == WasiPreview1Context::FdKind::Stdout) {
			const auto res = ctx->core().writeStdout(src);
			if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
			wrote = res.value;
		} else if (entry->kind == WasiPreview1Context::FdKind::Stderr) {
			const auto res = ctx->core().writeStderr(src);
			if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
			wrote = res.value;
		} else if (entry->kind == WasiPreview1Context::FdKind::Socket && entry->socket) {
			const auto res = ctx->core().sendSocket(*entry->socket, src);
			if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
			wrote = res.value;
		} else if (entry->file) {
			const auto res = ctx->core().writeFile(*entry->file, src);
			if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
			wrote = res.value;
		} else {
			return kEsBadf;
		}
		total += static_cast<std::uint32_t>(wrote);
	}
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), total) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_path_create_directory(
	WASM::VMContext* context, int32_t fd, int32_t path_ptr, int32_t path_len)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	std::string path;
	if (!readString(mem, static_cast<std::uint32_t>(path_ptr), static_cast<std::uint32_t>(path_len), path)) {
		return kEsFault;
	}
	return WasiHostCore::toPreview1Errno(ctx->core().createDirectoryAt(*entry->file, path).error);
}

int32_t wasmjit_wasi_snapshot_preview1_path_filestat_get(
	WASM::VMContext* context, int32_t fd, int32_t flags,
	int32_t path_ptr, int32_t path_len, int32_t retptr0)
{
	(void)flags;
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	std::string path;
	if (!readString(mem, static_cast<std::uint32_t>(path_ptr), static_cast<std::uint32_t>(path_len), path)) {
		return kEsFault;
	}
	const auto res = ctx->core().statAt(*entry->file, path);
	if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
	return writeFilestat(mem, static_cast<std::uint32_t>(retptr0), res.value) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_path_filestat_set_times(
	WASM::VMContext* context, int32_t fd, int32_t flags, int32_t path_ptr, int32_t path_len,
	int64_t atim, int64_t mtim, int32_t fst_flags)
{
	(void)context; (void)fd; (void)flags; (void)path_ptr; (void)path_len;
	(void)atim; (void)mtim; (void)fst_flags;
	return kEsNotsup;
}

int32_t wasmjit_wasi_snapshot_preview1_path_link(
	WASM::VMContext* context, int32_t old_fd, int32_t old_flags,
	int32_t old_path_ptr, int32_t old_path_len,
	int32_t new_fd, int32_t new_path_ptr, int32_t new_path_len)
{
	(void)context; (void)old_fd; (void)old_flags; (void)old_path_ptr; (void)old_path_len;
	(void)new_fd; (void)new_path_ptr; (void)new_path_len;
	return kEsNotsup;
}

int32_t wasmjit_wasi_snapshot_preview1_path_open(
	WASM::VMContext* context, int32_t fd, int32_t dirflags,
	int32_t path_ptr, int32_t path_len, int32_t oflags,
	int64_t fs_rights_base, int64_t fs_rights_inheriting, int32_t fdflags, int32_t retptr0)
{
	(void)dirflags;
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* base = ctx->findFd(fd);
	if (base == nullptr || !base->file) return kEsBadf;
	std::string path;
	if (!readString(mem, static_cast<std::uint32_t>(path_ptr), static_cast<std::uint32_t>(path_len), path)) {
		return kEsFault;
	}
	WasiOpenOptions opts;
	opts.read = (static_cast<std::uint64_t>(fs_rights_base) & kRightFdRead) != 0;
	opts.write = (static_cast<std::uint64_t>(fs_rights_base) & kRightFdWrite) != 0;
	opts.create = (oflags & kOFlagCreat) != 0;
	opts.directory = (oflags & kOFlagDirectory) != 0;
	opts.exclusive = (oflags & kOFlagExcl) != 0;
	opts.truncate = (oflags & kOFlagTrunc) != 0;
	opts.append = (fdflags & kFdFlagAppend) != 0;
	const auto res = ctx->core().openFile(*base->file, path, opts);
	if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);

	WasiPreview1Context::FdEntry child {};
	child.kind = WasiPreview1Context::FdKind::File;
	child.preopenIndex = res.value->preopenIndex;
	child.rightsBase = static_cast<std::uint64_t>(fs_rights_base);
	child.rightsInheriting = static_cast<std::uint64_t>(fs_rights_inheriting);
	child.fdFlags = static_cast<std::uint16_t>(fdflags);
	child.file = res.value;
	const std::int32_t newFd = ctx->allocateFd(std::move(child));
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), static_cast<std::uint32_t>(newFd))
		? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_path_readlink(
	WASM::VMContext* context, int32_t fd, int32_t path_ptr, int32_t path_len,
	int32_t buf, int32_t buf_len, int32_t retptr0)
{
	(void)context; (void)fd; (void)path_ptr; (void)path_len; (void)buf; (void)buf_len; (void)retptr0;
	return kEsNotsup;
}

int32_t wasmjit_wasi_snapshot_preview1_path_remove_directory(
	WASM::VMContext* context, int32_t fd, int32_t path_ptr, int32_t path_len)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	std::string path;
	if (!readString(mem, static_cast<std::uint32_t>(path_ptr), static_cast<std::uint32_t>(path_len), path)) {
		return kEsFault;
	}
	return WasiHostCore::toPreview1Errno(ctx->core().removeDirectoryAt(*entry->file, path).error);
}

int32_t wasmjit_wasi_snapshot_preview1_path_rename(
	WASM::VMContext* context, int32_t fd, int32_t old_path_ptr, int32_t old_path_len,
	int32_t new_fd, int32_t new_path_ptr, int32_t new_path_len)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* oldDir = ctx->findFd(fd);
	auto* newDir = ctx->findFd(new_fd);
	if (oldDir == nullptr || !oldDir->file || newDir == nullptr || !newDir->file) return kEsBadf;
	std::string oldPath, newPath;
	if (!readString(mem, static_cast<std::uint32_t>(old_path_ptr), static_cast<std::uint32_t>(old_path_len), oldPath)
		|| !readString(mem, static_cast<std::uint32_t>(new_path_ptr), static_cast<std::uint32_t>(new_path_len), newPath)) {
		return kEsFault;
	}
	return WasiHostCore::toPreview1Errno(
		ctx->core().renameAt(*oldDir->file, oldPath, *newDir->file, newPath).error);
}

int32_t wasmjit_wasi_snapshot_preview1_path_symlink(
	WASM::VMContext* context, int32_t old_path_ptr, int32_t old_path_len,
	int32_t fd, int32_t new_path_ptr, int32_t new_path_len)
{
	(void)context; (void)old_path_ptr; (void)old_path_len; (void)fd; (void)new_path_ptr; (void)new_path_len;
	return kEsNotsup;
}

int32_t wasmjit_wasi_snapshot_preview1_path_unlink_file(
	WASM::VMContext* context, int32_t fd, int32_t path_ptr, int32_t path_len)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->file) return kEsBadf;
	std::string path;
	if (!readString(mem, static_cast<std::uint32_t>(path_ptr), static_cast<std::uint32_t>(path_len), path)) {
		return kEsFault;
	}
	return WasiHostCore::toPreview1Errno(ctx->core().unlinkFileAt(*entry->file, path).error);
}

int32_t wasmjit_wasi_snapshot_preview1_poll_oneoff(
	WASM::VMContext* context, int32_t in_ptr, int32_t out_ptr, int32_t nsubscriptions, int32_t retptr0)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr || nsubscriptions < 0) return kEsInval;
	std::uint32_t emitted = 0;
	std::uint64_t minSleepNs = UINT64_MAX;
	bool hasClock = false;
	const std::uint64_t nowMono = ctx->core().monotonicNowNs();
	for (int32_t i = 0; i < nsubscriptions; ++i) {
		std::array<std::byte, 48> sub {};
		if (!readBytes(mem, static_cast<std::uint32_t>(in_ptr + i * 48), sub)) return kEsFault;
		Euph::Io::ConstBufferDevice sdev(sub);
		Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> ss(sdev);
		std::uint64_t userdata = 0;
		std::uint8_t tag = 0;
		std::array<std::byte, 7> pad {};
		ss >> userdata >> tag >> pad;
		if (tag == 0) {
			std::uint32_t clockId = 0, pad4 = 0;
			std::uint64_t timeout = 0, precision = 0;
			std::uint16_t subFlags = 0;
			ss >> clockId >> pad4 >> timeout >> precision >> subFlags;
			hasClock = true;
			const bool abstime = (subFlags & 1u) != 0u;
			std::uint64_t waitNs = timeout;
			if (abstime) {
				const std::uint64_t now = (clockId == 0)
					? (ctx->core().wallClockNow().first * 1'000'000'000ull + ctx->core().wallClockNow().second)
					: nowMono;
				waitNs = timeout > now ? (timeout - now) : 0ull;
			}
			minSleepNs = std::min(minSleepNs, waitNs);
		}
		std::array<std::byte, 32> ev {};
		Euph::Io::StaticBufferWrapper edev(ev.data(), ev.size());
		Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> es(edev);
		const std::uint16_t err = 0;
		const std::uint8_t evPad = 0;
		es << userdata << err << tag << evPad;
		if (!writeBytes(mem, static_cast<std::uint32_t>(out_ptr + emitted * 32), ev)) return kEsFault;
		++emitted;
	}
	if (hasClock && minSleepNs > 0 && minSleepNs != UINT64_MAX) {
		ctx->core().sleepNs(minSleepNs);
	}
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), emitted) ? kEsSuccess : kEsFault;
}

void wasmjit_wasi_snapshot_preview1_proc_exit(WASM::VMContext* context, int32_t rval)
{
	auto* ctx = contextOf(context);
	if (ctx != nullptr) {
		ctx->core().recordExit(rval, true);
	}
	const std::string msg = "wasi proc_exit(" + std::to_string(rval) + ")";
	throw WASM::Trap(WASM::TrapKind::Internal, msg.c_str());
}

int32_t wasmjit_wasi_snapshot_preview1_proc_raise(WASM::VMContext* context, int32_t sig)
{
	(void)context; (void)sig;
	return kEsNosys;
}

int32_t wasmjit_wasi_snapshot_preview1_sched_yield(WASM::VMContext* context)
{
	(void)context;
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_random_get(
	WASM::VMContext* context, int32_t buf, int32_t buf_len)
{
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr || buf_len < 0) return kEsInval;
	if (!checkRange(mem, static_cast<std::uint32_t>(buf), static_cast<std::uint32_t>(buf_len))) {
		return kEsFault;
	}
	auto dst = std::span<std::byte>(
		reinterpret_cast<std::byte*>(mem->memoryBase + static_cast<std::uint32_t>(buf)),
		static_cast<std::size_t>(buf_len));
	ctx->core().fillRandomBytes(dst);
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_sock_accept(
	WASM::VMContext* context, int32_t fd, int32_t flags, int32_t retptr0)
{
	(void)flags;
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->socket) return kEsNotsock;
	const auto accepted = ctx->core().acceptSocket(*entry->socket);
	if (!accepted.ok()) return WasiHostCore::toPreview1Errno(accepted.error);
	const std::int32_t childFd = ctx->insertSocket(accepted.value);
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), static_cast<std::uint32_t>(childFd))
		? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_sock_recv(
	WASM::VMContext* context, int32_t fd, int32_t ri_data_ptr, int32_t ri_data_len,
	int32_t ri_flags, int32_t retptr0, int32_t retptr1)
{
	(void)ri_flags;
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->socket) return kEsNotsock;
	std::uint32_t total = 0;
	for (int32_t i = 0; i < ri_data_len; ++i) {
		std::uint32_t ptr = 0, len = 0;
		if (!readIovec(mem, static_cast<std::uint32_t>(ri_data_ptr), static_cast<std::uint32_t>(i), ptr, len)) {
			return kEsFault;
		}
		auto dst = std::span<std::byte>(reinterpret_cast<std::byte*>(mem->memoryBase + ptr), len);
		const auto res = ctx->core().recvSocket(*entry->socket, dst);
		if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
		total += static_cast<std::uint32_t>(res.value);
		if (res.value < len) break;
	}
	if (!storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), total)
		|| !storeGuestU32(mem, static_cast<std::uint32_t>(retptr1), 0u)) {
		return kEsFault;
	}
	return kEsSuccess;
}

int32_t wasmjit_wasi_snapshot_preview1_sock_send(
	WASM::VMContext* context, int32_t fd, int32_t si_data_ptr, int32_t si_data_len,
	int32_t si_flags, int32_t retptr0)
{
	(void)si_flags;
	auto* ctx = contextOf(context);
	auto* mem = guestMemory(context);
	if (ctx == nullptr || mem == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->socket) return kEsNotsock;
	std::uint32_t total = 0;
	for (int32_t i = 0; i < si_data_len; ++i) {
		std::uint32_t ptr = 0, len = 0;
		if (!readIovec(mem, static_cast<std::uint32_t>(si_data_ptr), static_cast<std::uint32_t>(i), ptr, len)) {
			return kEsFault;
		}
		auto src = std::span<const std::byte>(reinterpret_cast<const std::byte*>(mem->memoryBase + ptr), len);
		const auto res = ctx->core().sendSocket(*entry->socket, src);
		if (!res.ok()) return WasiHostCore::toPreview1Errno(res.error);
		total += static_cast<std::uint32_t>(res.value);
	}
	return storeGuestU32(mem, static_cast<std::uint32_t>(retptr0), total) ? kEsSuccess : kEsFault;
}

int32_t wasmjit_wasi_snapshot_preview1_sock_shutdown(
	WASM::VMContext* context, int32_t fd, int32_t how)
{
	auto* ctx = contextOf(context);
	if (ctx == nullptr) return kEsBadf;
	auto* entry = ctx->findFd(fd);
	if (entry == nullptr || !entry->socket) return kEsNotsock;
	const bool shutRd = (how & 1) != 0;
	const bool shutWr = (how & 2) != 0;
	return WasiHostCore::toPreview1Errno(ctx->core().shutdownSocket(*entry->socket, shutRd, shutWr).error);
}

} // extern "C"

bool wasmjit_wasi_snapshot_preview1_register_imports(WASM::RegistryImportResolver& registrar)
{
	auto& module = registrar.moduleRegistry("wasi_snapshot_preview1");
	module.registerFunctions({
		{ "args_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_args_get>() },
		{ "args_sizes_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_args_sizes_get>() },
		{ "environ_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_environ_get>() },
		{ "environ_sizes_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_environ_sizes_get>() },
		{ "clock_res_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_clock_res_get>() },
		{ "clock_time_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_clock_time_get>() },
		{ "fd_advise", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_advise>() },
		{ "fd_allocate", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_allocate>() },
		{ "fd_close", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_close>() },
		{ "fd_datasync", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_datasync>() },
		{ "fd_fdstat_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_fdstat_get>() },
		{ "fd_fdstat_set_flags", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_fdstat_set_flags>() },
		{ "fd_fdstat_set_rights", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_fdstat_set_rights>() },
		{ "fd_filestat_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_filestat_get>() },
		{ "fd_filestat_set_size", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_filestat_set_size>() },
		{ "fd_filestat_set_times", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_filestat_set_times>() },
		{ "fd_pread", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_pread>() },
		{ "fd_prestat_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_prestat_get>() },
		{ "fd_prestat_dir_name", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_prestat_dir_name>() },
		{ "fd_pwrite", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_pwrite>() },
		{ "fd_read", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_read>() },
		{ "fd_readdir", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_readdir>() },
		{ "fd_renumber", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_renumber>() },
		{ "fd_seek", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_seek>() },
		{ "fd_sync", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_sync>() },
		{ "fd_tell", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_tell>() },
		{ "fd_write", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_fd_write>() },
		{ "path_create_directory", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_create_directory>() },
		{ "path_filestat_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_filestat_get>() },
		{ "path_filestat_set_times", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_filestat_set_times>() },
		{ "path_link", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_link>() },
		{ "path_open", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_open>() },
		{ "path_readlink", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_readlink>() },
		{ "path_remove_directory", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_remove_directory>() },
		{ "path_rename", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_rename>() },
		{ "path_symlink", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_symlink>() },
		{ "path_unlink_file", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_path_unlink_file>() },
		{ "poll_oneoff", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_poll_oneoff>() },
		{ "proc_exit", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_proc_exit>() },
		{ "proc_raise", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_proc_raise>() },
		{ "sched_yield", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_sched_yield>() },
		{ "random_get", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_random_get>() },
		{ "sock_accept", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_sock_accept>() },
		{ "sock_recv", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_sock_recv>() },
		{ "sock_send", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_sock_send>() },
		{ "sock_shutdown", WASM::nativeImport<&wasmjit_wasi_snapshot_preview1_sock_shutdown>() },
	});
	return true;
}
