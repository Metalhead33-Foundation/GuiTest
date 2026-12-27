/**
 * @file DynamicLibTests.cpp
 * @brief Checks the executable-directory-first module lookup of `Elv::Util::DynamicLibrary`.
 *
 * A shipped game keeps every engine shared object (Kaldi backends, WasmJIT code generators,
 * plugins) in its own directory, the way Unreal (1998) did. `resolveModulePath` is the rule that
 * makes a bare soname mean "the copy next to the executable"; these checks pin that rule down
 * without loading anything. Loading a real backend from a game directory is exercised by the
 * out-of-tree consumer check (`examples/consumer/check.sh`, CTest `MhLib.consumer`).
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Util/Core/ElvDynamicLib.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

TEST_CASE("executableDirectory names the directory of the running binary", "[dynlib]")
{
	const std::string& directory = Elv::Util::executableDirectory();
	REQUIRE_FALSE(directory.empty());
	CHECK(fs::is_directory(directory));
	const fs::path base(directory);
	CHECK((fs::exists(base / "UnitTests")
		|| fs::exists(base / "UnitTests.exe")
		|| fs::exists(base / "PlatformTests")
		|| fs::exists(base / "PlatformTests.exe")));
	// Computed once: the same storage every time.
	CHECK(&directory == &Elv::Util::executableDirectory());
}

TEST_CASE("resolveModulePath prefers a module shipped beside the executable", "[dynlib]")
{
	const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
	const fs::path directory = fs::temp_directory_path()
		/ ("mhlib-dynlib-" + std::to_string(stamp));
	fs::create_directories(directory);
	{
		std::ofstream probe(directory / "libProbe.so");
		probe << "not an ELF file; only its presence matters";
	}
	const std::string dir = directory.string();

	CHECK(Elv::Util::resolveModulePath("libProbe.so", dir) == dir + "/libProbe.so");
	// Not shipped there: the loader's own search decides.
	CHECK(Elv::Util::resolveModulePath("libMissing.so", dir) == "libMissing.so");
	// An explicit path is the caller's decision and is never rewritten.
	CHECK(Elv::Util::resolveModulePath("sub/libProbe.so", dir) == "sub/libProbe.so");
	CHECK(Elv::Util::resolveModulePath("/abs/libProbe.so", dir) == "/abs/libProbe.so");
	// No directory to try, no name: unchanged.
	CHECK(Elv::Util::resolveModulePath("libProbe.so", "") == "libProbe.so");
	CHECK(Elv::Util::resolveModulePath("", dir).empty());

	fs::remove_all(directory);
}

TEST_CASE("A module that is nowhere to be found still fails cleanly", "[dynlib]")
{
	Elv::Util::DynamicLibrary missing("libMhLibDefinitelyNotShipped.so");
	CHECK(missing.link("anything") == nullptr);
}
