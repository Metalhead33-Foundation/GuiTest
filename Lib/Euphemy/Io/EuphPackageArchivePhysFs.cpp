#include <Euphemy/Io/EuphPackageArchivePhysFs.hpp>
#include <Euphemy/Io/EuphPackageArchive.hpp>
#include <physfs.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <set>
#include <utility>
#include <string>
#include <vector>

namespace Euph {
namespace Io {

namespace {

/// @brief A path as PhysicsFS spells it: no leading or trailing slash, `/` separators.
std::string relativePath(const char* path)
{
	std::string text = path == nullptr ? std::string() : std::string(path);
	while (!text.empty() && text.front() == '/')
		text.erase(text.begin());
	while (!text.empty() && text.back() == '/')
		text.pop_back();
	return text;
}

/// @brief A @ref PackageArchiveSource over a `PHYSFS_Io` (borrowed; seeks with 64-bit offsets).
class PhysFsSource final : public PackageArchiveSource {
public:
	PHYSFS_Io* io = nullptr;
	[[nodiscard]] std::uint64_t length() const noexcept override
	{
		if (io == nullptr || io->length == nullptr)
			return 0;
		const PHYSFS_sint64 got = io->length(io);
		return got > 0 ? static_cast<std::uint64_t>(got) : 0;
	}
	bool readAt(std::uint64_t offset, void* data, std::size_t bytes) override
	{
		if (io == nullptr || io->seek == nullptr || io->read == nullptr)
			return false;
		if (!io->seek(io, static_cast<PHYSFS_uint64>(offset)))
			return false;
		const PHYSFS_sint64 got = io->read(io, data, static_cast<PHYSFS_uint64>(bytes));
		return got == static_cast<PHYSFS_sint64>(bytes);
	}
};

/// @brief The key provider the archiver calls for an encrypted archive (empty: none installed).
PackageArchiveKeyProvider keyProvider;

/// @brief One mounted archive: its index, its directories and the `PHYSFS_Io` it was opened on.
struct ArchiveState {
	PHYSFS_Io* io = nullptr;
	PhysFsSource source;
	std::unique_ptr<PackageArchiveReader> archive;
	std::set<std::string> directories;
};

/// @brief One open file: its own duplicated `PHYSFS_Io`, source and entry device.
struct FileHandle {
	const PackageArchiveReader* archive = nullptr;
	const PackageArchiveEntry* entry = nullptr;
	PHYSFS_Io* io = nullptr;
	PhysFsSource source;
	std::unique_ptr<PackageArchiveEntryDevice> device;
};

PHYSFS_sint64 epakRead(PHYSFS_Io* io, void* buffer, PHYSFS_uint64 length)
{
	auto* handle = static_cast<FileHandle*>(io->opaque);
	if (handle == nullptr || handle->device == nullptr || length == 0)
		return 0;
	const std::size_t got = handle->device->read(buffer, 1, static_cast<std::size_t>(length));
	return static_cast<PHYSFS_sint64>(got);
}

PHYSFS_sint64 epakWrite(PHYSFS_Io* io, const void* buffer, PHYSFS_uint64 length)
{
	(void)io;
	(void)buffer;
	(void)length;
	return -1;
}

int epakSeek(PHYSFS_Io* io, PHYSFS_uint64 offset)
{
	auto* handle = static_cast<FileHandle*>(io->opaque);
	if (handle == nullptr || handle->device == nullptr || handle->entry == nullptr)
		return 0;
	if (offset > handle->entry->uncompressedSize)
		return 0;
	return handle->device->seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET) == 0 ? 1 : 0;
}

PHYSFS_sint64 epakTell(PHYSFS_Io* io)
{
	auto* handle = static_cast<FileHandle*>(io->opaque);
	return handle != nullptr && handle->device != nullptr ? handle->device->tell() : -1;
}

PHYSFS_sint64 epakLength(PHYSFS_Io* io)
{
	auto* handle = static_cast<FileHandle*>(io->opaque);
	return handle != nullptr && handle->entry != nullptr
		? static_cast<PHYSFS_sint64>(handle->entry->uncompressedSize)
		: -1;
}

int epakFlush(PHYSFS_Io* io)
{
	(void)io;
	return 1;
}

PHYSFS_Io* makeFileIo(const PackageArchiveReader* archive, const PackageArchiveEntry* entry,
		PHYSFS_Io* inner);

PHYSFS_Io* epakDuplicate(PHYSFS_Io* io)
{
	auto* handle = static_cast<FileHandle*>(io->opaque);
	if (handle == nullptr || handle->io == nullptr || handle->io->duplicate == nullptr)
		return nullptr;
	PHYSFS_Io* inner = handle->io->duplicate(handle->io);
	if (inner == nullptr)
		return nullptr;
	return makeFileIo(handle->archive, handle->entry, inner);
}

void epakDestroy(PHYSFS_Io* io)
{
	auto* handle = static_cast<FileHandle*>(io->opaque);
	if (handle != nullptr) {
		if (handle->io != nullptr && handle->io->destroy != nullptr)
			handle->io->destroy(handle->io);
		delete handle;
	}
	delete io;
}

PHYSFS_Io* makeFileIo(const PackageArchiveReader* archive, const PackageArchiveEntry* entry,
		PHYSFS_Io* inner)
{
	auto* io = new PHYSFS_Io();
	std::memset(io, 0, sizeof(PHYSFS_Io));
	auto* handle = new FileHandle();
	handle->archive = archive;
	handle->entry = entry;
	handle->io = inner;
	handle->source.io = inner;
	handle->device = std::make_unique<PackageArchiveEntryDevice>(handle->source, *archive, *entry);
	io->version = 0;
	io->opaque = handle;
	io->read = epakRead;
	io->write = epakWrite;
	io->seek = epakSeek;
	io->tell = epakTell;
	io->length = epakLength;
	io->duplicate = epakDuplicate;
	io->flush = epakFlush;
	io->destroy = epakDestroy;
	return io;
}

bool ioReadAt(PHYSFS_Io* io, PHYSFS_uint64 offset, void* data, std::size_t bytes)
{
	if (io == nullptr || io->seek == nullptr || io->read == nullptr)
		return false;
	if (!io->seek(io, offset))
		return false;
	return io->read(io, data, static_cast<PHYSFS_uint64>(bytes))
		== static_cast<PHYSFS_sint64>(bytes);
}

void* packageOpenArchive(PHYSFS_Io* io, const char* name, int forWrite, int* claimed)
{
	if (claimed != nullptr)
		*claimed = 0;
	if (forWrite != 0 || io == nullptr || io->length == nullptr)
		return nullptr;
	const PHYSFS_sint64 total = io->length(io);
	if (total < static_cast<PHYSFS_sint64>(PackageArchiveHeaderBytes + PackageArchiveFooterBytes))
		return nullptr;
	std::uint8_t header[4] {};
	std::uint8_t footer[4] {};
	if (!ioReadAt(io, 0, header, sizeof(header))
			|| !ioReadAt(io, static_cast<PHYSFS_uint64>(total) - sizeof(footer), footer,
					sizeof(footer)))
		return nullptr;
	// `EPAK` at the front and `KAPE` at the tail: anything else is not ours to claim.
	static constexpr std::uint8_t kHeader[4] { 'E', 'P', 'A', 'K' };
	static constexpr std::uint8_t kFooter[4] { 'K', 'A', 'P', 'E' };
	if (std::memcmp(header, kHeader, sizeof(kHeader)) != 0
			|| std::memcmp(footer, kFooter, sizeof(kFooter)) != 0)
		return nullptr;
	if (claimed != nullptr)
		*claimed = 1;
	auto state = std::make_unique<ArchiveState>();
	state->io = io;
	state->source.io = io;
	// An encrypted archive asks the installed provider for its key; nothing else can carry one.
	std::array<std::byte, PackageArchiveKeyBytes> key {};
	std::span<const std::byte> keySpan;
	if (keyProvider != nullptr) {
		if (keyProvider(name == nullptr ? std::string() : std::string(name), key))
			keySpan = key;
	}
	PackageArchiveReader::OpenResult result = PackageArchiveReader::open(state->source, keySpan);
	if (!result.ok()) {
		PHYSFS_setErrorCode(result.status == PackageArchiveStatus::KeyRequired
				? PHYSFS_ERR_BAD_PASSWORD
				: PHYSFS_ERR_CORRUPT);
		return nullptr;
	}
	state->archive = std::move(result.archive);
	state->directories.insert(std::string());
	for (const PackageArchiveEntry& entry : state->archive->entries()) {
		std::size_t slash = entry.path.find('/');
		while (slash != std::string::npos) {
			state->directories.insert(entry.path.substr(0, slash));
			slash = entry.path.find('/', slash + 1);
		}
	}
	return state.release();
}

PHYSFS_EnumerateCallbackResult packageEnumerate(void* opaque, const char* dirname,
		PHYSFS_EnumerateCallback callback, const char* origdir, void* callbackdata)
{
	auto* state = static_cast<ArchiveState*>(opaque);
	if (state == nullptr || state->archive == nullptr || callback == nullptr)
		return PHYSFS_ENUM_ERROR;
	const std::string directory = relativePath(dirname);
	if (state->directories.count(directory) == 0) {
		PHYSFS_setErrorCode(PHYSFS_ERR_NOT_FOUND);
		return PHYSFS_ENUM_ERROR;
	}
	const std::string prefix = directory.empty() ? std::string() : directory + "/";
	std::vector<std::string> children;
	for (const PackageArchiveEntry& entry : state->archive->entries()) {
		if (entry.path.size() <= prefix.size()
				|| entry.path.compare(0, prefix.size(), prefix) != 0)
			continue;
		const std::string rest = entry.path.substr(prefix.size());
		if (rest.find('/') == std::string::npos)
			children.push_back(rest);
	}
	for (const std::string& known : state->directories) {
		if (known.empty() || known == directory)
			continue;
		const std::size_t slash = known.rfind('/');
		const std::string parent
			= slash == std::string::npos ? std::string() : known.substr(0, slash);
		if (parent == directory)
			children.push_back(slash == std::string::npos ? known : known.substr(slash + 1));
	}
	std::sort(children.begin(), children.end());
	children.erase(std::unique(children.begin(), children.end()), children.end());
	for (const std::string& child : children) {
		const PHYSFS_EnumerateCallbackResult result = callback(callbackdata, origdir, child.c_str());
		if (result == PHYSFS_ENUM_STOP)
			return PHYSFS_ENUM_STOP;
		if (result != PHYSFS_ENUM_OK) {
			PHYSFS_setErrorCode(PHYSFS_ERR_APP_CALLBACK);
			return PHYSFS_ENUM_ERROR;
		}
	}
	return PHYSFS_ENUM_OK;
}

PHYSFS_Io* packageOpenRead(void* opaque, const char* fnm)
{
	auto* state = static_cast<ArchiveState*>(opaque);
	if (state == nullptr || state->archive == nullptr || fnm == nullptr || state->io == nullptr
			|| state->io->duplicate == nullptr)
		return nullptr;
	const PackageArchiveEntry* entry = state->archive->find(relativePath(fnm));
	if (entry == nullptr) {
		PHYSFS_setErrorCode(PHYSFS_ERR_NOT_FOUND);
		return nullptr;
	}
	PHYSFS_Io* inner = state->io->duplicate(state->io);
	if (inner == nullptr)
		return nullptr;
	return makeFileIo(state->archive.get(), entry, inner);
}

int packageStat(void* opaque, const char* fn, PHYSFS_Stat* stat)
{
	auto* state = static_cast<ArchiveState*>(opaque);
	if (state == nullptr || state->archive == nullptr || fn == nullptr || stat == nullptr)
		return 0;
	std::memset(stat, 0, sizeof(PHYSFS_Stat));
	const std::string path = relativePath(fn);
	if (path.empty() || state->directories.count(path) != 0) {
		stat->filetype = PHYSFS_FILETYPE_DIRECTORY;
		stat->readonly = 1;
		return 1;
	}
	const PackageArchiveEntry* entry = state->archive->find(path);
	if (entry == nullptr)
		return 0;
	stat->filesize = static_cast<PHYSFS_sint64>(entry->uncompressedSize);
	stat->modtime = static_cast<PHYSFS_sint64>(entry->modTime);
	stat->createtime = 0;
	stat->accesstime = 0;
	stat->filetype = PHYSFS_FILETYPE_REGULAR;
	stat->readonly = 1;
	return 1;
}

PHYSFS_Io* packageOpenWrite(void* opaque, const char* filename)
{
	(void)opaque;
	(void)filename;
	PHYSFS_setErrorCode(PHYSFS_ERR_READ_ONLY);
	return nullptr;
}

int packageRemove(void* opaque, const char* filename)
{
	(void)opaque;
	(void)filename;
	PHYSFS_setErrorCode(PHYSFS_ERR_READ_ONLY);
	return 0;
}

void packageCloseArchive(void* opaque)
{
	delete static_cast<ArchiveState*>(opaque);
}

/// @brief The archiver PhysicsFS registers; read-only, so the four write hooks always refuse.
const PHYSFS_Archiver kPackageArchiver = {
	0,
	{ "epak", "EPAK package archive", "GuiTest", "", 0 },
	packageOpenArchive,
	packageEnumerate,
	packageOpenRead,
	packageOpenWrite,
	packageOpenWrite,
	packageRemove,
	packageRemove,
	packageStat,
	packageCloseArchive
};

} // namespace

bool registerPackageArchiveArchiver()
{
	return PHYSFS_registerArchiver(&kPackageArchiver) != 0;
}

bool unregisterPackageArchiveArchiver()
{
	return PHYSFS_deregisterArchiver("epak") != 0;
}

bool setPackageArchiveKeyProvider(PackageArchiveKeyProvider provider)
{
	keyProvider = std::move(provider);
	return true;
}

} // namespace Io
} // namespace Euph
