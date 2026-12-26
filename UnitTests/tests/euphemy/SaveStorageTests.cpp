#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Io/ElvPackageManifest.hpp>
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <Elvavena/Util/Core/ElvScopeGuard.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphSaveStorage.hpp>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

using namespace Euph::Io;

namespace {

struct EnvRestoreGuard {
	std::string key;
	std::optional<std::string> previous;

	EnvRestoreGuard(std::string k, const char* newVal)
		: key(std::move(k))
	{
		if (const char* cur = std::getenv(key.c_str())) {
			previous = std::string(cur);
		}
#if !defined(_WIN32)
		if (newVal != nullptr) {
			::setenv(key.c_str(), newVal, 1);
		} else {
			::unsetenv(key.c_str());
		}
#else
		(void)newVal;
#endif
	}

	~EnvRestoreGuard()
	{
#if !defined(_WIN32)
		if (previous) {
			::setenv(key.c_str(), previous->c_str(), 1);
		} else {
			::unsetenv(key.c_str());
		}
#endif
	}
};

std::string makeTempRoot(const char* label)
{
	const auto dir = std::filesystem::temp_directory_path() / label;
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	std::filesystem::create_directories(dir, ec);
	return dir.string();
}

} // namespace

TEST_CASE("resolveUserDataDirectory honours XDG overrides and rejects invalid app names", "[euphemy][save]")
{
	REQUIRE(resolveUserDataDirectory("").empty());
	REQUIRE(resolveUserDataDirectory("bad/name").empty());
	REQUIRE(resolveUserDataDirectory("bad\\name").empty());
	REQUIRE(resolveUserDataDirectory("..escape").empty());
	REQUIRE(resolveUserDataDirectory(".hidden").empty());

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__ANDROID__)
	EnvRestoreGuard dataGuard("XDG_DATA_HOME", "/tmp/mh_xdg_data");
	EnvRestoreGuard cfgGuard("XDG_CONFIG_HOME", "/tmp/mh_xdg_cfg");
	EnvRestoreGuard cacheGuard("XDG_CACHE_HOME", "/tmp/mh_xdg_cache");

	REQUIRE(resolveUserDataDirectory("MyGame", UserDataDirectoryKind::SaveData) == "/tmp/mh_xdg_data/MyGame");
	REQUIRE(resolveUserDataDirectory("MyGame", UserDataDirectoryKind::Config) == "/tmp/mh_xdg_cfg/MyGame");
	REQUIRE(resolveUserDataDirectory("MyGame", UserDataDirectoryKind::Cache) == "/tmp/mh_xdg_cache/MyGame");
#endif
}

TEST_CASE("SaveStorage validates slot names, writes atomically, lists, overwrites, and removes", "[euphemy][save]")
{
	const std::string root = makeTempRoot("mh_save_storage_basic");
	auto cleanup = Elv::Util::makeScopeGuard([&root]() noexcept {
		std::error_code ec;
		std::filesystem::remove_all(root, ec);
	});

	REQUIRE(SaveStorage::isValidSlotName("slot-1_auto.bak"));
	REQUIRE_FALSE(SaveStorage::isValidSlotName(""));
	REQUIRE_FALSE(SaveStorage::isValidSlotName(".hidden"));
	REQUIRE_FALSE(SaveStorage::isValidSlotName("a..b"));
	REQUIRE_FALSE(SaveStorage::isValidSlotName("dir/slot"));
	REQUIRE_FALSE(SaveStorage::isValidSlotName(std::string(129, 'x')));

	SaveStorage storage(SaveStorageConfig{root, 0, 0, true});
	const std::string payloadA = "hello save world";
	const std::span<const std::byte> bytesA(
		reinterpret_cast<const std::byte*>(payloadA.data()), payloadA.size());

	REQUIRE(storage.writeRaw("slot1", bytesA) == SaveStorageStatus::Ok);
	REQUIRE(storage.exists("slot1"));
	REQUIRE_FALSE(storage.exists("missing"));

	std::vector<std::byte> readBack;
	REQUIRE(storage.readRaw("slot1", readBack) == SaveStorageStatus::Ok);
	REQUIRE(std::string(reinterpret_cast<const char*>(readBack.data()), readBack.size()) == payloadA);

	// Atomic overwrite leaves no temporary files behind.
	const std::string payloadB = "updated save payload!";
	const std::span<const std::byte> bytesB(
		reinterpret_cast<const std::byte*>(payloadB.data()), payloadB.size());
	REQUIRE(storage.writeRaw("slot1", bytesB) == SaveStorageStatus::Ok);
	REQUIRE(storage.writeRaw("slot2", bytesA) == SaveStorageStatus::Ok);

	int tempFiles = 0;
	for (const auto& entry : std::filesystem::directory_iterator(root)) {
		if (entry.path().filename().string().find(".tmp.") != std::string::npos) {
			++tempFiles;
		}
	}
	REQUIRE(tempFiles == 0);

	const auto slots = storage.listSlots();
	REQUIRE(slots.size() == 2);
	REQUIRE(slots[0].name == "slot1");
	REQUIRE(slots[0].byteSize == payloadB.size());
	REQUIRE(slots[1].name == "slot2");
	REQUIRE(slots[1].byteSize == payloadA.size());
	REQUIRE(storage.totalBytes() == payloadA.size() + payloadB.size());

	REQUIRE(storage.removeSlot("slot2") == SaveStorageStatus::Ok);
	REQUIRE(storage.removeSlot("slot2") == SaveStorageStatus::NotFound);
	REQUIRE(storage.readRaw("slot2", readBack) == SaveStorageStatus::NotFound);
	REQUIRE(storage.writeRaw("../escape", bytesA) == SaveStorageStatus::InvalidSlotName);
}

