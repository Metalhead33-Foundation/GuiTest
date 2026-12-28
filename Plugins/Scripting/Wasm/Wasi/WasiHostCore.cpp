#include <Scripting/Wasm/Wasi/WasiHostCore.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphTlsDevice.hpp>
#include <Euphemy/Net/EuphHttpClient.hpp>
#include <Scripting/Binary/SandboxIoGuard.hpp>
#include <WasmBase/WasmTrap.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <ctime>
#include <thread>

namespace Mh::Scripting::Wasm {

namespace {

std::string normalizeGuestRelPath(std::string_view raw)
{
	std::string cleaned(raw);
	// Reject Windows separators, drive prefixes, and NUL bytes early.
	if (cleaned.find('\0') != std::string::npos
		|| cleaned.find('\\') != std::string::npos
		|| cleaned.find(':') != std::string::npos) {
		return {};
	}
	// Strip leading slashes only when comparing relative to preopen root; callers check absolute escapes.
	return cleaned;
}

std::string joinPhysFs(std::string_view root, std::string_view rel)
{
	std::string out(root);
	while (out.size() > 1 && out.back() == '/') {
		out.pop_back();
	}
	if (out.empty()) {
		out = "/";
	}
	if (rel.empty() || rel == ".") {
		return out;
	}
	if (out != "/") {
		out.push_back('/');
	}
	out.append(rel);
	return out;
}

WasiFileStat::Type convertFileType(PhysFS::FileType ft) noexcept
{
	switch (ft) {
	case PhysFS::FileType::Regular: return WasiFileStat::Type::RegularFile;
	case PhysFS::FileType::Directory: return WasiFileStat::Type::Directory;
	case PhysFS::FileType::Symlink: return WasiFileStat::Type::Symlink;
	default: return WasiFileStat::Type::Unknown;
	}
}

void splitAuthority(std::string_view authority, std::string_view scheme,
					std::string& hostOut, std::uint16_t& portOut)
{
	portOut = Elv::Util::equalsIgnoreCaseAscii(scheme, "https") ? 443 : 80;
	if (!authority.empty() && authority.front() == '[') {
		const std::size_t close = authority.find(']');
		if (close != std::string_view::npos) {
			hostOut = std::string(authority.substr(1, close - 1));
			if (close + 1 < authority.size() && authority[close + 1] == ':') {
				const std::string portText(authority.substr(close + 2));
				const long parsed = std::strtol(portText.c_str(), nullptr, 10);
				if (parsed > 0 && parsed <= 65535) {
					portOut = static_cast<std::uint16_t>(parsed);
				}
			}
			return;
		}
	}
	const std::size_t colon = authority.rfind(':');
	if (colon != std::string_view::npos) {
		hostOut = std::string(authority.substr(0, colon));
		const std::string portText(authority.substr(colon + 1));
		const long parsed = std::strtol(portText.c_str(), nullptr, 10);
		if (parsed > 0 && parsed <= 65535) {
			portOut = static_cast<std::uint16_t>(parsed);
		}
	} else {
		hostOut = std::string(authority);
	}
}

Elv::Net::HttpMethod parseHttpMethod(std::string_view name) noexcept
{
	if (Elv::Util::equalsIgnoreCaseAscii(name, "GET")) return Elv::Net::HttpMethod::Get;
	if (Elv::Util::equalsIgnoreCaseAscii(name, "HEAD")) return Elv::Net::HttpMethod::Head;
	if (Elv::Util::equalsIgnoreCaseAscii(name, "POST")) return Elv::Net::HttpMethod::Post;
	if (Elv::Util::equalsIgnoreCaseAscii(name, "PUT")) return Elv::Net::HttpMethod::Put;
	if (Elv::Util::equalsIgnoreCaseAscii(name, "DELETE")) return Elv::Net::HttpMethod::Delete;
	if (Elv::Util::equalsIgnoreCaseAscii(name, "PATCH")) return Elv::Net::HttpMethod::Patch;
	if (Elv::Util::equalsIgnoreCaseAscii(name, "OPTIONS")) return Elv::Net::HttpMethod::Options;
	return Elv::Net::HttpMethod::Get;
}

} // namespace

WasiHostCore::WasiHostCore(WasiConfig config)
	: config_(std::move(config))
	, csprng_(Euph::Io::RandomSource::URANDOM)
{
	if (config_.fileSystem != nullptr) {
		physfs_ = Binary::requirePhysFs(config_.fileSystem);
	}
	// Seed insecure PRNG once from OS CSPRNG (or override).
	std::array<std::byte, 16> seedBytes {};
	fillRandomBytes(seedBytes);
	Euph::Io::ConstBufferDevice dev(seedBytes);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);
	std::uint64_t s0 = 0;
	std::uint64_t s1 = 0;
	stream >> s0 >> s1;
	insecureSeed_ = { s0, s1 };
	insecureRng_.setSeed(static_cast<std::uint32_t>(s0 ^ (s0 >> 32) ^ s1));
}

WasiHostCore::~WasiHostCore() = default;

// ---------------------------------------------------------------------------
// Error conversions
// ---------------------------------------------------------------------------

std::int32_t WasiHostCore::toPreview1Errno(WasiError err) noexcept
{
	switch (err) {
	case WasiError::Success: return 0;
	case WasiError::Access: return 2;           // EACCES
	case WasiError::AddressInUse: return 3;     // EADDRINUSE
	case WasiError::AddressNotBindable: return 4; // EADDRNOTAVAIL
	case WasiError::WouldBlock: return 6;       // EAGAIN
	case WasiError::Already: return 7;          // EALREADY
	case WasiError::BadDescriptor: return 8;    // EBADF
	case WasiError::Busy: return 10;            // EBUSY
	case WasiError::ConnectionAborted: return 13; // ECONNABORTED
	case WasiError::ConnectionRefused: return 14; // ECONNREFUSED
	case WasiError::ConnectionReset: return 15;   // ECONNRESET
	case WasiError::Exist: return 20;           // EEXIST
	case WasiError::Invalid: return 28;         // EINVAL
	case WasiError::Io: return 29;              // EIO
	case WasiError::IsDirectory: return 31;     // EISDIR
	case WasiError::LimitExceeded: return 33;   // EMFILE
	case WasiError::NameUnresolvable: return 44; // ENOENT-equivalent
	case WasiError::NoEntry: return 44;         // ENOENT
	case WasiError::NotSupported: return 52;    // ENOSYS
	case WasiError::NotDirectory: return 54;    // ENOTDIR
	case WasiError::NotEmpty: return 55;        // ENOTEMPTY
	case WasiError::NotPermitted: return 63;    // EPERM
	case WasiError::Pipe: return 64;            // EPIPE
	case WasiError::Closed: return 64;          // EPIPE
	case WasiError::ReadOnly: return 69;        // EROFS
	case WasiError::Timeout: return 73;         // ETIMEDOUT
	}
	return 29;
}

