#ifndef MH_SCRIPTING_WASM_WASI_HOSTCORE_HPP
#define MH_SCRIPTING_WASM_WASI_HOSTCORE_HPP
/**
 * @file WasiHostCore.hpp
 * @brief Shared sandboxed host engine backing WASI 0.1, 0.2, and 0.3.
 *
 * Centralizes:
 * - PhysFS-only virtual filesystem (preopens, canonical path sandboxing, read/write/seek/
 *   pread/pwrite/stat/readdir/mkdir/unlink/rmdir/rename/truncate),
 * - deny-by-default whitelisted TCP/UDP/DNS/HTTP networking over `Euph::Io::Socket`,
 *   `Euph::Io::TlsDevice`, and `Euph::Net::HttpClient`,
 * - clocks (monotonic, wall, timezone), CSPRNG (`Euph::Io::RandomDevice`), insecure PRNG
 *   (`Elv::Util::Rng`),
 * - opt-in terminal I/O (`WasiTerminalSink`), and exit tracking.
 */
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Net/ElvHttp.hpp>
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <Elvavena/Util/Core/ElvRng.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphRandomDevice.hpp>
#include <Euphemy/Io/EuphSocket.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/Wasm/Wasi/WasiPolicy.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Mh::Scripting::Wasm {

/** @brief Canonical error vocabulary mapped cleanly to WASI 0.1, 0.2, and 0.3 codes. */
enum class WasiError : std::uint8_t {
	Success = 0,
	Access,
	WouldBlock,
	Already,
	BadDescriptor,
	Busy,
	Exist,
	Invalid,
	Io,
	IsDirectory,
	NoEntry,
	NotDirectory,
	NotEmpty,
	NotSupported,
	NotPermitted,
	ReadOnly,
	Pipe,
	ConnectionRefused,
	ConnectionReset,
	ConnectionAborted,
	AddressInUse,
	AddressNotBindable,
	NameUnresolvable,
	Timeout,
	LimitExceeded,
	Closed,
};

/** @brief Unified file metadata returned by @ref WasiHostCore. */
struct WasiFileStat {
	enum class Type : std::uint8_t {
		Unknown,
		CharacterDevice,
		Directory,
		RegularFile,
		Socket,
		Symlink,
	};
	Type type = Type::Unknown;
	std::uint64_t inode = 0;
	std::uint64_t size = 0;
	std::uint64_t linkCount = 1;
	std::int64_t accessTimeSec = 0;
	std::int64_t modTimeSec = 0;
	std::int64_t createTimeSec = 0;
	bool readOnly = false;
};

/** @brief Directory entry returned by @ref WasiHostCore::readDirectory. */
struct WasiDirEntry {
	WasiFileStat::Type type = WasiFileStat::Type::Unknown;
	std::string name;
};

/** @brief Resolved timezone metadata for WASI 0.3 `wasi:clocks/timezone`. */
struct WasiTimezoneInfo {
	std::int32_t utcOffsetSeconds = 0;
	std::string name = "UTC";
	bool inDst = false;
};

/** @brief Result of an outgoing HTTP request executed by @ref WasiHostCore::httpRequest. */
struct WasiHttpResult {
	WasiError error = WasiError::Success;
	std::string errorDetail;
	std::uint16_t status = 0;
	std::vector<std::pair<std::string, std::string>> headers;
	std::vector<std::byte> body;
};

/** @brief Outgoing HTTP request parameters for @ref WasiHostCore::httpRequest. */
struct WasiHttpRequest {
	std::string method = "GET";
	std::string scheme = "http";
	std::string authority;
	std::string pathWithQuery = "/";
	std::vector<std::pair<std::string, std::string>> headers;
	std::vector<std::byte> body;
	std::uint32_t timeoutMs = 10000;
};

/** @brief Open-file descriptor state inside @ref WasiHostCore. */
struct WasiOpenFile {
	std::string physFsPath;
	std::size_t preopenIndex = 0;
	bool isDirectory = false;
	bool readable = false;
	bool writable = false;
	bool append = false;
	bool dirty = false;
	std::uint64_t cursor = 0;
	Elv::Io::sDevice readDevice;
	std::shared_ptr<Euph::Io::MemoryDevice> editBuffer;
};

/** @brief Open TCP/UDP socket state inside @ref WasiHostCore. */
struct WasiOpenSocket {
	Euph::Io::AddressFamily family = Euph::Io::AddressFamily::IPV4;
	Euph::Io::SocketType type = Euph::Io::SocketType::TCP;
	std::unique_ptr<Euph::Io::Socket> socket;
	bool bound = false;
	bool listening = false;
	bool connected = false;
	std::optional<Elv::Net::Endpoint> boundEndpoint;
	std::optional<Elv::Net::Endpoint> remoteEndpoint;
};

