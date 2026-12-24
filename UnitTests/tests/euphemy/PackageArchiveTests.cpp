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
#include <Elvavena/Util/Serialization/ElvChecksum.hpp>
#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <physfs.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Euph::Io::MemoryDevice;
using Euph::Io::PackageArchiveDeviceSource;
using Euph::Io::PackageArchiveEntry;
using Euph::Io::PackageArchiveReader;
using Euph::Io::PackageArchiveSaltBytes;
using Euph::Io::PackageArchiveSource;
using Euph::Io::PackageArchiveStatus;
using Euph::Io::PackageArchiveWriter;

using File = std::pair<std::string, std::vector<std::byte>>;

/// @brief A source over a byte vector that records every range it was asked for.
class CountingSource final : public PackageArchiveSource {
public:
	explicit CountingSource(std::vector<std::byte> bytes) : bytes_(std::move(bytes)) {}
	[[nodiscard]] std::uint64_t length() const noexcept override { return bytes_.size(); }
	bool readAt(std::uint64_t offset, void* data, std::size_t bytes) override
	{
		if (offset + bytes > bytes_.size())
			return false;
		reads.emplace_back(offset, bytes);
		std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(offset), bytes,
				static_cast<std::byte*>(data));
		return true;
	}
	std::vector<std::pair<std::uint64_t, std::size_t>> reads;

private:
	std::vector<std::byte> bytes_;
};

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