std::uint32_t WasiHostCore::toFilesystemErrorCode(WasiError err) noexcept
{
	// Matches `enum error-code` declaration order in wasi-preview2.wit / wasi-preview3.wit.
	switch (err) {
	case WasiError::Access: return 0;
	case WasiError::WouldBlock: return 1;
	case WasiError::Already: return 2;
	case WasiError::BadDescriptor: return 3;
	case WasiError::Busy: return 4;
	case WasiError::Exist: return 7;
	case WasiError::Invalid: return 12;
	case WasiError::Io: return 13;
	case WasiError::IsDirectory: return 14;
	case WasiError::NoEntry: return 20;
	case WasiError::NotDirectory: return 24;
	case WasiError::NotEmpty: return 25;
	case WasiError::NotSupported: return 27;
	case WasiError::NotPermitted: return 31;
	case WasiError::Pipe:
	case WasiError::Closed: return 32;
	case WasiError::ReadOnly: return 33;
	default: return 13; // io
	}
}

std::uint32_t WasiHostCore::toSocketErrorCode(WasiError err) noexcept
{
	// Matches `enum error-code` declaration order in network / sockets-types.
	switch (err) {
	case WasiError::Access:
	case WasiError::NotPermitted: return 1; // access-denied
	case WasiError::NotSupported: return 2; // not-supported
	case WasiError::Invalid: return 3;      // invalid-argument
	case WasiError::Timeout: return 5;      // timeout
	case WasiError::WouldBlock: return 8;   // would-block
	case WasiError::LimitExceeded: return 10; // new-socket-limit
	case WasiError::AddressNotBindable: return 11;
	case WasiError::AddressInUse: return 12;
	case WasiError::ConnectionRefused: return 14;
	case WasiError::ConnectionReset: return 15;
	case WasiError::ConnectionAborted: return 16;
	case WasiError::NameUnresolvable: return 18;
	default: return 0; // unknown
	}
}

std::string_view WasiHostCore::errorMessage(WasiError err) noexcept
{
	switch (err) {
	case WasiError::Success: return "success";
	case WasiError::Access: return "access denied";
	case WasiError::WouldBlock: return "operation would block";
	case WasiError::Already: return "already in progress";
	case WasiError::BadDescriptor: return "bad descriptor";
	case WasiError::Busy: return "resource busy";
	case WasiError::Exist: return "already exists";
	case WasiError::Invalid: return "invalid argument";
	case WasiError::Io: return "I/O error";
	case WasiError::IsDirectory: return "is a directory";
	case WasiError::NoEntry: return "no such file or directory";
	case WasiError::NotDirectory: return "not a directory";
	case WasiError::NotEmpty: return "directory not empty";
	case WasiError::NotSupported: return "not supported";
	case WasiError::NotPermitted: return "operation not permitted";
	case WasiError::ReadOnly: return "read-only filesystem";
	case WasiError::Pipe: return "broken pipe";
	case WasiError::ConnectionRefused: return "connection refused";
	case WasiError::ConnectionReset: return "connection reset";
	case WasiError::ConnectionAborted: return "connection aborted";
	case WasiError::AddressInUse: return "address in use";
	case WasiError::AddressNotBindable: return "address not bindable";
	case WasiError::NameUnresolvable: return "name unresolvable";
	case WasiError::Timeout: return "timed out";
	case WasiError::LimitExceeded: return "limit exceeded";
	case WasiError::Closed: return "closed";
	}
	return "unknown error";
}

// ---------------------------------------------------------------------------
// Exit
// ---------------------------------------------------------------------------

void WasiHostCore::recordExit(std::int32_t code, bool shouldTrap)
{
	exited_ = true;
	exitCode_ = code;
	if (config_.onExit) {
		config_.onExit(code);
	}
	if (shouldTrap) {
		const std::string msg = "wasi proc_exit(" + std::to_string(code) + ")";
		throw WASM::Trap(WASM::TrapKind::Internal, msg.c_str());
	}
}

// ---------------------------------------------------------------------------
// Terminal (opt-in)
// ---------------------------------------------------------------------------

bool WasiHostCore::isStdinTty() const noexcept
{
	return config_.terminalSink != nullptr && config_.terminalSink->isStdinTty();
}

bool WasiHostCore::isStdoutTty() const noexcept
{
	return config_.terminalSink != nullptr && config_.terminalSink->isStdoutTty();
}

bool WasiHostCore::isStderrTty() const noexcept
{
	return config_.terminalSink != nullptr && config_.terminalSink->isStderrTty();
}

WasiResult<std::size_t> WasiHostCore::readStdin(std::span<std::byte> dst)
{
	if (config_.terminalSink == nullptr) {
		return { WasiError::Closed, 0 };
	}
	return { WasiError::Success, config_.terminalSink->readStdin(dst) };
}

WasiResult<std::size_t> WasiHostCore::writeStdout(std::span<const std::byte> data)
{
	if (config_.terminalSink == nullptr) {
		return { WasiError::BadDescriptor, 0 };
	}
	return { WasiError::Success, config_.terminalSink->writeStdout(data) };
}

WasiResult<std::size_t> WasiHostCore::writeStderr(std::span<const std::byte> data)
{
	if (config_.terminalSink == nullptr) {
		return { WasiError::BadDescriptor, 0 };
	}
	return { WasiError::Success, config_.terminalSink->writeStderr(data) };
}

void WasiHostCore::flushStdout()
{
	if (config_.terminalSink != nullptr) {
		config_.terminalSink->flushStdout();
	}
}

void WasiHostCore::flushStderr()
{
	if (config_.terminalSink != nullptr) {
		config_.terminalSink->flushStderr();
	}
}

// ---------------------------------------------------------------------------
// Clocks & Timezone
// ---------------------------------------------------------------------------

std::uint64_t WasiHostCore::monotonicNowNs() const
{
	if (config_.monotonicClockNow) {
		return config_.monotonicClockNow();
	}
	const auto now = std::chrono::steady_clock::now().time_since_epoch();
	return static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

std::pair<std::uint64_t, std::uint32_t> WasiHostCore::wallClockNow() const
{
	if (config_.wallClockNow) {
		return config_.wallClockNow();
	}
	const auto now = std::chrono::system_clock::now().time_since_epoch();
	const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now);
	const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(now - secs);
	return { static_cast<std::uint64_t>(secs.count()), static_cast<std::uint32_t>(nanos.count()) };
}

