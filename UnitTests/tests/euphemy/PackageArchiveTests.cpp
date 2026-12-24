/**
 * @file PackageArchiveTests.cpp
 * @brief Round-trip, corruption and PhysicsFS-mount tests for the `.epak` archive container.
 *
 * The container (`docs/ASSET_STREAMING.md` §4) is a list of files in Zstd chunks behind an
 * embedded `ElvVersionedArchive` manifest. These tests pin the round trip, the raw-chunk
 * fallback, determinism, the entry device, every refusal path the reader names, and the
 * `PHYSFS_Archiver` that mounts the thing.
 */
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphPackageArchive.hpp>
#include <Euphemy/Io/EuphPackageArchivePhysFs.hpp>
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <physfs.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using Euph::Io::MemoryDevice;
using Euph::Io::PackageArchiveDeviceSource;
using Euph::Io::PackageArchiveEntry;
using Euph::Io::PackageArchiveReader;
using Euph::Io::PackageArchiveStatus;
using Euph::Io::PackageArchiveWriter;

using File = std::pair<std::string, std::vector<std::byte>>;

/// @brief A valid manifest: package name, version, one dependency and one tagged field.
std::vector<std::byte> manifest(std::string name, std::uint16_t version = 3)
{
	MemoryDevice device(Elv::Io::Mode::WRITE);
	Elv::Io::VersionedArchiveWriter writer(device, std::move(name), version);
	writer.setDependencies({ { "base", 1 } });
	writer.write("kind", 0x4B494E44u, std::string("test"));
	writer.finish();
	std::vector<std::byte> bytes;
	device.yield(bytes);
	return bytes;
}

/// @brief @p count copies of @p value: a chunk that compresses.
std::vector<std::byte> repeating(std::size_t count, std::uint8_t value)
{
	return std::vector<std::byte>(count, std::byte { value });
}

/// @brief xorshift bytes: a chunk that does not compress and must be stored raw.
std::vector<std::byte> noise(std::size_t count, std::uint32_t seed)
{
	std::vector<std::byte> bytes(count);
	std::uint32_t state = seed == 0 ? 1u : seed;
	for (std::size_t index = 0; index < count; ++index) {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		bytes[index] = std::byte(state & 0xFFu);
	}
	return bytes;
}

/// @brief Packs @p files at @p chunkSize with the standard manifest.
std::vector<std::byte> pack(const std::vector<File>& files, std::uint32_t chunkSize)
{
	MemoryDevice device(Elv::Io::Mode::WRITE);
	PackageArchiveWriter writer(device, chunkSize);
	const std::vector<std::byte> manifestBytes = manifest("demo");
	if (!writer.setManifest(manifestBytes))
		return {};
	for (const File& file : files) {
		if (!writer.addFile(file.first, file.second))
			return {};
	}
	if (!writer.finish())
		return {};
	std::vector<std::byte> bytes;
	device.yield(bytes);
	return bytes;
}

/// @brief Big-endian u64 read for the footer fields a corruption test patches.
std::uint64_t readU64(const std::vector<std::byte>& bytes, std::size_t offset)
{
	std::uint64_t value = 0;
	for (std::size_t index = 0; index < 8; ++index)
		value = (value << 8) | std::to_integer<std::uint64_t>(bytes[offset + index]);
	return value;
}

/// @brief The status @p bytes reports when opened, with the message.
PackageArchiveStatus statusOf(std::vector<std::byte> bytes)
{
	MemoryDevice device(Elv::Io::Mode::READ, std::move(bytes));
	PackageArchiveDeviceSource source(device);
	const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
	return opened.status;
}

} // namespace