/// @brief Packs @p files encrypted with @p key and a fixed @p salt (major 2).
std::vector<std::byte> packEncrypted(const std::vector<File>& files,
		const std::array<std::byte, Euph::Io::PackageArchiveKeyBytes>& key,
		const std::array<std::byte, PackageArchiveSaltBytes>& salt,
		std::uint32_t chunkSize = 4096)
{
	MemoryDevice device(Elv::Io::Mode::WRITE);
	PackageArchiveWriter writer(device, chunkSize);
	if (!writer.setEncryptionKey(key) || !writer.setEncryptionSalt(salt))
		return {};
	const std::vector<std::byte> manifestBytes = manifest("vault");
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

/// @brief A key made of one repeated byte, so a test can name two distinct keys.
std::array<std::byte, Euph::Io::PackageArchiveKeyBytes> keyOf(std::uint8_t value)
{
	std::array<std::byte, Euph::Io::PackageArchiveKeyBytes> key {};
	key.fill(std::byte { value });
	return key;
}

/// @brief A salt made of one repeated byte.
std::array<std::byte, PackageArchiveSaltBytes> saltOf(std::uint8_t value)
{
	std::array<std::byte, PackageArchiveSaltBytes> salt {};
	salt.fill(std::byte { value });
	return salt;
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
	major[5] = std::byte { 3 };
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
	// Two threads read two files of the one mounted archive: each handle has its own cursor.
	{
		std::vector<std::byte> threadBytes[2];
		bool bothOk[2] = { false, false };
		std::thread first([&]() {
			PHYSFS_File* handle = PHYSFS_openRead("/pack/dir/sub/b.bin");
			if (handle == nullptr)
				return;
			threadBytes[0].resize(nested.size());
			bothOk[0] = PHYSFS_readBytes(handle, threadBytes[0].data(),
					static_cast<PHYSFS_uint64>(threadBytes[0].size()))
					== static_cast<PHYSFS_sint64>(nested.size())
				&& PHYSFS_close(handle) != 0;
		});
		std::thread second([&]() {
			PHYSFS_File* handle = PHYSFS_openRead("/pack/dir/a.txt");
			if (handle == nullptr)
				return;
			threadBytes[1].resize(files[0].second.size());
			bothOk[1] = PHYSFS_readBytes(handle, threadBytes[1].data(),
					static_cast<PHYSFS_uint64>(threadBytes[1].size()))
					== static_cast<PHYSFS_sint64>(files[0].second.size())
				&& PHYSFS_close(handle) != 0;
		});
		first.join();
		second.join();
		CHECK(bothOk[0]);
		CHECK(bothOk[1]);
		CHECK(threadBytes[0] == nested);
		CHECK(threadBytes[1] == files[0].second);
	}
	CHECK(PHYSFS_unmount(path.string().c_str()) != 0);
	CHECK(Euph::Io::unregisterPackageArchiveArchiver());
	PHYSFS_deinit();
	std::filesystem::remove(path);
}

TEST_CASE("An encrypted epak round-trips and refuses anything less", "[epak]")
{
	const std::vector<File> files {
		{ "secret/notes.txt", repeating(5000, 0x7A) },
		{ "secret/noise.bin", noise(5000, 0xBEEF) },
	};
	const std::vector<std::byte> bytes = packEncrypted(files, keyOf(0x42), saltOf(0x11));
	REQUIRE(bytes.size() > 100);
	// One key with another salt must not reproduce the archive: nonces depend on the salt.
	CHECK(packEncrypted(files, keyOf(0x42), saltOf(0x22)) != bytes);
	{
		MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
		PackageArchiveDeviceSource source(device);
		const PackageArchiveReader::OpenResult opened
			= PackageArchiveReader::open(source, keyOf(0x42));
		REQUIRE(opened.ok());
		const PackageArchiveReader& archive = *opened.archive;
		CHECK(archive.encrypted());
		CHECK(archive.majorVersion() == Euph::Io::PackageArchiveMajorExtended);
		CHECK(archive.packageName() == "vault");
		CHECK(archive.salt() == saltOf(0x11));
		REQUIRE(archive.entryCount() == files.size());
		for (const File& file : files) {
			std::vector<std::byte> read;
			REQUIRE(archive.readEntry(file.first, read) == PackageArchiveStatus::Ok);
			CHECK(read == file.second);
		}
		std::unique_ptr<Elv::Io::Device> entry;
		REQUIRE(archive.openEntryDevice("secret/noise.bin", entry) == PackageArchiveStatus::Ok);
		std::vector<std::byte> viaDevice(files[1].second.size());
		CHECK(entry->read(viaDevice.data(), 1, viaDevice.size()) == viaDevice.size());
		CHECK(viaDevice == files[1].second);
	}
	auto openStatus = [&bytes](std::span<const std::byte> key) {
		MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
		PackageArchiveDeviceSource source(device);
		return PackageArchiveReader::open(source, key).status;
	};
	CHECK(openStatus({}) == PackageArchiveStatus::KeyRequired);
	CHECK(openStatus(keyOf(0x42)) == PackageArchiveStatus::Ok);
	CHECK(openStatus(keyOf(0x43)) == PackageArchiveStatus::BadLayout);
	std::vector<std::byte> shortKey(8, std::byte { 1 });
	CHECK(openStatus(shortKey) == PackageArchiveStatus::BadLayout);
	// A changed ciphertext byte fails authentication rather than decoding to mush.
	std::vector<std::byte> tampered = bytes;
	tampered[40] ^= std::byte { 0x01 };
	{
		MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(tampered));
		PackageArchiveDeviceSource source(device);
		const PackageArchiveReader::OpenResult opened
			= PackageArchiveReader::open(source, keyOf(0x42));
		REQUIRE(opened.ok());
		std::vector<std::byte> read;
		CHECK(opened.archive->readEntry("secret/notes.txt", read)
			== PackageArchiveStatus::BadChunk);
	}
}