WasiTimezoneInfo WasiHostCore::timezoneAt(std::uint64_t unixSeconds) const
{
	WasiTimezoneInfo info;
	const std::time_t tt = static_cast<std::time_t>(unixSeconds);
	std::tm localTm {};
	std::tm utcTm {};
#ifdef _WIN32
	localtime_s(&localTm, &tt);
	gmtime_s(&utcTm, &tt);
	info.name = localTm.tm_isdst > 0 ? "DST" : "LOCAL";
#else
	localtime_r(&tt, &localTm);
	gmtime_r(&tt, &utcTm);
#if defined(__USE_MISC) || defined(__APPLE__) || defined(__FreeBSD__)
	info.utcOffsetSeconds = static_cast<std::int32_t>(localTm.tm_gmtoff);
	if (localTm.tm_zone != nullptr) {
		info.name = localTm.tm_zone;
	}
#else
	const std::time_t localEpoch = std::mktime(&localTm);
	const std::time_t utcEpoch = std::mktime(&utcTm);
	info.utcOffsetSeconds = static_cast<std::int32_t>(std::difftime(localEpoch, utcEpoch));
#endif
#endif
	info.inDst = localTm.tm_isdst > 0;
	return info;
}

void WasiHostCore::sleepNs(std::uint64_t nanoseconds) const
{
	if (nanoseconds == 0 || config_.monotonicClockNow) {
		return;
	}
	// Cap single synchronous sleep to 5 seconds to prevent stuck host threads.
	const std::uint64_t capped = std::min<std::uint64_t>(nanoseconds, 5'000'000'000ull);
	std::this_thread::sleep_for(std::chrono::nanoseconds(capped));
}

// ---------------------------------------------------------------------------
// Random
// ---------------------------------------------------------------------------

void WasiHostCore::fillRandomBytes(std::span<std::byte> dst)
{
	if (dst.empty()) {
		return;
	}
	if (config_.randomBytesOverride) {
		config_.randomBytesOverride(dst);
		return;
	}
	std::lock_guard<std::mutex> lock(mutex_);
	if (csprng_.isValid()) {
		(void)csprng_.read(dst.data(), 1, dst.size());
	} else {
		for (std::byte& b : dst) {
			b = static_cast<std::byte>(insecureRng_() & 0xFFu);
		}
	}
}

std::uint64_t WasiHostCore::randomU64()
{
	std::array<std::byte, 8> buf {};
	fillRandomBytes(buf);
	Euph::Io::ConstBufferDevice dev(buf);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);
	std::uint64_t val = 0;
	stream >> val;
	return val;
}

void WasiHostCore::fillInsecureBytes(std::span<std::byte> dst)
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (std::byte& b : dst) {
		b = static_cast<std::byte>(insecureRng_() & 0xFFu);
	}
}

std::uint64_t WasiHostCore::insecureU64()
{
	std::lock_guard<std::mutex> lock(mutex_);
	const std::uint64_t hi = insecureRng_();
	const std::uint64_t lo = insecureRng_();
	return (hi << 32) | lo;
}

std::pair<std::uint64_t, std::uint64_t> WasiHostCore::insecureSeed()
{
	std::lock_guard<std::mutex> lock(mutex_);
	return insecureSeed_;
}

// ---------------------------------------------------------------------------
// PhysFS Virtual Filesystem
// ---------------------------------------------------------------------------

std::uint64_t WasiHostCore::pathInode(std::string_view physFsPath) noexcept
{
	std::uint64_t hash = 14695981039346656037ull;
	for (char ch : physFsPath) {
		hash ^= static_cast<unsigned char>(ch);
		hash *= 1099511628211ull;
	}
	return hash == 0 ? 1ull : hash;
}

WasiStatus WasiHostCore::ensureWritablePreopen(std::size_t preopenIndex) const
{
	if (physfs_ == nullptr || preopenIndex >= config_.preopens.size()) {
		return { WasiError::BadDescriptor };
	}
	if (config_.preopens[preopenIndex].readOnly) {
		return { WasiError::ReadOnly };
	}
	return { WasiError::Success };
}

WasiResult<std::string> WasiHostCore::resolvePath(std::size_t preopenIndex,
												  std::string_view relativePath) const
{
	if (physfs_ == nullptr) {
		return { WasiError::NotSupported, {} };
	}
	if (preopenIndex >= config_.preopens.size()) {
		return { WasiError::BadDescriptor, {} };
	}
	if (relativePath.empty() || relativePath == ".") {
		return { WasiError::Success, config_.preopens[preopenIndex].physFsRoot };
	}
	// Reject leading slashes (absolute guest paths cannot escape a preopen).
	if (relativePath.front() == '/') {
		return { WasiError::NotPermitted, {} };
	}
	try {
		Binary::validateSandboxPath(relativePath);
	} catch (const std::exception&) {
		return { WasiError::NotPermitted, {} };
	}
	const std::string cleaned = normalizeGuestRelPath(relativePath);
	if (cleaned.empty()) {
		return { WasiError::NotPermitted, {} };
	}
	// Strip duplicate slashes and `.` segments deterministically.
	std::string normalized;
	std::size_t pos = 0;
	while (pos <= cleaned.size()) {
		const std::size_t slash = cleaned.find('/', pos);
		const std::string_view seg = slash == std::string::npos
			? std::string_view(cleaned).substr(pos)
			: std::string_view(cleaned).substr(pos, slash - pos);
		if (!seg.empty() && seg != ".") {
			if (!normalized.empty()) {
				normalized.push_back('/');
			}
			normalized.append(seg);
		}
		if (slash == std::string::npos) {
			break;
		}
		pos = slash + 1;
	}
	return { WasiError::Success, joinPhysFs(config_.preopens[preopenIndex].physFsRoot, normalized) };
}

WasiResult<std::string> WasiHostCore::resolvePathFrom(const WasiOpenFile& baseDir,
													  std::string_view relativePath) const
{
	if (physfs_ == nullptr) {
		return { WasiError::NotSupported, {} };
	}
	if (baseDir.preopenIndex >= config_.preopens.size()) {
		return { WasiError::BadDescriptor, {} };
	}
	if (!baseDir.isDirectory) {
		return { WasiError::NotDirectory, {} };
	}
	if (relativePath.empty() || relativePath == ".") {
		return { WasiError::Success, baseDir.physFsPath };
	}
	if (relativePath.front() == '/') {
		return { WasiError::NotPermitted, {} };
	}
	try {
		Binary::validateSandboxPath(relativePath);
	} catch (const std::exception&) {
		return { WasiError::NotPermitted, {} };
	}
	const std::string cleaned = normalizeGuestRelPath(relativePath);
	if (cleaned.empty()) {
		return { WasiError::NotPermitted, {} };
	}
	std::string normalized;
	std::size_t pos = 0;
	while (pos <= cleaned.size()) {
		const std::size_t slash = cleaned.find('/', pos);
		const std::string_view seg = slash == std::string::npos
			? std::string_view(cleaned).substr(pos)
			: std::string_view(cleaned).substr(pos, slash - pos);
		if (!seg.empty() && seg != ".") {
			if (!normalized.empty()) {
				normalized.push_back('/');
			}
			normalized.append(seg);
		}
		if (slash == std::string::npos) {
			break;
		}
		pos = slash + 1;
	}
	return { WasiError::Success, joinPhysFs(baseDir.physFsPath, normalized) };
}