TEST_CASE("An epak container round-trips its files and its manifest", "[epak]")
{
	const std::vector<File> files {
		{ "assets/empty.bin", {} },
		{ "assets/exact.bin", repeating(4096, 0x41) },
		{ "assets/large.bin", repeating(4096 * 2 + 37, 0x42) },
		{ "assets/noisy.bin", noise(4096, 0x5EED) },
		{ "readme.txt", { std::byte { 'h' }, std::byte { 'i' } } },
	};
	const std::vector<std::byte> bytes = pack(files, 4096);
	REQUIRE(bytes.size() > 100);
	MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
	PackageArchiveDeviceSource source(device);
	const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
	REQUIRE(opened.ok());
	const PackageArchiveReader& archive = *opened.archive;
	CHECK(archive.packageName() == "demo");
	CHECK(archive.packageMinorVersion() == 3u);
	REQUIRE(archive.dependencies().size() == 1u);
	CHECK(archive.dependencies().front().name == "base");
	CHECK(archive.entryCount() == files.size());
	CHECK(archive.chunkSize() == 4096u);
	for (const File& file : files) {
		const PackageArchiveEntry* entry = archive.find(file.first);
		REQUIRE(entry != nullptr);
		CHECK(entry->uncompressedSize == file.second.size());
		std::vector<std::byte> read;
		REQUIRE(archive.readEntry(file.first, read) == PackageArchiveStatus::Ok);
		CHECK(read == file.second);
	}
	CHECK(archive.find("assets/missing.bin") == nullptr);
	const PackageArchiveEntry* noisyEntry = archive.find("assets/noisy.bin");
	REQUIRE(noisyEntry != nullptr);
	CHECK(archive.chunkStoredRaw(noisyEntry->firstChunkIndex));
	const PackageArchiveEntry* largeEntry = archive.find("assets/large.bin");
	REQUIRE(largeEntry != nullptr);
	CHECK_FALSE(archive.chunkStoredRaw(largeEntry->firstChunkIndex));
	CHECK(largeEntry->chunkCount == 3u);
	CHECK(archive.find("assets/empty.bin")->chunkCount == 0u);
	// A copy of the same tree packs to the same bytes.
	CHECK(pack(files, 4096) == bytes);
}

TEST_CASE("An entry device reads through chunk boundaries", "[epak]")
{
	const std::vector<std::byte> large = repeating(4096 * 2 + 37, 0x42);
	const std::vector<std::byte> bytes = pack({ { "large.bin", large } }, 4096);
	MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
	PackageArchiveDeviceSource source(device);
	const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
	REQUIRE(opened.ok());
	std::unique_ptr<Elv::Io::Device> entry;
	REQUIRE(opened.archive->openEntryDevice("large.bin", entry) == PackageArchiveStatus::Ok);
	REQUIRE(entry != nullptr);
	CHECK(entry->size() == large.size());
	std::vector<std::byte> whole(large.size());
	CHECK(entry->read(whole.data(), 1, whole.size()) == large.size());
	CHECK(whole == large);
	REQUIRE(entry->seek(4090, Elv::Io::SeekOrigin::SET) == 0);
	std::vector<std::byte> slice(20);
	CHECK(entry->read(slice.data(), 1, slice.size()) == slice.size());
	CHECK(std::equal(slice.begin(), slice.end(), large.begin() + 4090));
	CHECK(entry->tell() == 4110);
	CHECK(entry->seek(static_cast<long>(large.size()) + 1, Elv::Io::SeekOrigin::SET) == -1);
	REQUIRE(entry->seek(-4, Elv::Io::SeekOrigin::END) == 0);
	CHECK(entry->read(slice.data(), 1, slice.size()) == 4u);
	std::unique_ptr<Elv::Io::Device> missing;
	CHECK(opened.archive->openEntryDevice("nope", missing) == PackageArchiveStatus::BadLayout);
}

