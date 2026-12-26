#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Util/Core/ElvScopeGuard.hpp>
#include <Euphemy/Io/EuphFile.hpp>
#include <KaldiVK/KldImplLib.h>
#include <KaldiVK/VkPipelineCache.hpp>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

VkPhysicalDeviceProperties makeProps(std::uint32_t vendor, std::uint32_t device,
									 std::uint32_t driver, std::uint8_t uuidByte)
{
	VkPhysicalDeviceProperties props {};
	props.vendorID = vendor;
	props.deviceID = device;
	props.driverVersion = driver;
	std::memset(props.pipelineCacheUUID, uuidByte, VK_UUID_SIZE);
	return props;
}

} // namespace

TEST_CASE("VkPipelineCacheStore key distinguishes vendor, device, driver, and UUID", "[kaldi][vk][cache]")
{
	const auto base = makeProps(0x10DE, 0x2684, 550, 0x11);
	const auto diffVendor = makeProps(0x1002, 0x2684, 550, 0x11);
	const auto diffDevice = makeProps(0x10DE, 0x2704, 550, 0x11);
	const auto diffDriver = makeProps(0x10DE, 0x2684, 555, 0x11);
	const auto diffUuid = makeProps(0x10DE, 0x2684, 550, 0x22);

	const Vk::VkPipelineCacheKey kBase = Vk::PipelineCacheStore::keyFor(base);
	REQUIRE_FALSE(kBase.empty());
	REQUIRE(kBase.toString().size() == 36);
	REQUIRE(kBase.value == Vk::PipelineCacheStore::keyFor(base).value);
	REQUIRE(kBase.value != Vk::PipelineCacheStore::keyFor(diffVendor).value);
	REQUIRE(kBase.value != Vk::PipelineCacheStore::keyFor(diffDevice).value);
	REQUIRE(kBase.value != Vk::PipelineCacheStore::keyFor(diffDriver).value);
	REQUIRE(kBase.value != Vk::PipelineCacheStore::keyFor(diffUuid).value);
}

TEST_CASE("VkPipelineCacheStore round-trips, rejects corruption, and toggles via C ABI", "[kaldi][vk][cache]")
{
	const auto root = std::filesystem::temp_directory_path() / "mh_vk_pipeline_cache_test";
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	std::filesystem::create_directories(root, ec);
	auto cleanup = Elv::Util::makeScopeGuard([&root]() noexcept {
		Vk::PipelineCacheStore::detach();
		std::error_code rmEc;
		std::filesystem::remove_all(root, rmEc);
	});

	Euph::Io::Filesystem fs;
	Vk::PipelineCacheStore::detach();
	Vk::PipelineCacheStore::resetCounters();

	const auto props = makeProps(0x10DE, 0x1234, 100, 0xAA);
	const std::vector<std::uint8_t> blob { 0x01, 0x02, 0x03, 0x04, 0xAA, 0xBB, 0xCC, 0xDD };
	std::vector<std::uint8_t> loaded;

	// Detached operations are no-ops.
	REQUIRE_FALSE(Vk::PipelineCacheStore::attached());
	REQUIRE_FALSE(Vk::PipelineCacheStore::store(props, blob));
	REQUIRE_FALSE(Vk::PipelineCacheStore::load(props, loaded));

	int logMessages = 0;
	MhShaderCacheBinding binding {};
	binding.ioSystem = &fs;
	const std::string rootStr = root.string();
	binding.directory = rootStr.c_str();
	binding.log = [](void* user, const char*) {
		++(*static_cast<int*>(user));
	};
	binding.logUserData = &logMessages;

	REQUIRE(kld_attach_shader_cache(&binding) == 1);
	REQUIRE(Vk::PipelineCacheStore::attached());
	REQUIRE_FALSE(Vk::PipelineCacheStore::load(props, loaded));
	REQUIRE(Vk::PipelineCacheStore::misses() == 1);

	REQUIRE(Vk::PipelineCacheStore::store(props, blob));
	REQUIRE(Vk::PipelineCacheStore::stores() == 1);
	REQUIRE(Vk::PipelineCacheStore::load(props, loaded));
	REQUIRE(loaded == blob);
	REQUIRE(Vk::PipelineCacheStore::hits() == 1);
	REQUIRE(logMessages >= 2);

	// Wrong device props miss.
	const auto otherProps = makeProps(0x10DE, 0x9999, 100, 0xAA);
	REQUIRE_FALSE(Vk::PipelineCacheStore::load(otherProps, loaded));

	// Corrupt envelope magic.
	const std::string entryPath = Vk::PipelineCacheStore::pathFor(Vk::PipelineCacheStore::keyFor(props));
	{
		std::fstream file(entryPath, std::ios::in | std::ios::out | std::ios::binary);
		REQUIRE(file.is_open());
		file.seekp(0);
		const char bad = 'X';
		file.write(&bad, 1);
	}
	REQUIRE_FALSE(Vk::PipelineCacheStore::load(props, loaded));

	// Truncated file.
	std::filesystem::resize_file(entryPath, 8);
	REQUIRE_FALSE(Vk::PipelineCacheStore::load(props, loaded));

	REQUIRE(kld_attach_shader_cache(nullptr) == 0);
	REQUIRE_FALSE(Vk::PipelineCacheStore::attached());
}