WasiResult<std::vector<std::byte>> WasiHostCore::readAllBytes(std::string_view physFsPath) const
{
	const std::string pathStr(physFsPath);
	Elv::Io::sDevice dev(physfs_->open(pathStr.c_str(), Elv::Io::Mode::READ));
	if (!dev || !dev->isValid()) {
		return { WasiError::NoEntry, {} };
	}
	const std::size_t sz = dev->size();
	std::vector<std::byte> bytes(sz);
	if (sz > 0) {
		const std::size_t got = dev->read(bytes.data(), 1, sz);
		bytes.resize(got);
	}
	return { WasiError::Success, std::move(bytes) };
}

WasiResult<std::shared_ptr<WasiOpenFile>> WasiHostCore::openPreopen(std::size_t preopenIndex) const
{
	if (physfs_ == nullptr) {
		return { WasiError::NotSupported, nullptr };
	}
	if (preopenIndex >= config_.preopens.size()) {
		return { WasiError::BadDescriptor, nullptr };
	}
	auto file = std::make_shared<WasiOpenFile>();
	file->physFsPath = config_.preopens[preopenIndex].physFsRoot;
	file->preopenIndex = preopenIndex;
	file->isDirectory = true;
	file->readable = true;
	file->writable = !config_.preopens[preopenIndex].readOnly;
	return { WasiError::Success, std::move(file) };
}

WasiResult<std::shared_ptr<WasiOpenFile>> WasiHostCore::openFile(
	const WasiOpenFile& baseDir, std::string_view relativePath, const WasiOpenOptions& options)
{
	if (physfs_ == nullptr) {
		return { WasiError::NotSupported, nullptr };
	}
	if (!baseDir.isDirectory) {
		return { WasiError::NotDirectory, nullptr };
	}
	const auto resolved = resolvePathFrom(baseDir, relativePath);
	if (!resolved.ok()) {
		return { resolved.error, nullptr };
	}
	const std::string& targetPath = resolved.value;

	const bool needsWrite = options.write || options.create || options.truncate || options.append;
	if (needsWrite) {
		const WasiStatus ws = ensureWritablePreopen(baseDir.preopenIndex);
		if (!ws.ok()) {
			return { ws.error, nullptr };
		}
	}

	PhysFS::FileStat st {};
	const bool exists = physfs_->stat(targetPath, st);
	if (exists && options.create && options.exclusive) {
		return { WasiError::Exist, nullptr };
	}
	if (!exists && !options.create) {
		return { WasiError::NoEntry, nullptr };
	}
	if (exists && options.directory && st.type != PhysFS::FileType::Directory) {
		return { WasiError::NotDirectory, nullptr };
	}
	if (exists && st.type == PhysFS::FileType::Directory) {
		if (needsWrite && !options.directory) {
			return { WasiError::IsDirectory, nullptr };
		}
		auto dir = std::make_shared<WasiOpenFile>();
		dir->physFsPath = targetPath;
		dir->preopenIndex = baseDir.preopenIndex;
		dir->isDirectory = true;
		dir->readable = options.read;
		dir->writable = !config_.preopens[baseDir.preopenIndex].readOnly;
		return { WasiError::Success, std::move(dir) };
	}
	if (options.directory && !exists) {
		return { WasiError::NoEntry, nullptr };
	}

	auto file = std::make_shared<WasiOpenFile>();
	file->physFsPath = targetPath;
	file->preopenIndex = baseDir.preopenIndex;
	file->isDirectory = false;
	file->readable = options.read;
	file->writable = options.write || options.append || options.create || options.truncate;
	file->append = options.append;

	if (file->writable) {
		// Buffer writable / read-write files in MemoryDevice since PhysFS lacks READ_WRITE mode.
		file->editBuffer = std::make_shared<Euph::Io::MemoryDevice>(Elv::Io::Mode::READ_WRITE);
		if (exists && !options.truncate) {
			auto existing = readAllBytes(targetPath);
			if (existing.ok() && !existing.value.empty()) {
				(void)file->editBuffer->write(existing.value.data(), 1, existing.value.size());
				(void)file->editBuffer->seek(0, Elv::Io::SeekOrigin::SET);
			}
		}
		if (!exists || options.truncate) {
			file->dirty = true;
		}
		if (options.append) {
			file->cursor = static_cast<std::uint64_t>(file->editBuffer->size());
		}
	} else {
		Elv::Io::sDevice dev(physfs_->open(targetPath.c_str(), Elv::Io::Mode::READ));
		if (!dev || !dev->isValid()) {
			return { WasiError::NoEntry, nullptr };
		}
		file->readDevice = std::move(dev);
	}
	return { WasiError::Success, std::move(file) };
}

WasiStatus WasiHostCore::flushEditBufferLocked(WasiOpenFile& file)
{
	if (!file.writable || !file.editBuffer || !file.dirty) {
		return { WasiError::Success };
	}
	const WasiStatus ws = ensureWritablePreopen(file.preopenIndex);
	if (!ws.ok()) {
		return ws;
	}
	Elv::Io::sDevice out(physfs_->open(file.physFsPath.c_str(), Elv::Io::Mode::WRITE));
	if (!out || !out->isValid()) {
		return { WasiError::Io };
	}
	const std::size_t total = file.editBuffer->size();
	const long prevPos = file.editBuffer->tell();
	(void)file.editBuffer->seek(0, Elv::Io::SeekOrigin::SET);
	if (total > 0) {
		std::vector<std::byte> buf(total);
		const std::size_t got = file.editBuffer->read(buf.data(), 1, total);
		if (got > 0 && out->write(buf.data(), 1, got) != got) {
			(void)file.editBuffer->seek(prevPos, Elv::Io::SeekOrigin::SET);
			return { WasiError::Io };
		}
	}
	(void)out->flush();
	(void)file.editBuffer->seek(prevPos, Elv::Io::SeekOrigin::SET);
	file.dirty = false;
	return { WasiError::Success };
}

WasiStatus WasiHostCore::flushFile(WasiOpenFile& file)
{
	std::lock_guard<std::mutex> lock(mutex_);
	return flushEditBufferLocked(file);
}