/** @brief Open flags for @ref WasiHostCore::openFile. */
struct WasiOpenOptions {
	bool read = true;
	bool write = false;
	bool create = false;
	bool exclusive = false;
	bool truncate = false;
	bool append = false;
	bool directory = false;
};

/** @brief Generic result helper carrying a value or @ref WasiError. */
template <typename T>
struct WasiResult {
	WasiError error = WasiError::Success;
	T value {};
	bool ok() const noexcept { return error == WasiError::Success; }
};

/** @brief Result helper for void operations. */
struct WasiStatus {
	WasiError error = WasiError::Success;
	bool ok() const noexcept { return error == WasiError::Success; }
};

/**
 * @brief Shared sandboxed host backing WASI Preview 1, Preview 2, and Preview 3.
 *
 * Non-copyable; owns PhysFS-validated preopens, buffered editable files, whitelisted
 * sockets, clocks, CSPRNG/PRNG, opt-in terminal sink, and process exit status.
 */
class MH_SCRIPTING_API WasiHostCore {
public:
	/**
	 * @brief Constructs a host core from @p config.
	 * @throws std::runtime_error When `config.fileSystem` is non-null and not a `PhysFS::System`.
	 */
	explicit WasiHostCore(WasiConfig config = {});
	~WasiHostCore();

	WasiHostCore(const WasiHostCore&) = delete;
	WasiHostCore& operator=(const WasiHostCore&) = delete;

	/** @brief Returns the active immutable configuration. */
	const WasiConfig& config() const noexcept { return config_; }
	/** @brief Returns the validated `PhysFS::System*` (may be null when no FS configured). */
	PhysFS::System* physfs() const noexcept { return physfs_; }
	/** @brief Returns the configured preopens. */
	const std::vector<WasiPreopen>& preopens() const noexcept { return config_.preopens; }

	// --- Error conversions ---
	static std::int32_t toPreview1Errno(WasiError err) noexcept;
	static std::uint32_t toFilesystemErrorCode(WasiError err) noexcept;
	static std::uint32_t toSocketErrorCode(WasiError err) noexcept;
	static std::string_view errorMessage(WasiError err) noexcept;

	// --- Environment & Exit ---
	const std::vector<std::string>& args() const noexcept { return config_.args; }
	const std::vector<std::pair<std::string, std::string>>& env() const noexcept { return config_.env; }
	const std::optional<std::string>& initialCwd() const noexcept { return config_.initialCwd; }
	/** @brief Records exit code, calls `config_.onExit`, and throws `WASM::Trap` when @p shouldTrap. */
	void recordExit(std::int32_t code, bool shouldTrap);
	bool hasExited() const noexcept { return exited_; }
	std::int32_t exitCode() const noexcept { return exitCode_; }

	// --- Terminal (opt-in) ---
	bool hasTerminalSink() const noexcept { return config_.terminalSink != nullptr; }
	bool isStdinTty() const noexcept;
	bool isStdoutTty() const noexcept;
	bool isStderrTty() const noexcept;
	WasiResult<std::size_t> readStdin(std::span<std::byte> dst);
	WasiResult<std::size_t> writeStdout(std::span<const std::byte> data);
	WasiResult<std::size_t> writeStderr(std::span<const std::byte> data);
	void flushStdout();
	void flushStderr();

	// --- Clocks & Timezone ---
	std::uint64_t monotonicNowNs() const;
	std::uint64_t monotonicResolutionNs() const noexcept { return 1000ull; }
	std::pair<std::uint64_t, std::uint32_t> wallClockNow() const;
	std::pair<std::uint64_t, std::uint32_t> wallClockResolution() const noexcept { return { 0ull, 1000u }; }
	WasiTimezoneInfo timezoneAt(std::uint64_t unixSeconds) const;
	void sleepNs(std::uint64_t nanoseconds) const;

	// --- Random ---
	void fillRandomBytes(std::span<std::byte> dst);
	std::uint64_t randomU64();
	void fillInsecureBytes(std::span<std::byte> dst);
	std::uint64_t insecureU64();
	std::pair<std::uint64_t, std::uint64_t> insecureSeed();