TEST_CASE("Identical files share their chunks", "[epak]")
{
	const std::vector<std::byte> payload = repeating(4096 + 100, 0x5A);
	const std::vector<File> files {
		{ "copy_a.bin", payload },
		{ "copy_b.bin", payload },
		{ "other.bin", repeating(4096 + 100, 0x5B) },
	};
	MemoryDevice device(Elv::Io::Mode::WRITE);
	PackageArchiveWriter writer(device, 4096);
	const std::vector<std::byte> manifestBytes = manifest("dedupe");
	REQUIRE(writer.setManifest(manifestBytes));
	for (const File& file : files)
		REQUIRE(writer.addFile(file.first, file.second));
	REQUIRE(writer.finish());
	CHECK(writer.deduplicatedFiles() == 1u);
	std::vector<std::byte> bytes;
	device.yield(bytes);
	MemoryDevice readerDevice(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
	PackageArchiveDeviceSource source(readerDevice);
	const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
	REQUIRE(opened.ok());
	const PackageArchiveReader& archive = *opened.archive;
	CHECK(archive.totalChunks() == 4u); // two per distinct payload, not six
	const PackageArchiveEntry* first = archive.find("copy_a.bin");
	const PackageArchiveEntry* second = archive.find("copy_b.bin");
	REQUIRE(first != nullptr);
	REQUIRE(second != nullptr);
	CHECK(first->firstChunkIndex == second->firstChunkIndex);
	CHECK(first->chunkCount == second->chunkCount);
	for (const File& file : files) {
		std::vector<std::byte> read;
		REQUIRE(archive.readEntry(file.first, read) == PackageArchiveStatus::Ok);
		CHECK(read == file.second);
	}
}

TEST_CASE("A read touches only the chunk it needs", "[epak]")
{
	const std::vector<std::byte> payload = noise(4096 * 4, 0xD00D);
	CountingSource source(pack({ { "big.bin", payload } }, 4096));
	const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
	REQUIRE(opened.ok());
	const PackageArchiveReader& archive = *opened.archive;
	std::unique_ptr<Elv::Io::Device> entry;
	REQUIRE(archive.openEntryDevice("big.bin", entry) == PackageArchiveStatus::Ok);
	source.reads.clear();
	std::vector<std::byte> slice(16);
	REQUIRE(entry->seek(4096 * 2 + 10, Elv::Io::SeekOrigin::SET) == 0);
	REQUIRE(entry->read(slice.data(), 1, slice.size()) == slice.size());
	CHECK(std::equal(slice.begin(), slice.end(), payload.begin() + 4096 * 2 + 10));
	// One chunk read: nothing before chunk 2 and nothing after it.
	REQUIRE(source.reads.size() == 1u);
	CHECK(source.reads.front().first >= archive.chunkOffset(2));
	CHECK(source.reads.front().first + source.reads.front().second
		<= archive.chunkOffset(3));
}

TEST_CASE("The writer refuses a path it would have to rewrite", "[epak]")
{
	MemoryDevice device(Elv::Io::Mode::WRITE);
	PackageArchiveWriter writer(device, 4096);
	const std::vector<std::byte> manifestBytes = manifest("paths");
	REQUIRE(writer.setManifest(manifestBytes));
	const std::vector<std::byte> content { std::byte { 1 } };
	CHECK_FALSE(writer.addFile("", content));
	CHECK_FALSE(writer.addFile("/absolute.bin", content));
	CHECK_FALSE(writer.addFile("dir/", content));
	CHECK_FALSE(writer.addFile("a//b.bin", content));
	CHECK_FALSE(writer.addFile("a/../b.bin", content));
	CHECK_FALSE(writer.addFile("./a.bin", content));
	// UTF-8, spaces and a long path are ordinary names.
	const std::string longPath = "deep/" + std::string(160, 'x') + "/leaf.bin";
	const std::vector<File> good {
		{ "t\u00e1r/\u00e9kezet \u00e9s sz\u00f3k\u00f6z.bin", content },
		{ longPath, content },
	};
	for (const File& file : good)
		REQUIRE(writer.addFile(file.first, file.second));
	REQUIRE(writer.finish());
	std::vector<std::byte> bytes;
	device.yield(bytes);
	MemoryDevice readerDevice(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
	PackageArchiveDeviceSource source(readerDevice);
	const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
	REQUIRE(opened.ok());
	for (const File& file : good)
		CHECK(opened.archive->find(file.first) != nullptr);
}

TEST_CASE("The header and footer are big-endian on the wire", "[epak]")
{
	const std::vector<std::byte> bytes = pack({ { "a.bin", repeating(64, 0x31) } }, 4096);
	REQUIRE(bytes.size() > 100);
	auto byteAt = [&bytes](std::size_t at) { return std::to_integer<unsigned>(bytes[at]); };
	// 'EPAK'
	CHECK(byteAt(0) == 'E');
	CHECK(byteAt(1) == 'P');
	CHECK(byteAt(2) == 'A');
	CHECK(byteAt(3) == 'K');
	// major 1 big-endian, then minor 0, flags 0, reserved 0, chunkSize 0x00001000 (4096)
	CHECK(byteAt(4) == 0);
	CHECK(byteAt(5) == 1);
	CHECK(byteAt(12) == 0);
	CHECK(byteAt(13) == 0);
	CHECK(byteAt(14) == 0x10);
	CHECK(byteAt(15) == 0);
	// 'KAPE' at the tail
	CHECK(byteAt(bytes.size() - 4) == 'K');
	CHECK(byteAt(bytes.size() - 3) == 'A');
	CHECK(byteAt(bytes.size() - 2) == 'P');
	CHECK(byteAt(bytes.size() - 1) == 'E');
	// The whole container is pinned: a layout change moves this number.
	CHECK(Elv::Util::fnv1a64(bytes) == 0xe52e41bb5675ca4dull);
}

TEST_CASE("An encrypted epak mounts when the key provider hands over the key", "[epak]")
{
	const std::vector<File> files {
		{ "vault/a.txt", { std::byte { 's' }, std::byte { 'e' }, std::byte { 'c' } } },
	};
	const std::vector<std::byte> bytes = packEncrypted(files, keyOf(0x77), saltOf(0x33));
	REQUIRE(bytes.size() > 100);
	const std::filesystem::path path
		= std::filesystem::temp_directory_path() / "epak_encrypted_test.epak";
	{
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		REQUIRE(file.good());
		file.write(reinterpret_cast<const char*>(bytes.data()),
				static_cast<std::streamsize>(bytes.size()));
	}
	REQUIRE(PHYSFS_init("UnitTests") != 0);
	REQUIRE(Euph::Io::registerPackageArchiveArchiver());
	// No provider: the TOC cannot be authenticated, so the mount is refused.
	CHECK(PHYSFS_mount(path.string().c_str(), "/enc", 0) == 0);
	// A wrong key fails the same way.
	Euph::Io::setPackageArchiveKeyProvider([](const std::string& archiveName,
											  std::array<std::byte, Euph::Io::PackageArchiveKeyBytes>& key) {
		CHECK_FALSE(archiveName.empty());
		key = keyOf(0x78);
		return true;
	});
	CHECK(PHYSFS_mount(path.string().c_str(), "/enc", 0) == 0);
	Euph::Io::setPackageArchiveKeyProvider(
		[](const std::string&, std::array<std::byte, Euph::Io::PackageArchiveKeyBytes>& key) {
			key = keyOf(0x77);
			return true;
		});
	REQUIRE(PHYSFS_mount(path.string().c_str(), "/enc", 0) != 0);
	PHYSFS_File* file = PHYSFS_openRead("/enc/vault/a.txt");
	REQUIRE(file != nullptr);
	std::vector<std::byte> read(files[0].second.size());
	CHECK(PHYSFS_readBytes(file, read.data(), static_cast<PHYSFS_uint64>(read.size()))
		== static_cast<PHYSFS_sint64>(read.size()));
	CHECK(PHYSFS_close(file) != 0);
	CHECK(read == files[0].second);
	CHECK(PHYSFS_unmount(path.string().c_str()) != 0);
	Euph::Io::setPackageArchiveKeyProvider({});
	CHECK(Euph::Io::unregisterPackageArchiveArchiver());
	PHYSFS_deinit();
	std::filesystem::remove(path);
}

TEST_CASE("A Lotte payload stored in an epak reads back unchanged", "[epak]")
{
	Lotte::Asset::VisemeTrack track;
	track.name = "line_01";
	track.audioAsset = "line_01.mp3";
	track.duration = 0.4f;
	track.vocabulary = { "AA", "M" };
	track.keys.push_back(Lotte::Asset::VisemeKey { 0.0f, "AA", 0.5f });
	track.keys.push_back(Lotte::Asset::VisemeKey { 0.2f, "M", 1.0f });
	MemoryDevice lvis(Elv::Io::Mode::WRITE);
	REQUIRE(Lotte::Asset::writeVisemeTrack(lvis, track).ok());
	std::vector<std::byte> lvisBytes;
	lvis.yield(lvisBytes);
	REQUIRE_FALSE(lvisBytes.empty());
	const std::vector<std::byte> bytes = pack({ { "voices/line_01.lvis", lvisBytes } }, 4096);
	MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
	PackageArchiveDeviceSource source(device);
	const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
	REQUIRE(opened.ok());
	std::vector<std::byte> stored;
	REQUIRE(opened.archive->readEntry("voices/line_01.lvis", stored)
		== PackageArchiveStatus::Ok);
	MemoryDevice copy(Elv::Io::Mode::READ, std::move(stored));
	const Lotte::Asset::VisemeTrackReadResult read = Lotte::Asset::readVisemeTrack(copy);
	REQUIRE(read.ok());
	CHECK(read.track->name == track.name);
	CHECK(read.track->vocabulary == track.vocabulary);
	REQUIRE(read.track->keys.size() == track.keys.size());
	CHECK(read.track->keys[1].viseme == "M");
}
