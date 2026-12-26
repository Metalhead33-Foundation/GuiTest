#include <Euphemy/Io/EuphSaveStorage.hpp>

#include <Elvavena/Util/Serialization/ElvChecksum.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <system_error>

#if defined(_WIN32)
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	include <windows.h>
#else
#	include <cerrno>
#	include <cstdio>
#	include <fcntl.h>
#	include <unistd.h>
#endif

namespace Euph {
namespace Io {

namespace {

constexpr std::uint8_t kEnvelopeMagic[4] = {'E', 'S', 'A', 'V'};
constexpr std::uint32_t kEnvelopeVersion = 1u;
constexpr std::string_view kSlotExtension = ".esav";
constexpr std::size_t kMaxSlotNameLength = 128;

std::atomic<std::uint64_t> gTempCounter{1};

bool isValidAppName(std::string_view appName) noexcept
{
	if (appName.empty() || appName.front() == '.') {
		return false;
	}
	if (appName.find('/') != std::string_view::npos
		|| appName.find('\\') != std::string_view::npos
		|| appName.find("..") != std::string_view::npos) {
		return false;
	}
	return true;
}

std::string getEnvNonEmpty(const char* name)
{
	const char* value = std::getenv(name);
	if (value == nullptr || value[0] == '\0') {
		return {};
	}
	return std::string(value);
}

void writeLe32(std::byte* dst, std::uint32_t value) noexcept
{
	dst[0] = std::byte{static_cast<unsigned char>(value & 0xFFu)};
	dst[1] = std::byte{static_cast<unsigned char>((value >> 8) & 0xFFu)};
	dst[2] = std::byte{static_cast<unsigned char>((value >> 16) & 0xFFu)};
	dst[3] = std::byte{static_cast<unsigned char>((value >> 24) & 0xFFu)};
}

std::uint32_t readLe32(const std::byte* src) noexcept
{
	return std::uint32_t(std::to_integer<unsigned char>(src[0]))
		| (std::uint32_t(std::to_integer<unsigned char>(src[1])) << 8)
		| (std::uint32_t(std::to_integer<unsigned char>(src[2])) << 16)
		| (std::uint32_t(std::to_integer<unsigned char>(src[3])) << 24);
}

std::uint64_t payloadSizeFromFileSize(std::uint64_t fileSize) noexcept
{
	return fileSize >= SaveStorage::kEnvelopeHeaderBytes
		? (fileSize - SaveStorage::kEnvelopeHeaderBytes)
		: fileSize;
}

std::uint64_t toUnixSeconds(const std::filesystem::file_time_type& time) noexcept
{
	try {
		const auto sysNow = std::chrono::system_clock::now();
		const auto fileNow = std::filesystem::file_time_type::clock::now();
		const auto sysTime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
			time - fileNow + sysNow);
		const auto secs = std::chrono::duration_cast<std::chrono::seconds>(sysTime.time_since_epoch()).count();
		return secs > 0 ? static_cast<std::uint64_t>(secs) : 0u;
	} catch (...) {
		return 0u;
	}
}

std::string makeTempPath(const std::string& rootDirectory, std::string_view slotName)
{
#if defined(_WIN32)
	const unsigned long pid = static_cast<unsigned long>(::GetCurrentProcessId());
#else
	const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
	const std::uint64_t seq = gTempCounter.fetch_add(1, std::memory_order_relaxed);
	std::filesystem::path dir(rootDirectory);
	std::string name = ".";
	name.append(slotName);
	name.append(".tmp.");
	name.append(std::to_string(pid));
	name.push_back('.');
	name.append(std::to_string(seq));
	return (dir / name).string();
}

SaveStorageStatus writeTempAndRename(
	const std::string& rootDirectory,
	const std::string& tempPath,
	const std::string& targetPath,
	std::span<const std::byte> header,
	std::span<const std::byte> payload,
	bool fsyncOnCommit)
{
#if defined(_WIN32)
	HANDLE handle = ::CreateFileA(
		tempPath.c_str(),
		GENERIC_WRITE,
		0,
		nullptr,
		CREATE_NEW,
		FILE_ATTRIBUTE_NORMAL,
		nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return SaveStorageStatus::IoError;
	}

	auto writeAll = [handle](std::span<const std::byte> bytes) -> bool {
		std::size_t offset = 0;
		while (offset < bytes.size()) {
			const DWORD chunk = static_cast<DWORD>(
				std::min<std::size_t>(bytes.size() - offset, 64u * 1024u * 1024u));
			DWORD written = 0;
			if (!::WriteFile(handle, bytes.data() + offset, chunk, &written, nullptr) || written == 0) {
				return false;
			}
			offset += written;
		}
		return true;
	};

	bool ok = writeAll(header) && writeAll(payload);
	if (ok && fsyncOnCommit) {
		ok = (::FlushFileBuffers(handle) != 0);
	}
	::CloseHandle(handle);

	if (!ok) {
		::DeleteFileA(tempPath.c_str());
		return SaveStorageStatus::IoError;
	}

	if (!::MoveFileExA(
			tempPath.c_str(),
			targetPath.c_str(),
			MOVEFILE_REPLACE_EXISTING | (fsyncOnCommit ? MOVEFILE_WRITE_THROUGH : 0u))) {
		::DeleteFileA(tempPath.c_str());
		return SaveStorageStatus::IoError;
	}
	(void)rootDirectory;
	return SaveStorageStatus::Ok;
#else
	const int fd = ::open(tempPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if (fd < 0) {
		return SaveStorageStatus::IoError;
	}

	auto writeAll = [fd](std::span<const std::byte> bytes) -> bool {
		std::size_t offset = 0;
		while (offset < bytes.size()) {
			const ssize_t n = ::write(fd, bytes.data() + offset, bytes.size() - offset);
			if (n < 0) {
				if (errno == EINTR) {
					continue;
				}
				return false;
			}
			if (n == 0) {
				return false;
			}
			offset += static_cast<std::size_t>(n);
		}
		return true;
	};

	bool ok = writeAll(header) && writeAll(payload);
	if (ok && fsyncOnCommit) {
		ok = (::fsync(fd) == 0);
	}
	if (::close(fd) != 0) {
		ok = false;
	}

	if (!ok) {
		::unlink(tempPath.c_str());
		return SaveStorageStatus::IoError;
	}

	if (::rename(tempPath.c_str(), targetPath.c_str()) != 0) {
		::unlink(tempPath.c_str());
		return SaveStorageStatus::IoError;
	}

	if (fsyncOnCommit) {
		const int dirFd = ::open(rootDirectory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (dirFd >= 0) {
			(void)::fsync(dirFd);
			::close(dirFd);
		}
	}
	return SaveStorageStatus::Ok;
#endif
}

SaveStorageStatus readAllFileBytes(const std::string& path, std::vector<std::byte>& out)
{
#if defined(_WIN32)
	HANDLE handle = ::CreateFileA(
		path.c_str(),
		GENERIC_READ,
		FILE_SHARE_READ,
		nullptr,
		OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL,
		nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		const DWORD err = ::GetLastError();
		return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
			? SaveStorageStatus::NotFound
			: SaveStorageStatus::IoError;
	}
	LARGE_INTEGER fileSize{};
	if (!::GetFileSizeEx(handle, &fileSize) || fileSize.QuadPart < 0) {
		::CloseHandle(handle);
		return SaveStorageStatus::IoError;
	}
	out.resize(static_cast<std::size_t>(fileSize.QuadPart));
	std::size_t offset = 0;
	while (offset < out.size()) {
		const DWORD chunk = static_cast<DWORD>(
			std::min<std::size_t>(out.size() - offset, 64u * 1024u * 1024u));
		DWORD readBytes = 0;
		if (!::ReadFile(handle, out.data() + offset, chunk, &readBytes, nullptr) || readBytes == 0) {
			::CloseHandle(handle);
			out.clear();
			return SaveStorageStatus::IoError;
		}
		offset += readBytes;
	}
	::CloseHandle(handle);
	return SaveStorageStatus::Ok;
#else
	const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return (errno == ENOENT) ? SaveStorageStatus::NotFound : SaveStorageStatus::IoError;
	}

	std::error_code ec;
	const auto fileSize = std::filesystem::file_size(path, ec);
	if (ec) {
		::close(fd);
		return SaveStorageStatus::IoError;
	}

	out.resize(static_cast<std::size_t>(fileSize));
	std::size_t offset = 0;
	while (offset < out.size()) {
		const ssize_t n = ::read(fd, out.data() + offset, out.size() - offset);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			::close(fd);
			out.clear();
			return SaveStorageStatus::IoError;
		}
		if (n == 0) {
			break;
		}
		offset += static_cast<std::size_t>(n);
	}
	::close(fd);
	out.resize(offset);
	return SaveStorageStatus::Ok;
#endif
}

} // namespace

std::string resolveUserDataDirectory(std::string_view appName, UserDataDirectoryKind kind)
{
	if (!isValidAppName(appName)) {
		return {};
	}

	std::filesystem::path base;
#if defined(_WIN32)
	if (kind == UserDataDirectoryKind::Config) {
		base = getEnvNonEmpty("APPDATA");
		if (base.empty()) {
			base = getEnvNonEmpty("LOCALAPPDATA");
		}
	} else {
		base = getEnvNonEmpty("LOCALAPPDATA");
		if (base.empty()) {
			base = getEnvNonEmpty("APPDATA");
		}
	}
	if (base.empty()) {
		base = getEnvNonEmpty("TEMP");
	}
	if (base.empty()) {
		base = ".";
	}
	base /= std::string(appName);
	if (kind == UserDataDirectoryKind::Cache) {
		base /= "cache";
	}
#elif defined(__ANDROID__)
	base = getEnvNonEmpty("MH_ANDROID_INTERNAL_STORAGE");
	if (base.empty()) {
		base = "/data/local/tmp";
	}
	base /= std::string(appName);
	switch (kind) {
	case UserDataDirectoryKind::SaveData: base /= "saves"; break;
	case UserDataDirectoryKind::Config: base /= "config"; break;
	case UserDataDirectoryKind::Cache: base /= "cache"; break;
	}
#elif defined(__APPLE__)
	std::string home = getEnvNonEmpty("HOME");
	if (home.empty()) {
		home = "/tmp";
	}
	base = std::move(home);
	switch (kind) {
	case UserDataDirectoryKind::SaveData: base /= "Library/Application Support"; break;
	case UserDataDirectoryKind::Config: base /= "Library/Preferences"; break;
	case UserDataDirectoryKind::Cache: base /= "Library/Caches"; break;
	}
	base /= std::string(appName);
#else
	std::string xdg;
	std::string fallbackSubdir;
	switch (kind) {
	case UserDataDirectoryKind::SaveData:
		xdg = getEnvNonEmpty("XDG_DATA_HOME");
		fallbackSubdir = ".local/share";
		break;
	case UserDataDirectoryKind::Config:
		xdg = getEnvNonEmpty("XDG_CONFIG_HOME");
		fallbackSubdir = ".config";
		break;
	case UserDataDirectoryKind::Cache:
		xdg = getEnvNonEmpty("XDG_CACHE_HOME");
		fallbackSubdir = ".cache";
		break;
	}

	if (!xdg.empty()) {
		base = std::move(xdg);
	} else {
		const std::string home = getEnvNonEmpty("HOME");
		if (!home.empty()) {
			base = std::filesystem::path(home) / fallbackSubdir;
		} else {
			base = "/tmp";
		}
	}
	base /= std::string(appName);
#endif
	return base.lexically_normal().string();
}

std::string_view saveStorageStatusName(SaveStorageStatus status) noexcept
{
	switch (status) {
	case SaveStorageStatus::Ok: return "ok";
	case SaveStorageStatus::InvalidSlotName: return "invalid_slot_name";
	case SaveStorageStatus::DirectoryError: return "directory_error";
	case SaveStorageStatus::QuotaExceeded: return "quota_exceeded";
	case SaveStorageStatus::IoError: return "io_error";
	case SaveStorageStatus::NotFound: return "not_found";
	case SaveStorageStatus::Corrupted: return "corrupted";
	}
	return "unknown";
}

SaveStorage::SaveStorage(SaveStorageConfig config)
	: config_(std::move(config))
{
}

bool SaveStorage::isValidSlotName(std::string_view slotName) noexcept
{
	if (slotName.empty() || slotName.size() > kMaxSlotNameLength) {
		return false;
	}
	if (slotName.front() == '.') {
		return false;
	}
	if (slotName.find("..") != std::string_view::npos) {
		return false;
	}
	for (const char ch : slotName) {
		const bool isAlphaNum = (ch >= 'a' && ch <= 'z')
			|| (ch >= 'A' && ch <= 'Z')
			|| (ch >= '0' && ch <= '9');
		const bool isPunct = (ch == '.' || ch == '_' || ch == '-');
		if (!isAlphaNum && !isPunct) {
			return false;
		}
	}
	return true;
}

std::string SaveStorage::slotPath(std::string_view slotName) const
{
	if (config_.rootDirectory.empty() || !isValidSlotName(slotName)) {
		return {};
	}
	std::string fileName(slotName);
	fileName.append(kSlotExtension);
	return (std::filesystem::path(config_.rootDirectory) / fileName).string();
}

SaveStorageStatus SaveStorage::writeRaw(
	std::string_view slotName,
	std::span<const std::byte> data) const
{
	if (!isValidSlotName(slotName)) {
		return SaveStorageStatus::InvalidSlotName;
	}
	if (config_.rootDirectory.empty()) {
		return SaveStorageStatus::DirectoryError;
	}

	const std::uint64_t payloadBytes = static_cast<std::uint64_t>(data.size());
	if (config_.maxSlotBytes > 0 && payloadBytes > config_.maxSlotBytes) {
		return SaveStorageStatus::QuotaExceeded;
	}

	const std::string targetPath = slotPath(slotName);
	if (config_.maxTotalBytes > 0) {
		std::uint64_t currentTotal = totalBytes();
		std::error_code ec;
		if (std::filesystem::exists(targetPath, ec) && !ec) {
			const auto existingFileSize = std::filesystem::file_size(targetPath, ec);
			if (!ec) {
				const std::uint64_t existingPayload = payloadSizeFromFileSize(existingFileSize);
				currentTotal = existingPayload <= currentTotal ? (currentTotal - existingPayload) : 0u;
			}
		}
		if (payloadBytes > config_.maxTotalBytes || currentTotal > config_.maxTotalBytes - payloadBytes) {
			return SaveStorageStatus::QuotaExceeded;
		}
	}

	std::error_code ec;
	std::filesystem::create_directories(config_.rootDirectory, ec);
	if (ec) {
		return SaveStorageStatus::DirectoryError;
	}

	std::byte header[kEnvelopeHeaderBytes] = {};
	std::memcpy(header, kEnvelopeMagic, sizeof(kEnvelopeMagic));
	writeLe32(header + 4, kEnvelopeVersion);
	writeLe32(header + 8, Elv::Util::crc32c(data));

	const std::string tempPath = makeTempPath(config_.rootDirectory, slotName);
	return writeTempAndRename(
		config_.rootDirectory,
		tempPath,
		targetPath,
		std::span<const std::byte>(header, sizeof(header)),
		data,
		config_.fsyncOnCommit);
}

SaveStorageStatus SaveStorage::readRaw(
	std::string_view slotName,
	std::vector<std::byte>& out) const
{
	out.clear();
	if (!isValidSlotName(slotName)) {
		return SaveStorageStatus::InvalidSlotName;
	}
	if (config_.rootDirectory.empty()) {
		return SaveStorageStatus::DirectoryError;
	}

	const std::string targetPath = slotPath(slotName);
	std::vector<std::byte> raw;
	const SaveStorageStatus readStatus = readAllFileBytes(targetPath, raw);
	if (readStatus != SaveStorageStatus::Ok) {
		return readStatus;
	}

	if (raw.size() < kEnvelopeHeaderBytes) {
		return SaveStorageStatus::Corrupted;
	}
	if (std::memcmp(raw.data(), kEnvelopeMagic, sizeof(kEnvelopeMagic)) != 0) {
		return SaveStorageStatus::Corrupted;
	}
	if (readLe32(raw.data() + 4) != kEnvelopeVersion) {
		return SaveStorageStatus::Corrupted;
	}

	const std::uint32_t expectedCrc = readLe32(raw.data() + 8);
	const std::span<const std::byte> payload(
		raw.data() + kEnvelopeHeaderBytes,
		raw.size() - kEnvelopeHeaderBytes);
	if (Elv::Util::crc32c(payload) != expectedCrc) {
		return SaveStorageStatus::Corrupted;
	}

	out.assign(payload.begin(), payload.end());
	return SaveStorageStatus::Ok;
}

SaveStorageStatus SaveStorage::writeArchive(
	std::string_view slotName,
	const std::function<bool(Elv::Io::VersionedArchiveWriter&)>& build,
	std::uint16_t minorVersion) const
{
	if (!isValidSlotName(slotName)) {
		return SaveStorageStatus::InvalidSlotName;
	}
	if (!build) {
		return SaveStorageStatus::IoError;
	}

	MemoryDevice memory(Elv::Io::Mode::READ_WRITE);
	Elv::Io::VersionedArchiveWriter writer(memory, std::string(slotName), minorVersion);
	if (!build(writer) || !writer.finish()) {
		return SaveStorageStatus::IoError;
	}

	const auto& buf = memory.getBuffer();
	return writeRaw(slotName, std::span<const std::byte>(buf.data(), buf.size()));
}

SaveStorageStatus SaveStorage::readArchive(
	std::string_view slotName,
	Elv::Io::VersionedArchiveReader& reader,
	std::vector<std::byte>& backingStorage) const
{
	const SaveStorageStatus status = readRaw(slotName, backingStorage);
	if (status != SaveStorageStatus::Ok) {
		return status;
	}

	ConstBufferDevice bufferDevice(std::span<const std::byte>(backingStorage.data(), backingStorage.size()));
	reader = Elv::Io::VersionedArchiveReader(bufferDevice);
	if (!reader.open()) {
		return SaveStorageStatus::Corrupted;
	}
	return SaveStorageStatus::Ok;
}

SaveStorageStatus SaveStorage::removeSlot(std::string_view slotName) const
{
	if (!isValidSlotName(slotName)) {
		return SaveStorageStatus::InvalidSlotName;
	}
	if (config_.rootDirectory.empty()) {
		return SaveStorageStatus::DirectoryError;
	}

	const std::string targetPath = slotPath(slotName);
	std::error_code ec;
	const bool removed = std::filesystem::remove(targetPath, ec);
	if (ec) {
		return SaveStorageStatus::IoError;
	}
	return removed ? SaveStorageStatus::Ok : SaveStorageStatus::NotFound;
}

bool SaveStorage::exists(std::string_view slotName) const
{
	const std::string targetPath = slotPath(slotName);
	if (targetPath.empty()) {
		return false;
	}
	std::error_code ec;
	return std::filesystem::exists(targetPath, ec) && !ec;
}

std::vector<SaveSlotInfo> SaveStorage::listSlots() const
{
	std::vector<SaveSlotInfo> result;
	if (config_.rootDirectory.empty()) {
		return result;
	}

	std::error_code ec;
	if (!std::filesystem::is_directory(config_.rootDirectory, ec) || ec) {
		return result;
	}

	for (const auto& entry : std::filesystem::directory_iterator(config_.rootDirectory, ec)) {
		if (ec) {
			break;
		}
		std::error_code entryEc;
		if (!entry.is_regular_file(entryEc) || entryEc) {
			continue;
		}
		const std::string filename = entry.path().filename().string();
		if (filename.empty() || filename.front() == '.') {
			continue;
		}
		if (filename.size() <= kSlotExtension.size()
			|| std::string_view(filename).substr(filename.size() - kSlotExtension.size()) != kSlotExtension) {
			continue;
		}
		const std::string_view stem(filename.data(), filename.size() - kSlotExtension.size());
		if (!isValidSlotName(stem)) {
			continue;
		}

		SaveSlotInfo info;
		info.name = std::string(stem);
		const auto fileSize = entry.file_size(entryEc);
		info.byteSize = entryEc ? 0u : payloadSizeFromFileSize(fileSize);
		entryEc.clear();
		const auto mtime = entry.last_write_time(entryEc);
		info.modifiedUnixSeconds = entryEc ? 0u : toUnixSeconds(mtime);
		result.push_back(std::move(info));
	}

	std::sort(result.begin(), result.end(),
		[](const SaveSlotInfo& a, const SaveSlotInfo& b) { return a.name < b.name; });
	return result;
}

std::uint64_t SaveStorage::totalBytes() const
{
	std::uint64_t sum = 0;
	for (const auto& slot : listSlots()) {
		sum += slot.byteSize;
	}
	return sum;
}

} // namespace Io
} // namespace Euph
