#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Util/Core/ElvScopeGuard.hpp>
#include <Euphemy/Asset/EuphAssetRuntime.hpp>
#include <Euphemy/Platform/EuphEventPollerFactory.hpp>
#include <Euphemy/Platform/EuphFileWatcher.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace Euph::Platform;

namespace {

std::filesystem::path makeTempWatchDir(const char* name)
{
	const auto dir = std::filesystem::temp_directory_path() / name;
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	std::filesystem::create_directories(dir, ec);
	return dir;
}

void writeTextFile(const std::filesystem::path& path, const std::string& content)
{
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	REQUIRE(out.is_open());
	out << content;
	out.flush();
}

template <typename Predicate>
bool pollUntil(FileWatcher& watcher, std::vector<FileWatchEvent>& events, Predicate&& pred)
{
	for (int attempt = 0; attempt < 50; ++attempt) {
		watcher.poll(events);
		if (pred()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	return pred();
}

} // namespace

TEST_CASE("FileWatcher detects create, modify, rename, and remove events", "[euphemy][platform][watcher]")
{
	const auto dir = makeTempWatchDir("mh_file_watcher_basic");
	auto cleanup = Elv::Util::makeScopeGuard([&dir]() noexcept {
		std::error_code ec;
		std::filesystem::remove_all(dir, ec);
	});

	FileWatcher watcher;
	REQUIRE(watcher.isValid());
	REQUIRE(watcher.addWatch("/nonexistent_mh_watch_dir_12345") == 0);

	const std::uint32_t id = watcher.addWatch(dir.string());
	REQUIRE(id != 0);
	REQUIRE(watcher.watchCount() == 1);
	// Duplicate addWatch returns the same watch id.
	REQUIRE(watcher.addWatch(dir.string()) == id);

	const auto fileA = dir / "alpha.txt";
	const auto fileB = dir / "beta.txt";
	std::vector<FileWatchEvent> events;
	auto hasAction = [&events](const std::string& name, FileWatchAction action) {
		return std::any_of(events.begin(), events.end(), [&](const FileWatchEvent& ev) {
			return ev.filename == name && ev.action == action;
		});
	};

	writeTextFile(fileA, "one");
	pollUntil(watcher, events, [&]() { return hasAction("alpha.txt", FileWatchAction::Created); });
	writeTextFile(fileA, "two-modified");
	pollUntil(watcher, events, [&]() { return hasAction("alpha.txt", FileWatchAction::Modified); });
	std::filesystem::rename(fileA, fileB);
	pollUntil(watcher, events, [&]() {
#if defined(__linux__) || defined(_WIN32)
		return hasAction("alpha.txt", FileWatchAction::RenamedFrom)
			&& hasAction("beta.txt", FileWatchAction::RenamedTo);
#else
		return hasAction("alpha.txt", FileWatchAction::Removed)
			&& hasAction("beta.txt", FileWatchAction::Created);
#endif
	});
	std::filesystem::remove(fileB);
	pollUntil(watcher, events, [&]() { return hasAction("beta.txt", FileWatchAction::Removed); });

	REQUIRE(hasAction("alpha.txt", FileWatchAction::Created));
	REQUIRE(hasAction("alpha.txt", FileWatchAction::Modified));
#if defined(__linux__) || defined(_WIN32)
	REQUIRE(hasAction("alpha.txt", FileWatchAction::RenamedFrom));
	REQUIRE(hasAction("beta.txt", FileWatchAction::RenamedTo));
#else
	REQUIRE(hasAction("alpha.txt", FileWatchAction::Removed));
	REQUIRE(hasAction("beta.txt", FileWatchAction::Created));
#endif
	REQUIRE(hasAction("beta.txt", FileWatchAction::Removed));

	REQUIRE(watcher.removeWatch(id));
	REQUIRE_FALSE(watcher.removeWatch(id));
	REQUIRE(watcher.watchCount() == 0);
}

#if defined(__linux__)
TEST_CASE("FileWatcher nativeHandle integrates with EventPoller readiness wait", "[euphemy][platform][watcher]")
{
	const auto dir = makeTempWatchDir("mh_file_watcher_poller");
	auto cleanup = Elv::Util::makeScopeGuard([&dir]() noexcept {
		std::error_code ec;
		std::filesystem::remove_all(dir, ec);
	});

	FileWatcher watcher;
	REQUIRE(watcher.isValid());
	REQUIRE(watcher.nativeHandle() != Elv::Io::InvalidNativeHandle);
	REQUIRE(watcher.addWatch(dir.string()) != 0);

	auto poller = createEventPoller();
	REQUIRE(poller != nullptr);
	REQUIRE(poller->add(watcher.nativeHandle(), Elv::Io::EventMask::Read, 42u));

	writeTextFile(dir / "ping.dat", "signal");

	Elv::Io::PollEvent ready[4]{};
	const int n = poller->wait(std::span<Elv::Io::PollEvent>(ready, 4), std::chrono::milliseconds(500));
	REQUIRE(n >= 1);
	REQUIRE(ready[0].token == 42u);

	std::vector<FileWatchEvent> events;
	REQUIRE(watcher.poll(events) >= 1);
	(void)poller->remove(watcher.nativeHandle());
}
#endif

TEST_CASE("AssetHotReloader reports only modified catalog AssetIds", "[euphemy][platform][watcher]")
{
	const auto dir = makeTempWatchDir("mh_file_watcher_assets");
	auto cleanup = Elv::Util::makeScopeGuard([&dir]() noexcept {
		std::error_code ec;
		std::filesystem::remove_all(dir, ec);
	});

	const auto pathA = dir / "tex_a.png";
	const auto pathB = dir / "tex_b.png";
	writeTextFile(pathA, "a0");
	writeTextFile(pathB, "b0");

	Euph::Asset::AssetCatalog catalog;
	Euph::Asset::AssetRecord recA;
	recA.id = 101;
	recA.path = "tex_a.png";
	recA.type = "image";
	REQUIRE(catalog.addRecord(recA));

	Euph::Asset::AssetRecord recB;
	recB.id = 202;
	recB.path = "tex_b.png";
	recB.type = "image";
	REQUIRE(catalog.addRecord(recB));

	AssetHotReloader reloader(dir.string());
	REQUIRE(reloader.watchCatalog(catalog) == 2);

	// Drain any initial events before modifying tex_b.png.
	std::vector<Euph::Asset::AssetId> changed;
	(void)reloader.pollChangedAssets(changed);

	writeTextFile(pathB, "b1-modified");
	REQUIRE(reloader.pollChangedAssets(changed) == 1);
	REQUIRE(changed[0] == 202);

	reloader.clear();
	REQUIRE(reloader.watcher().watchCount() == 0);
}