TEST_CASE("SaveStorage detects truncation, bit flips, and enforces quotas", "[euphemy][save]")
{
	const std::string root = makeTempRoot("mh_save_storage_quota");
	auto cleanup = Elv::Util::makeScopeGuard([&root]() noexcept {
		std::error_code ec;
		std::filesystem::remove_all(root, ec);
	});

	SaveStorage storage(SaveStorageConfig{root, 16, 24, false});
	const std::vector<std::byte> twelve(12, std::byte{0x42});
	const std::vector<std::byte> seventeen(17, std::byte{0x11});

	REQUIRE(storage.writeRaw("too_big", seventeen) == SaveStorageStatus::QuotaExceeded);
	REQUIRE(storage.writeRaw("a", twelve) == SaveStorageStatus::Ok);
	REQUIRE(storage.writeRaw("b", twelve) == SaveStorageStatus::Ok);
	// Overwriting an existing slot within total quota succeeds.
	REQUIRE(storage.writeRaw("a", twelve) == SaveStorageStatus::Ok);
	// Adding a third slot pushes total past 24 bytes.
	const std::vector<std::byte> one(1, std::byte{0x01});
	REQUIRE(storage.writeRaw("c", one) == SaveStorageStatus::QuotaExceeded);

	// Flip a payload byte on disk and verify CRC-32C catches it.
	const std::string pathA = storage.slotPath("a");
	{
		std::fstream fs(pathA, std::ios::in | std::ios::out | std::ios::binary);
		REQUIRE(fs.is_open());
		fs.seekp(static_cast<std::streamoff>(SaveStorage::kEnvelopeHeaderBytes));
		const char flipped = static_cast<char>(0x43);
		fs.write(&flipped, 1);
	}
	std::vector<std::byte> out;
	REQUIRE(storage.readRaw("a", out) == SaveStorageStatus::Corrupted);

	// Truncate file below envelope size.
	std::filesystem::resize_file(pathA, 4);
	REQUIRE(storage.readRaw("a", out) == SaveStorageStatus::Corrupted);
}

TEST_CASE("SaveStorage round-trips VersionedArchive payloads", "[euphemy][save]")
{
	const std::string root = makeTempRoot("mh_save_storage_archive");
	auto cleanup = Elv::Util::makeScopeGuard([&root]() noexcept {
		std::error_code ec;
		std::filesystem::remove_all(root, ec);
	});

	SaveStorage storage(SaveStorageConfig{root, 0, 0, false});
	const std::uint32_t tag = Elv::Io::archiveTag('S', 'A', 'V', 'E');

	REQUIRE(storage.writeArchive(
		"campaign",
		[tag](Elv::Io::VersionedArchiveWriter& writer) {
			return writer.write("level", tag, std::int64_t{7})
				&& writer.write("hero", tag, std::string("Alyx"))
				&& writer.write("ironman", tag, true);
		},
		2) == SaveStorageStatus::Ok);

	std::vector<std::byte> backing;
	MemoryDevice placeholder(Elv::Io::Mode::READ);
	Elv::Io::VersionedArchiveReader reader(placeholder);
	REQUIRE(storage.readArchive("campaign", reader, backing) == SaveStorageStatus::Ok);
	REQUIRE(reader.packageName() == "campaign");
	REQUIRE(reader.minorVersion() == 2);
	REQUIRE(reader.readInt("level", tag) == 7);
	REQUIRE(reader.readString("hero", tag) == "Alyx");
	REQUIRE(reader.readBool("ironman", tag));
	REQUIRE(saveStorageStatusName(SaveStorageStatus::Ok) == "ok");
}