WasiStatus WasiHostCore::closeFile(WasiOpenFile& file)
{
	std::lock_guard<std::mutex> lock(mutex_);
	const WasiStatus st = flushEditBufferLocked(file);
	file.readDevice.reset();
	file.editBuffer.reset();
	return st;
}

WasiResult<std::size_t> WasiHostCore::preadFile(
	WasiOpenFile& file, std::span<std::byte> dst, std::uint64_t offset)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (file.isDirectory) {
		return { WasiError::IsDirectory, 0 };
	}
	if (!file.readable) {
		return { WasiError::BadDescriptor, 0 };
	}
	if (dst.empty()) {
		return { WasiError::Success, 0 };
	}
	if (file.editBuffer) {
		const std::size_t sz = file.editBuffer->size();
		if (offset >= sz) {
			return { WasiError::Success, 0 };
		}
		(void)file.editBuffer->seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET);
		return { WasiError::Success, file.editBuffer->read(dst.data(), 1, dst.size()) };
	}
	if (!file.readDevice || !file.readDevice->isValid()) {
		return { WasiError::BadDescriptor, 0 };
	}
	const long prev = file.readDevice->tell();
	if (file.readDevice->seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET) != 0) {
		return { WasiError::Invalid, 0 };
	}
	const std::size_t n = file.readDevice->read(dst.data(), 1, dst.size());
	(void)file.readDevice->seek(prev, Elv::Io::SeekOrigin::SET);
	return { WasiError::Success, n };
}

WasiResult<std::size_t> WasiHostCore::readFile(WasiOpenFile& file, std::span<std::byte> dst)
{
	const auto res = preadFile(file, dst, file.cursor);
	if (res.ok()) {
		file.cursor += res.value;
	}
	return res;
}

WasiResult<std::size_t> WasiHostCore::pwriteFile(
	WasiOpenFile& file, std::span<const std::byte> src, std::uint64_t offset)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (file.isDirectory) {
		return { WasiError::IsDirectory, 0 };
	}
	if (!file.writable || !file.editBuffer) {
		return { WasiError::BadDescriptor, 0 };
	}
	const WasiStatus ws = ensureWritablePreopen(file.preopenIndex);
	if (!ws.ok()) {
		return { ws.error, 0 };
	}
	const std::size_t currentSize = file.editBuffer->size();
	if (offset > currentSize) {
		(void)file.editBuffer->seek(static_cast<long>(currentSize), Elv::Io::SeekOrigin::SET);
		const std::vector<std::byte> zeros(static_cast<std::size_t>(offset - currentSize), std::byte{ 0 });
		(void)file.editBuffer->write(zeros.data(), 1, zeros.size());
	}
	(void)file.editBuffer->seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET);
	const std::size_t written = src.empty() ? 0 : file.editBuffer->write(src.data(), 1, src.size());
	file.dirty = true;
	return { WasiError::Success, written };
}

WasiResult<std::size_t> WasiHostCore::writeFile(WasiOpenFile& file, std::span<const std::byte> src)
{
	std::uint64_t targetOffset = file.cursor;
	if (file.append && file.editBuffer) {
		targetOffset = static_cast<std::uint64_t>(file.editBuffer->size());
	}
	const auto res = pwriteFile(file, src, targetOffset);
	if (res.ok()) {
		file.cursor = targetOffset + res.value;
	}
	return res;
}

WasiResult<std::uint64_t> WasiHostCore::seekFile(WasiOpenFile& file, std::int64_t offset, int whence)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (file.isDirectory) {
		return { WasiError::IsDirectory, 0 };
	}
	std::uint64_t size = 0;
	if (file.editBuffer) {
		size = static_cast<std::uint64_t>(file.editBuffer->size());
	} else if (file.readDevice && file.readDevice->isValid()) {
		size = static_cast<std::uint64_t>(file.readDevice->size());
	} else {
		return { WasiError::BadDescriptor, 0 };
	}

	std::int64_t base = 0;
	if (whence == 0) base = 0;
	else if (whence == 1) base = static_cast<std::int64_t>(file.cursor);
	else if (whence == 2) base = static_cast<std::int64_t>(size);
	else return { WasiError::Invalid, 0 };

	const std::int64_t next = base + offset;
	if (next < 0) {
		return { WasiError::Invalid, 0 };
	}
	file.cursor = static_cast<std::uint64_t>(next);
	return { WasiError::Success, file.cursor };
}

WasiResult<std::uint64_t> WasiHostCore::tellFile(const WasiOpenFile& file) const
{
	return { WasiError::Success, file.cursor };
}

WasiStatus WasiHostCore::setFileSize(WasiOpenFile& file, std::uint64_t newSize)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (file.isDirectory) {
		return { WasiError::IsDirectory };
	}
	if (!file.writable || !file.editBuffer) {
		return { WasiError::BadDescriptor };
	}
	const WasiStatus ws = ensureWritablePreopen(file.preopenIndex);
	if (!ws.ok()) {
		return ws;
	}
	const std::size_t current = file.editBuffer->size();
	if (newSize == current) {
		return { WasiError::Success };
	}
	std::vector<std::byte> buf(static_cast<std::size_t>(newSize), std::byte{ 0 });
	if (current > 0 && newSize > 0) {
		(void)file.editBuffer->seek(0, Elv::Io::SeekOrigin::SET);
		(void)file.editBuffer->read(buf.data(), 1, std::min<std::size_t>(current, buf.size()));
	}
	file.editBuffer = std::make_shared<Euph::Io::MemoryDevice>(Elv::Io::Mode::READ_WRITE);
	if (!buf.empty()) {
		(void)file.editBuffer->write(buf.data(), 1, buf.size());
	}
	file.dirty = true;
	return { WasiError::Success };
}

WasiResult<WasiFileStat> WasiHostCore::statFile(const WasiOpenFile& file) const
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (physfs_ == nullptr) {
		return { WasiError::NotSupported, {} };
	}
	WasiFileStat out;
	out.inode = pathInode(file.physFsPath);
	out.readOnly = config_.preopens[file.preopenIndex].readOnly;

	PhysFS::FileStat ps {};
	if (physfs_->stat(file.physFsPath, ps)) {
		out.type = convertFileType(ps.type);
		out.size = ps.fileSize > 0 ? static_cast<std::uint64_t>(ps.fileSize) : 0;
		out.accessTimeSec = std::max<std::int64_t>(0, ps.accessTime);
		out.modTimeSec = std::max<std::int64_t>(0, ps.modTime);
		out.createTimeSec = std::max<std::int64_t>(0, ps.createTime);
		if (ps.readOnly) {
			out.readOnly = true;
		}
	} else if (file.isDirectory) {
		out.type = WasiFileStat::Type::Directory;
	} else if (file.editBuffer) {
		out.type = WasiFileStat::Type::RegularFile;
	} else {
		return { WasiError::NoEntry, {} };
	}
	if (file.editBuffer) {
		out.size = static_cast<std::uint64_t>(file.editBuffer->size());
	}
	return { WasiError::Success, out };
}