	// --- PhysFS Filesystem ---
	/** @brief Resolves @p relativePath inside @p preopenIndex, rejecting traversal and escapes. */
	WasiResult<std::string> resolvePath(std::size_t preopenIndex, std::string_view relativePath) const;
	/** @brief Resolves @p relativePath relative to an open directory descriptor inside its preopen. */
	WasiResult<std::string> resolvePathFrom(const WasiOpenFile& baseDir, std::string_view relativePath) const;
	WasiResult<std::shared_ptr<WasiOpenFile>> openPreopen(std::size_t preopenIndex) const;
	WasiResult<std::shared_ptr<WasiOpenFile>> openFile(
		const WasiOpenFile& baseDir, std::string_view relativePath, const WasiOpenOptions& options);
	WasiStatus closeFile(WasiOpenFile& file);
	WasiStatus flushFile(WasiOpenFile& file);
	WasiResult<std::size_t> readFile(WasiOpenFile& file, std::span<std::byte> dst);
	WasiResult<std::size_t> writeFile(WasiOpenFile& file, std::span<const std::byte> src);
	WasiResult<std::size_t> preadFile(WasiOpenFile& file, std::span<std::byte> dst, std::uint64_t offset);
	WasiResult<std::size_t> pwriteFile(WasiOpenFile& file, std::span<const std::byte> src, std::uint64_t offset);
	WasiResult<std::uint64_t> seekFile(WasiOpenFile& file, std::int64_t offset, int whence);
	WasiResult<std::uint64_t> tellFile(const WasiOpenFile& file) const;
	WasiStatus setFileSize(WasiOpenFile& file, std::uint64_t newSize);
	WasiResult<WasiFileStat> statFile(const WasiOpenFile& file) const;
	WasiResult<WasiFileStat> statAt(const WasiOpenFile& baseDir, std::string_view relativePath) const;
	WasiResult<std::vector<WasiDirEntry>> readDirectory(const WasiOpenFile& dir) const;
	WasiStatus createDirectoryAt(const WasiOpenFile& baseDir, std::string_view relativePath);
	WasiStatus removeDirectoryAt(const WasiOpenFile& baseDir, std::string_view relativePath);
	WasiStatus unlinkFileAt(const WasiOpenFile& baseDir, std::string_view relativePath);
	WasiStatus renameAt(const WasiOpenFile& oldDir, std::string_view oldPath,
						const WasiOpenFile& newDir, std::string_view newPath);

	// --- Whitelisted Networking ---
	WasiResult<std::vector<Elv::Net::Endpoint>> resolveAddresses(
		std::string_view host, std::uint16_t port = 0,
		Euph::Io::AddressFamily family = Euph::Io::AddressFamily::UNSPECIFIED) const;
	WasiResult<std::shared_ptr<WasiOpenSocket>> createSocket(
		Euph::Io::AddressFamily family, Euph::Io::SocketType type);
	WasiStatus bindSocket(WasiOpenSocket& sock, const Elv::Net::Endpoint& endpoint);
	WasiStatus listenSocket(WasiOpenSocket& sock, int backlog = 128);
	WasiResult<std::shared_ptr<WasiOpenSocket>> acceptSocket(WasiOpenSocket& sock);
	WasiStatus connectSocket(WasiOpenSocket& sock, const Elv::Net::Endpoint& endpoint,
							 std::string_view hostname = "");
	WasiResult<std::size_t> sendSocket(WasiOpenSocket& sock, std::span<const std::byte> data);
	WasiResult<std::size_t> recvSocket(WasiOpenSocket& sock, std::span<std::byte> dst);
	WasiStatus sendDatagram(WasiOpenSocket& sock, const Elv::Net::Endpoint& to,
							std::span<const std::byte> data);
	WasiResult<std::pair<std::vector<std::byte>, Elv::Net::Endpoint>> recvDatagram(
		WasiOpenSocket& sock, std::size_t maxBytes);
	WasiStatus shutdownSocket(WasiOpenSocket& sock, bool shutRead, bool shutWrite);
	void closeSocket(WasiOpenSocket& sock);
	WasiHttpResult httpRequest(const WasiHttpRequest& req);

	/** @brief Computes a stable synthetic inode hash for a virtual PhysFS path. */
	static std::uint64_t pathInode(std::string_view physFsPath) noexcept;

private:
	WasiStatus ensureWritablePreopen(std::size_t preopenIndex) const;
	WasiStatus flushEditBufferLocked(WasiOpenFile& file);
	WasiResult<std::vector<std::byte>> readAllBytes(std::string_view physFsPath) const;

	WasiConfig config_;
	PhysFS::System* physfs_ = nullptr;
	mutable std::mutex mutex_;
	Euph::Io::RandomDevice csprng_;
	Elv::Util::Rng insecureRng_;
	std::pair<std::uint64_t, std::uint64_t> insecureSeed_ { 0, 0 };
	std::size_t openSocketCount_ = 0;
	bool exited_ = false;
	std::int32_t exitCode_ = 0;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_WASI_HOSTCORE_HPP
