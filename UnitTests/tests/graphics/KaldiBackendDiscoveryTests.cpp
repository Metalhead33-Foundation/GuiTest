/**
 * @file KaldiBackendDiscoveryTests.cpp
 * @brief Runtime discovery tests for `Lotte::Gfx::discoverKaldiBackends()`.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteKaldiContext.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

TEST_CASE("discoverKaldiBackends probes valid libraries and skips non-Kaldi files", "[kaldi][discovery]")
{
	const std::filesystem::path tempDir =
		std::filesystem::temp_directory_path() / "mhlib_kaldi_discovery_test";
	std::error_code ec;
	std::filesystem::remove_all(tempDir, ec);
	std::filesystem::create_directories(tempDir, ec);
	REQUIRE_FALSE(ec);

	// Empty directory yields no backends and does not throw.
	CHECK(Lotte::Gfx::discoverKaldiBackends(tempDir.string()).empty());
	// Nonexistent directory yields no backends and does not throw.
	CHECK(Lotte::Gfx::discoverKaldiBackends((tempDir / "missing").string()).empty());

	// Non-library junk file with .so extension is safely skipped.
	{
		std::ofstream junk(tempDir / "not_a_backend.so", std::ios::binary);
		junk << "not an elf shared object";
	}
	CHECK(Lotte::Gfx::discoverKaldiBackends(tempDir.string()).empty());

	// Symlink a real built Kaldi backend and a real non-Kaldi shared library into the temp dir.
	const std::filesystem::path sourceRoot(UNITTESTS_SOURCE_ROOT);
	const std::filesystem::path buildRoot = sourceRoot / "build" / "cmake-release";
	const std::filesystem::path glBackend = buildRoot / "Lib" / "KaldiGL" / "libKaldiGL.so";
	const std::filesystem::path elvLib = buildRoot / "Lib" / "Elvavena" / "libElvavena.so";
	const std::filesystem::path wasmPlugin =
		buildRoot / "WasmJIT" / "LibJit" / "libwasmjit-backend-libjit.so";
	const std::filesystem::path qjsPlugin =
		buildRoot / "Plugins" / "Scripting" / "libMhScriptingQuickJs.so";

	if (std::filesystem::exists(glBackend) && std::filesystem::exists(elvLib)) {
		std::filesystem::create_symlink(glBackend, tempDir / "custom_renderer_name.so", ec);
		REQUIRE_FALSE(ec);
		std::filesystem::create_symlink(elvLib, tempDir / "libElvavena.so", ec);
		REQUIRE_FALSE(ec);
		if (std::filesystem::exists(wasmPlugin)) {
			std::filesystem::create_symlink(wasmPlugin, tempDir / "libwasmjit-backend-libjit.so", ec);
			REQUIRE_FALSE(ec);
		}
		if (std::filesystem::exists(qjsPlugin)) {
			std::filesystem::create_symlink(qjsPlugin, tempDir / "libMhScriptingQuickJs.so", ec);
			REQUIRE_FALSE(ec);
		}

		const auto found = Lotte::Gfx::discoverKaldiBackends(tempDir.string());
		REQUIRE(found.size() == 1u);
		CHECK(found.front().fileName == "custom_renderer_name.so");
		CHECK_FALSE(found.front().rendererName.empty());
		CHECK(found.front().rendererName == "OpenGL Renderer");
		CHECK_FALSE(found.front().version.empty());
		// Verify non-Kaldi libraries were never misreported as Kaldi backends.
		const auto bad = std::find_if(found.begin(), found.end(),
			[](const Lotte::Gfx::KaldiBackendInfo& info) {
				return info.fileName == "libElvavena.so"
					|| info.fileName == "libwasmjit-backend-libjit.so"
					|| info.fileName == "libMhScriptingQuickJs.so";
			});
		CHECK(bad == found.end());
	}

	std::filesystem::remove_all(tempDir, ec);
}