WasiResult<WasiFileStat> WasiHostCore::statAt(const WasiOpenFile& baseDir,
											  std::string_view relativePath) const
{
	if (physfs_ == nullptr) {
		return { WasiError::NotSupported, {} };
	}
	if (!baseDir.isDirectory) {
		return { WasiError::NotDirectory, {} };
	}
	const auto resolved = resolvePathFrom(baseDir, relativePath);
	if (!resolved.ok()) {
		return { resolved.error, {} };
	}
	PhysFS::FileStat ps {};
	if (!physfs_->stat(resolved.value, ps)) {
		return { WasiError::NoEntry, {} };
	}
	WasiFileStat out;
	out.inode = pathInode(resolved.value);
	out.type = convertFileType(ps.type);
	out.size = ps.fileSize > 0 ? static_cast<std::uint64_t>(ps.fileSize) : 0;
	out.accessTimeSec = std::max<std::int64_t>(0, ps.accessTime);
	out.modTimeSec = std::max<std::int64_t>(0, ps.modTime);
	out.createTimeSec = std::max<std::int64_t>(0, ps.createTime);
	out.readOnly = ps.readOnly || config_.preopens[baseDir.preopenIndex].readOnly;
	return { WasiError::Success, out };
}

WasiResult<std::vector<WasiDirEntry>> WasiHostCore::readDirectory(const WasiOpenFile& dir) const
{
	if (physfs_ == nullptr) {
		return { WasiError::NotSupported, {} };
	}
	if (!dir.isDirectory) {
		return { WasiError::NotDirectory, {} };
	}
	std::vector<WasiDirEntry> entries;
	physfs_->enumerate(dir.physFsPath.c_str(), false, [&](const char* name) {
		if (name == nullptr) {
			return;
		}
		WasiDirEntry entry;
		entry.name = name;
		const std::string fullPath = joinPhysFs(dir.physFsPath, name);
		PhysFS::FileStat ps {};
		if (physfs_->stat(fullPath, ps)) {
			entry.type = convertFileType(ps.type);
		}
		entries.push_back(std::move(entry));
	});
	std::sort(entries.begin(), entries.end(), [](const WasiDirEntry& a, const WasiDirEntry& b) {
		return a.name < b.name;
	});
	return { WasiError::Success, std::move(entries) };
}

WasiStatus WasiHostCore::createDirectoryAt(const WasiOpenFile& baseDir,
										   std::string_view relativePath)
{
	if (physfs_ == nullptr) return { WasiError::NotSupported };
	if (!baseDir.isDirectory) return { WasiError::NotDirectory };
	const WasiStatus ws = ensureWritablePreopen(baseDir.preopenIndex);
	if (!ws.ok()) return ws;
	const auto resolved = resolvePathFrom(baseDir, relativePath);
	if (!resolved.ok()) return { resolved.error };
	if (physfs_->exists(resolved.value.c_str())) {
		return { WasiError::Exist };
	}
	return { physfs_->mkdir(resolved.value.c_str()) ? WasiError::Success : WasiError::Io };
}

WasiStatus WasiHostCore::removeDirectoryAt(const WasiOpenFile& baseDir,
										   std::string_view relativePath)
{
	if (physfs_ == nullptr) return { WasiError::NotSupported };
	if (!baseDir.isDirectory) return { WasiError::NotDirectory };
	const WasiStatus ws = ensureWritablePreopen(baseDir.preopenIndex);
	if (!ws.ok()) return ws;
	const auto resolved = resolvePathFrom(baseDir, relativePath);
	if (!resolved.ok()) return { resolved.error };
	PhysFS::FileStat ps {};
	if (!physfs_->stat(resolved.value, ps)) return { WasiError::NoEntry };
	if (ps.type != PhysFS::FileType::Directory) return { WasiError::NotDirectory };
	return { physfs_->remove(resolved.value.c_str()) ? WasiError::Success : WasiError::NotEmpty };
}

WasiStatus WasiHostCore::unlinkFileAt(const WasiOpenFile& baseDir,
									  std::string_view relativePath)
{
	if (physfs_ == nullptr) return { WasiError::NotSupported };
	if (!baseDir.isDirectory) return { WasiError::NotDirectory };
	const WasiStatus ws = ensureWritablePreopen(baseDir.preopenIndex);
	if (!ws.ok()) return ws;
	const auto resolved = resolvePathFrom(baseDir, relativePath);
	if (!resolved.ok()) return { resolved.error };
	PhysFS::FileStat ps {};
	if (!physfs_->stat(resolved.value, ps)) return { WasiError::NoEntry };
	if (ps.type == PhysFS::FileType::Directory) return { WasiError::IsDirectory };
	return { physfs_->remove(resolved.value.c_str()) ? WasiError::Success : WasiError::Io };
}

WasiStatus WasiHostCore::renameAt(const WasiOpenFile& oldDir, std::string_view oldPath,
								  const WasiOpenFile& newDir, std::string_view newPath)
{
	if (physfs_ == nullptr) return { WasiError::NotSupported };
	if (!oldDir.isDirectory || !newDir.isDirectory) return { WasiError::NotDirectory };
	if (WasiStatus ws = ensureWritablePreopen(oldDir.preopenIndex); !ws.ok()) return ws;
	if (WasiStatus ws = ensureWritablePreopen(newDir.preopenIndex); !ws.ok()) return ws;

	const auto src = resolvePathFrom(oldDir, oldPath);
	if (!src.ok()) return { src.error };
	const auto dst = resolvePathFrom(newDir, newPath);
	if (!dst.ok()) return { dst.error };
	if (src.value == dst.value) return { WasiError::Success };

	PhysFS::FileStat ps {};
	if (!physfs_->stat(src.value, ps)) return { WasiError::NoEntry };
	if (ps.type == PhysFS::FileType::Directory) return { WasiError::IsDirectory };

	auto data = readAllBytes(src.value);
	if (!data.ok()) return { data.error };
	Elv::Io::sDevice out(physfs_->open(dst.value.c_str(), Elv::Io::Mode::WRITE));
	if (!out || !out->isValid()) return { WasiError::Io };
	if (!data.value.empty() && out->write(data.value.data(), 1, data.value.size()) != data.value.size()) {
		return { WasiError::Io };
	}
	(void)out->flush();
	out.reset();
	return { physfs_->remove(src.value.c_str()) ? WasiError::Success : WasiError::Io };
}

// ---------------------------------------------------------------------------
// Whitelisted Networking
// ---------------------------------------------------------------------------