TEST_CASE("An epak reader refuses what it cannot trust", "[epak]")
{
	const std::vector<std::byte> good = pack({ { "a.bin", repeating(100, 0x21) } }, 4096);
	REQUIRE(good.size() > 100);
	CHECK(statusOf(std::vector<std::byte>(good.begin(), good.begin() + 40))
		== PackageArchiveStatus::Truncated);
	std::vector<std::byte> foreign = good;
	foreign[0] = std::byte { 'X' };
	CHECK(statusOf(foreign) == PackageArchiveStatus::BadMagic);
	std::vector<std::byte> major = good;
	major[5] = std::byte { 2 };
	CHECK(statusOf(major) == PackageArchiveStatus::UnsupportedVersion);
	std::vector<std::byte> flags = good;
	flags[9] = std::byte { 1 };
	CHECK(statusOf(flags) == PackageArchiveStatus::BadLayout);
	std::vector<std::byte> checksum = good;
	checksum[checksum.size() - 40] ^= std::byte { 0xFF };
	CHECK(statusOf(checksum) == PackageArchiveStatus::BadLayout);
	std::vector<std::byte> magic = good;
	magic[magic.size() - 1] = std::byte { 'X' };
	CHECK(statusOf(magic) == PackageArchiveStatus::BadMagic);
	// A chunk table word that understates the first chunk moves every later offset.
	std::vector<std::byte> chunkTable = good;
	const std::size_t tableOffset = static_cast<std::size_t>(readU64(good, good.size() - 52));
	chunkTable[tableOffset + 3] = std::byte { 1 };
	{
		MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(chunkTable));
		PackageArchiveDeviceSource source(device);
		const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
		REQUIRE(opened.ok());
		std::vector<std::byte> read;
		CHECK(opened.archive->readEntry("a.bin", read) == PackageArchiveStatus::BadChunk);
	}
}

TEST_CASE("The epak archiver mounts through PhysicsFS", "[epak]")
{
	const std::vector<std::byte> nested = noise(9000, 0xC0FFEE);
	const std::vector<File> files {
		{ "dir/a.txt", { std::byte { 'h' }, std::byte { 'i' } } },
		{ "dir/sub/b.bin", nested },
	};
	const std::vector<std::byte> bytes = pack(files, 4096);
	REQUIRE(bytes.size() > 100);
	const std::filesystem::path path
		= std::filesystem::temp_directory_path() / "epak_unit_test.epak";
	{
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		REQUIRE(file.good());
		file.write(reinterpret_cast<const char*>(bytes.data()),
				static_cast<std::streamsize>(bytes.size()));
	}
	REQUIRE(PHYSFS_init("UnitTests") != 0);
	REQUIRE(Euph::Io::registerPackageArchiveArchiver());
	REQUIRE(PHYSFS_mount(path.string().c_str(), "/pack", 0) != 0);
	CHECK(PHYSFS_exists("/pack/dir/a.txt") != 0);
	CHECK(PHYSFS_exists("/pack/dir/sub/b.bin") != 0);
	CHECK(PHYSFS_exists("/pack/nope.bin") == 0);
	PHYSFS_File* file = PHYSFS_openRead("/pack/dir/sub/b.bin");
	REQUIRE(file != nullptr);
	REQUIRE(PHYSFS_fileLength(file) == static_cast<PHYSFS_sint64>(nested.size()));
	std::vector<std::byte> read(nested.size());
	CHECK(PHYSFS_readBytes(file, read.data(), static_cast<PHYSFS_uint64>(read.size()))
		== static_cast<PHYSFS_sint64>(read.size()));
	CHECK(PHYSFS_close(file) != 0);
	CHECK(read == nested);
	PHYSFS_Stat stat {};
	REQUIRE(PHYSFS_stat("/pack/dir/a.txt", &stat) != 0);
	CHECK(stat.filetype == PHYSFS_FILETYPE_REGULAR);
	CHECK(stat.filesize == 2);
	REQUIRE(PHYSFS_stat("/pack/dir", &stat) != 0);
	CHECK(stat.filetype == PHYSFS_FILETYPE_DIRECTORY);
	char** listed = PHYSFS_enumerateFiles("/pack/dir");
	REQUIRE(listed != nullptr);
	std::vector<std::string> names;
	for (std::size_t index = 0; listed[index] != nullptr; ++index)
		names.emplace_back(listed[index]);
	PHYSFS_freeList(listed);
	std::sort(names.begin(), names.end());
	CHECK(names == std::vector<std::string> { "a.txt", "sub" });
	CHECK(PHYSFS_unmount(path.string().c_str()) != 0);
	CHECK(Euph::Io::unregisterPackageArchiveArchiver());
	PHYSFS_deinit();
	std::filesystem::remove(path);
}