WasiResult<std::vector<Elv::Net::Endpoint>> WasiHostCore::resolveAddresses(
	std::string_view host, std::uint16_t port, Euph::Io::AddressFamily family) const
{
	if (host.empty()) {
		return { WasiError::Invalid, {} };
	}
	if (!config_.networkPolicy.canResolveHost(host)) {
		return { WasiError::Access, {} };
	}
	std::vector<Elv::Net::Endpoint> eps = Euph::Io::Socket::resolveEndpoints(
		family, Euph::Io::SocketType::TCP, std::string(host), port, false);
	if (eps.empty()) {
		return { WasiError::NameUnresolvable, {} };
	}
	return { WasiError::Success, std::move(eps) };
}

WasiResult<std::shared_ptr<WasiOpenSocket>> WasiHostCore::createSocket(
	Euph::Io::AddressFamily family, Euph::Io::SocketType type)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (openSocketCount_ >= config_.networkPolicy.maxSockets()) {
		return { WasiError::LimitExceeded, nullptr };
	}
	auto sock = std::make_shared<WasiOpenSocket>();
	sock->family = family;
	sock->type = type;
	try {
		sock->socket = std::make_unique<Euph::Io::Socket>(family, type, true);
	} catch (const std::exception&) {
		return { WasiError::NotSupported, nullptr };
	}
	if (!sock->socket->isValid()) {
		return { WasiError::Io, nullptr };
	}
	++openSocketCount_;
	return { WasiError::Success, std::move(sock) };
}

WasiStatus WasiHostCore::bindSocket(WasiOpenSocket& sock, const Elv::Net::Endpoint& endpoint)
{
	if (!sock.socket || !sock.socket->isValid()) return { WasiError::BadDescriptor };
	std::string ip;
	std::uint16_t port = 0;
	if (!Euph::Io::Socket::endpointToIpPort(endpoint, ip, port)) {
		return { WasiError::Invalid };
	}
	const bool allowed = (sock.type == Euph::Io::SocketType::TCP)
		? config_.networkPolicy.canListenTcp(ip, port)
		: config_.networkPolicy.canBindUdp(ip, port);
	if (!allowed) {
		return { WasiError::Access };
	}
	(void)sock.socket->setReuseAddr(true);
	if (!sock.socket->bindTo(endpoint)) {
		return { WasiError::AddressInUse };
	}
	sock.bound = true;
	sock.boundEndpoint = sock.socket->localEndpoint();
	return { WasiError::Success };
}

WasiStatus WasiHostCore::listenSocket(WasiOpenSocket& sock, int backlog)
{
	if (!sock.socket || !sock.socket->isValid()) return { WasiError::BadDescriptor };
	if (!sock.bound || !sock.boundEndpoint) return { WasiError::Invalid };
	std::string ip;
	std::uint16_t port = 0;
	if (!Euph::Io::Socket::endpointToIpPort(*sock.boundEndpoint, ip, port)) {
		return { WasiError::Invalid };
	}
	if (!config_.networkPolicy.canListenTcp(ip, port)) {
		return { WasiError::Access };
	}
	if (sock.socket->listenForConnections(backlog) != 0) {
		return { WasiError::Io };
	}
	sock.listening = true;
	return { WasiError::Success };
}

WasiResult<std::shared_ptr<WasiOpenSocket>> WasiHostCore::acceptSocket(WasiOpenSocket& sock)
{
	if (!sock.socket || !sock.socket->isValid()) return { WasiError::BadDescriptor, nullptr };
	if (!sock.listening) return { WasiError::Invalid, nullptr };
	const intptr_t raw = sock.socket->acceptConnection();
	if (raw < 0) {
		return { WasiError::WouldBlock, nullptr };
	}
	std::lock_guard<std::mutex> lock(mutex_);
	if (openSocketCount_ >= config_.networkPolicy.maxSockets()) {
		Euph::Io::Socket drop(raw, Euph::Io::SocketState::CONNECTED);
		return { WasiError::LimitExceeded, nullptr };
	}
	auto child = std::make_shared<WasiOpenSocket>();
	child->family = sock.family;
	child->type = Euph::Io::SocketType::TCP;
	child->socket = std::make_unique<Euph::Io::Socket>(raw, Euph::Io::SocketState::CONNECTED);
	child->connected = true;
	child->boundEndpoint = child->socket->localEndpoint();
	child->remoteEndpoint = child->socket->peerEndpoint();
	++openSocketCount_;
	return { WasiError::Success, std::move(child) };
}

WasiStatus WasiHostCore::connectSocket(WasiOpenSocket& sock, const Elv::Net::Endpoint& endpoint,
									   std::string_view hostname)
{
	if (!sock.socket || !sock.socket->isValid()) return { WasiError::BadDescriptor };
	std::string ip;
	std::uint16_t port = 0;
	if (!Euph::Io::Socket::endpointToIpPort(endpoint, ip, port)) {
		return { WasiError::Invalid };
	}
	// Check both the resolved IP and optional hostname to prevent DNS-rebinding bypasses.
	const bool ipAllowed = (sock.type == Euph::Io::SocketType::TCP)
		? config_.networkPolicy.canConnectTcp(ip, port)
		: config_.networkPolicy.canSendUdp(ip, port);
	const bool hostAllowed = hostname.empty() || ((sock.type == Euph::Io::SocketType::TCP)
		? config_.networkPolicy.canConnectTcp(hostname, port)
		: config_.networkPolicy.canSendUdp(hostname, port));
	if (!ipAllowed && !hostAllowed) {
		return { WasiError::Access };
	}
	if (!ipAllowed) {
		return { WasiError::Access };
	}
	if (!sock.socket->connectTo(endpoint)) {
		return { WasiError::ConnectionRefused };
	}
	sock.connected = true;
	sock.remoteEndpoint = endpoint;
	sock.boundEndpoint = sock.socket->localEndpoint();
	return { WasiError::Success };
}

WasiResult<std::size_t> WasiHostCore::sendSocket(WasiOpenSocket& sock,
												 std::span<const std::byte> data)
{
	if (!sock.socket || !sock.socket->isValid() || !sock.connected) {
		return { WasiError::BadDescriptor, 0 };
	}
	if (data.empty()) {
		return { WasiError::Success, 0 };
	}
	const std::size_t sent = sock.socket->write(data.data(), 1, data.size());
	return { WasiError::Success, sent };
}

WasiResult<std::size_t> WasiHostCore::recvSocket(WasiOpenSocket& sock, std::span<std::byte> dst)
{
	if (!sock.socket || !sock.socket->isValid() || !sock.connected) {
		return { WasiError::BadDescriptor, 0 };
	}
	if (dst.empty()) {
		return { WasiError::Success, 0 };
	}
	const std::size_t got = sock.socket->read(dst.data(), 1, dst.size());
	return { WasiError::Success, got };
}

WasiStatus WasiHostCore::sendDatagram(WasiOpenSocket& sock, const Elv::Net::Endpoint& to,
									  std::span<const std::byte> data)
{
	if (!sock.socket || !sock.socket->isValid()) return { WasiError::BadDescriptor };
	std::string ip;
	std::uint16_t port = 0;
	if (!Euph::Io::Socket::endpointToIpPort(to, ip, port)) {
		return { WasiError::Invalid };
	}
	if (!config_.networkPolicy.canSendUdp(ip, port)) {
		return { WasiError::Access };
	}
	const Elv::Net::NetError err = sock.socket->sendDatagram(to, data);
	if (err == Elv::Net::NetError::None) return { WasiError::Success };
	if (err == Elv::Net::NetError::WouldBlock) return { WasiError::WouldBlock };
	return { WasiError::Io };
}

WasiResult<std::pair<std::vector<std::byte>, Elv::Net::Endpoint>> WasiHostCore::recvDatagram(
	WasiOpenSocket& sock, std::size_t maxBytes)
{
	if (!sock.socket || !sock.socket->isValid()) {
		return { WasiError::BadDescriptor, {} };
	}
	std::vector<std::byte> buf(std::min<std::size_t>(maxBytes, 65536u));
	Elv::Net::Endpoint from {};
	Elv::Net::NetError status = Elv::Net::NetError::None;
	const auto got = sock.socket->receiveDatagram(buf, from, &status);
	if (!got) {
		if (status == Elv::Net::NetError::WouldBlock) {
			return { WasiError::WouldBlock, {} };
		}
		return { WasiError::Io, {} };
	}
	buf.resize(*got);
	return { WasiError::Success, { std::move(buf), from } };
}

WasiStatus WasiHostCore::shutdownSocket(WasiOpenSocket& sock, bool shutRead, bool shutWrite)
{
	if (!sock.socket || !sock.socket->isValid()) return { WasiError::BadDescriptor };
	return { sock.socket->shutdown(shutRead, shutWrite) ? WasiError::Success : WasiError::Io };
}

void WasiHostCore::closeSocket(WasiOpenSocket& sock)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (sock.socket) {
		sock.socket.reset();
		if (openSocketCount_ > 0) {
			--openSocketCount_;
		}
	}
	sock.connected = false;
	sock.listening = false;
	sock.bound = false;
}

WasiHttpResult WasiHostCore::httpRequest(const WasiHttpRequest& req)
{
	WasiHttpResult result;
	if (req.authority.empty()) {
		result.error = WasiError::Invalid;
		result.errorDetail = "missing authority";
		return result;
	}
	std::string host;
	std::uint16_t port = 80;
	splitAuthority(req.authority, req.scheme, host, port);
	if (!config_.networkPolicy.canSendHttp(host, port)) {
		result.error = WasiError::Access;
		result.errorDetail = "HTTP destination denied by network policy";
		return result;
	}

	const auto resolved = Euph::Io::Socket::resolveEndpoints(
		Euph::Io::AddressFamily::UNSPECIFIED, Euph::Io::SocketType::TCP, host, port, false);
	if (resolved.empty()) {
		result.error = WasiError::NameUnresolvable;
		result.errorDetail = "DNS lookup failed";
		return result;
	}
	// Verify resolved IP against whitelist as well (DNS-rebinding defense).
	bool anyAllowedIp = false;
	std::string allowedIp;
	for (const auto& ep : resolved) {
		std::string ip;
		std::uint16_t epPort = 0;
		if (Euph::Io::Socket::endpointToIpPort(ep, ip, epPort)
			&& (config_.networkPolicy.canSendHttp(ip, port)
				|| config_.networkPolicy.canConnectTcp(ip, port))) {
			anyAllowedIp = true;
			allowedIp = ip;
			break;
		}
	}
	if (!anyAllowedIp) {
		result.error = WasiError::Access;
		result.errorDetail = "resolved IP denied by network policy";
		return result;
	}

	const bool useTls = Elv::Util::equalsIgnoreCaseAscii(req.scheme, "https");
	Euph::Net::HttpClientOptions opts;
	opts.timeout = std::chrono::milliseconds(req.timeoutMs);
	if (useTls) {
		opts.transport = [&](std::string_view rawReq) -> std::optional<std::string> {
			try {
				Euph::Io::Socket tcp(Euph::Io::AddressFamily::UNSPECIFIED,
									 Euph::Io::SocketType::TCP, host.c_str(),
									 std::to_string(port).c_str());
				if (!tcp.isValid() || !tcp.connectTo()) {
					return std::nullopt;
				}
				Euph::Io::TlsConfig tlsOpts;
				tlsOpts.serverName = host;
				tlsOpts.verifyPeer = true;
				Euph::Io::TlsDevice tls(tcp, tlsOpts);
				if (!tls.isValid()) {
					return std::nullopt;
				}
				if (tls.write(rawReq.data(), 1, rawReq.size()) != rawReq.size()) {
					return std::nullopt;
				}
				std::string resp;
				std::array<char, 4096> chunk {};
				for (;;) {
					const std::size_t n = tls.read(chunk.data(), 1, chunk.size());
					if (n == 0) {
						break;
					}
					resp.append(chunk.data(), n);
				}
				return resp;
			} catch (const std::exception&) {
				return std::nullopt;
			}
		};
	}

	Euph::Net::HttpClient client(allowedIp, std::to_string(port), std::move(opts));
	Elv::Net::HttpRequest httpReq;
	httpReq.method = parseHttpMethod(req.method);
	httpReq.target = req.pathWithQuery.empty() ? "/" : req.pathWithQuery;
	httpReq.host = req.authority;
	for (const auto& [k, v] : req.headers) {
		httpReq.headers.push_back(Elv::Net::HttpHeader { k, v });
	}
	if (!req.body.empty()) {
		httpReq.body.assign(reinterpret_cast<const char*>(req.body.data()), req.body.size());
	}

	const Euph::Net::HttpResult httpRes = client.request(httpReq);
	if (!httpRes.ok) {
		result.error = WasiError::ConnectionRefused;
		result.errorDetail = httpRes.message;
		return result;
	}
	result.status = httpRes.response.statusCode;
	for (const auto& h : httpRes.response.headers) {
		result.headers.emplace_back(h.name, h.value);
	}
	if (!httpRes.response.body.empty()) {
		result.body.resize(httpRes.response.body.size());
		std::memcpy(result.body.data(), httpRes.response.body.data(), httpRes.response.body.size());
	}
	return result;
}

} // namespace Mh::Scripting::Wasm
