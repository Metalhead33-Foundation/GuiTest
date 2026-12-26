#include "sandbox.hpp"
#include "GameSystem.hpp"
#include "Headless.hpp"
#include "IconDemo.hpp"
#include "ThemeDemo.hpp"
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <Euphemy/Io/PhysFS.hpp>
#include <Euphemy/Io/EuphPackageArchivePhysFs.hpp>
#include <Haruka/IO/HrkPortAudioDevice.hpp>
#include <sstream>
#include <vector>
#include <Elvavena/Io/ElvStreamBuffer.hpp>
#include <Scripting/QuickJS/JsCore.hpp>
#include <filesystem>
#include <memory_resource>
#include <algorithm>
#include <cstdio>
#include <sys/resource.h>

const char *mountPathFormatForPrintf = "Mounting \"%s\"\n";

int main(int argc, char *argv[])
{
	// The headless options are removed from `argv` before anything else looks at it: a windowing
	// layer parses the vector itself and an unknown flag there is fatal. Sepha takes no
	// command-line arguments at all, so this is now only politeness - but it is the kind that keeps
	// a `--steps` path from reaching a backend that might grow one.
	Sandbox::HeadlessOptions headless = Sandbox::parseHeadlessArguments(argc, argv);
	// Terminal-only shadow report mode: analyse captured frames without creating a display.
	if (!headless.shadowReportDir.empty()) {
		std::string error;
		const bool ok = Sandbox::writeShadowReport(headless.shadowReportDir,
			headless.shadowReportPath, error);
		if (!ok)
			std::cerr << "Shadow report: " << error << std::endl;
		return ok ? 0 : 1;
	}
	// A hard cap on this process address space. A playground that loads a handful of shared
	// libraries has no business reserving memory until the machine swaps itself to death: crossing
	// this line fails one allocation here, with a message, instead of taking the desktop with it.
	// `--memory-limit=<MiB>` raises or lowers it. The default is deliberately far above this
	// program's actual needs: an address-space cap counts what the graphics driver and the
	// script engine *reserve*, not what they touch, and both reserve gigabytes.
	{
		long megabytes = 6144;
		for (int index = 1; index < argc; ++index) {
			const std::string argument = argv[index] != nullptr ? argv[index] : "";
			if (argument.rfind("--memory-limit=", 0) == 0)
				megabytes = std::max(256L, std::atol(argument.c_str() + 15));
		}
		const rlim_t bytes = static_cast<rlim_t>(megabytes) * 1024u * 1024u;
		const rlimit limit { bytes, bytes };
		if (setrlimit(RLIMIT_AS, &limit) == 0)
			std::printf("Memory: address space capped at %ld MiB (--memory-limit=<MiB> to change)\n",
						megabytes);
		else
			std::perror("Memory: setrlimit(RLIMIT_AS)");
	}
	PhysFS::System::init(argv[0]);
	// `.epak` is the engine's package container (`docs/ASSET_STREAMING.md` §4): registered before
	// any mount, so a mount list can name an `.epak` beside a loose directory.
	Euph::Io::registerPackageArchiveArchiver();
	JS::Core::inintializeJs();
	// Before the window exists, not after: the backend picks its driver and its display the first
	// time it is asked for a drawable, so a virtual server has to exist by then.
	if (headless.enabled && !Sandbox::ensureHeadlessDisplay(headless)) {
		std::cerr << "Headless: no display available" << std::endl;
		JS::Core::shutdownJs();
		return 1;
	}
	PhysFS::System physfsSystem;
	const std::filesystem::path writeDirPath =
		(std::filesystem::path(physfsSystem.getBaseDir()) / "overwrite").lexically_normal();
	std::error_code writeDirError;
	std::filesystem::create_directories(writeDirPath, writeDirError);
	if (writeDirError) {
		std::cerr << "Setup: could not create write directory '" << writeDirPath.string()
		          << "': " << writeDirError.message() << std::endl;
	}
	const std::string writepath = writeDirPath.string();
	physfsSystem.setWriteDir(writepath.c_str());
	if (physfsSystem.getWriteDir() == nullptr) {
		std::cerr << "Setup: PhysFS rejected write directory '" << writepath << "'" << std::endl;
	}

	auto mountAll = [&](const std::vector<std::pair<std::string, std::string>>& mounts) {
		for (const auto& [path, mountPoint] : mounts) {
			std::printf(mountPathFormatForPrintf, path.c_str());
			physfsSystem.mount(path.c_str(), mountPoint.c_str());
		}
	};

	// Phase 1: base and write directories must be mounted before reading config.ini.
	mountAll({
		{ physfsSystem.getBaseDir(), "/" },
		{ writepath,                 "/" },
	});
	Euph::Conf::Configuration config;
	// The saved settings, read *after* the write directory is on the search path (above) and before
	// anything asks for one. Removing this block is invisible until the next launch: every setting
	// silently falls back to its default while the file on disk still holds the real values, which
	// is exactly how the master volume came to reset itself to 100% on every start.
	{
		auto inifile = physfsSystem.openUnique("config.ini", Elv::Io::Mode::READ,
			std::pmr::get_default_resource());

		if (inifile && inifile->isValid()) {
			Elv::Io::DeviceStreamBuffer<char> buf(*inifile);
			std::istream stream(&buf);
			stream.seekg(0);
			config.fromString(stream);
		} else {
			std::cout << "Setup: no config.ini yet; starting from the defaults" << std::endl;
		}
	}
	// Phase 2: mod paths from config.ini, then static asset and music mounts.
	{
		std::vector<std::pair<std::string, std::string>> postConfigMounts;

		std::stringstream ss(std::string(config.getString("Game", "sModPaths")));
		std::string token;
		while (std::getline(ss, token, ';')) {
			if (!token.empty())
				postConfigMounts.emplace_back(token, "");
		}

		const std::vector<std::pair<std::string, std::string>> staticMounts = {
			{ "/home/legacy/blenda",                                 "/"      },
			{ "/home/legacy/blenda/main_sponza.zip",                 "/"      },
			{ "/home/legacy/blenda/SponzaPBR_textures.zip",          "/"      },
			{ "/home/legacy/blenda/pkg_a_curtains.zip",              "/"      },
			{ "/home/legacy/blenda/pkg_f_flood1.zip",                "/"      },
			{ "/home/legacy/blenda/buddha.zip",                      "/"      },
			{ "/home/legacy/blenda/glTF-Sample-Assets",              "/gltf_samples" },
			{ "/home/legacy/blenda/SBS - Cloudy Skyboxes - Cubemap/Cubemap", "/skybox/cloudy" },
			{ "/home/legacy/blenda/SBS - Planet Surface Skyboxes - Cubemap/Cubemap", "/skybox/planet" },
			{ "/home/legacy/blenda/SBS - Seamless Sky Backgrounds - 512x512/512x512", "/skybox/seamless" },
			{ "/home/legacy/zene/GameMusic/Unreal Tournament/mod",   "/music" },
			{ "/home/legacy/voices/SavedVoices",                    "/voices" },
			// The BSP level archive (`Plugins/Bsp`, `Sandbox/BspScene`): the maps (`maps/*.bsp`)
			// and the texture set they name. Everything below `/rtcw` that is not a level is
			// ignored, and a host without the archive simply lists no levels.
			{ "/home/metalhead33/.realrtcw/main/pak0.pk3",          "/rtcw"  },
			{ "/home/metalhead33/.realrtcw/main/mp_pak0.pk3",       "/rtcw"  },
			{ "/home/metalhead33/.realrtcw/main/mp_pakmaps0.pk3",   "/rtcw"  },
			// The Sith-engine 3D sector-portal level archives (`Plugins/Jkl`, `Sandbox/JklScene`):
			// only the Episode and Resource folders holding `.gob` archives are mounted.
			{ "/home/metalhead33/steamapps/common/Star Wars Jedi Knight/Episode",  "/jk/episode"  },
			{ "/home/metalhead33/steamapps/common/Star Wars Jedi Knight/Resource", "/jk/resource" },
			// The Build Engine 2.5D sector-portal archive (`Plugins/Build`, `Sandbox/BuildScene`):
			// PhysFS mounts `.GRP` natively, so only `DUKE3D.GRP` is mounted.
			{ "/home/legacy/Games/DukeNukem3D/c/DUKE3D/DUKE3D.GRP",                "/duke"        },
			// The Elder Scrolls II: Daggerfall streaming 2D cell-grid world (`Plugins/Daggerfall`,
			// `Sandbox/DaggerfallScene`): mounts ARENA2 for on-demand `WOODS.WLD` streaming.
			{ "/home/metalhead33/steamapps/common/The Elder Scrolls Daggerfall/DF/DAGGER/ARENA2", "/daggerfall" },
		};
		postConfigMounts.insert(postConfigMounts.end(), staticMounts.begin(), staticMounts.end());

		mountAll(postConfigMounts);
	}
	// Offline shader path (see `Sandbox.pro`): `dxc` compiles
	// `shaders/offline_smoke.hlsl` during the build, and this reads the blob back, so
	// a broken toolchain or a skipped step is visible on every run instead of staying a
	// claim in a README. Lotte's own modules take the same route one step further -
	// `ShaderGen` compiles, validates, optimizes and embeds them in the library.
	{
		auto shaderBlob = physfsSystem.open("/shaders/offline_smoke.spv", Elv::Io::Mode::READ);
		if (shaderBlob->isValid()) {
			const auto bytes = shaderBlob->readAllAsVector<std::byte>();
			std::uint32_t magic = 0;
			if (bytes.size() >= sizeof(magic)) {
				std::memcpy(&magic, bytes.data(), sizeof(magic));
			}
			std::cout << "[shader] dxc wrote " << bytes.size() << " bytes, magic 0x"
					  << std::hex << magic << std::dec
					  << (magic == 0x07230203u ? " (SPIR-V)" : " (NOT SPIR-V)")
					  << std::endl;
		} else {
			std::cout << "[shader] /shaders/offline_smoke.spv is missing; the build-time "
						 "shader step did not run" << std::endl;
		}
	}

	// A terminal-only listing of the audio outputs: `[Audio] sDevice` wants a name, and the
	// names come from whichever host APIs this machine happens to have. No window, no GPU, no
	// graph - it answers "what can I write into sDevice?" and exits.
	if (argc > 1 && std::string(argv[1]) == "--audio-devices") {
		const std::vector<std::string> devices = Hrk::outputDeviceNames();
		if (devices.empty()) {
			std::cout << "No audio output devices (PortAudio unavailable or silent host).\n";
		}
		for (const std::string& line : devices) {
			std::cout << line << '\n';
		}
		std::cout.flush();
		JS::Core::shutdownJs();
		PhysFS::System::deinit();
		return 0;
	}
	// A terminal-only path: parse the theme document, generate its procedural atlas,
	// dump the PNG next to the working directory and exit. It needs no window, no GPU
	// and no audio device, which is what makes it usable from CI.
	if (argc > 1 && std::string(argv[1]) == "--theme") {
		const std::string themePath = argc > 2 ? argv[2] : "/gfx/theme_000.json";
		const std::string outputDirectory = argc > 3 ? argv[3] : "theme_out";
		// Optional appearance: a colour mode name and, after it, `high` for high contrast.
		Lotte::Gui::ThemeAppearance appearance;
		if (argc > 4) {
			Lotte::Gui::ThemeColorMode mode = Lotte::Gui::ThemeColorMode::Classic;
			if (Lotte::Gui::parseThemeColorMode(argv[4], mode)) {
				appearance.mode = mode;
			}
		}
		if (argc > 5 && std::string(argv[5]) == "high") {
			appearance.highContrast = true;
		}
		const int exitCode =
			Sandbox::runThemeDemo(physfsSystem, themePath, outputDirectory, appearance);
		JS::Core::shutdownJs();
		PhysFS::System::deinit();
		return exitCode;
	}
	// The same kind of terminal-only path for the icon port: render claude's and grok's icon
	// catalogues (`forceicons2`) and write their sheets. Nothing needs a window or a GPU, so it
	// is equally usable from a terminal and from CI. The first argument names the output
	// directory, the second an optional theme: with one, the catalogue is rendered a second
	// time wearing that theme's stone, gold and gem.
	if (argc > 1 && std::string(argv[1]) == "--icons") {
		const std::string outputDirectory = argc > 2 ? argv[2] : "icon_out";
		const std::string themePath = argc > 3 ? argv[3] : "";
		const int exitCode = Sandbox::runIconDemo(physfsSystem, outputDirectory, themePath);
		JS::Core::shutdownJs();
		PhysFS::System::deinit();
		return exitCode;
	}
	//testConfiguration();
	//testCustomAllocator();
	/*testAssetRuntime();
	testGpuAssetStreamer();
	testAsyncIo();
	testTGA();
	testPNG();
	testMemoryArenas();
	testFontRoundTrip();
	testAudioEffects();
	testTextPipeline();
	testSignals();
	testGeometryBatches();
	testNetLoopback();
	testFontParser();*/
	{
		GameSystem gamesys(config, physfsSystem, headless);
		gamesys.run();
	}
	// The game's module streamer owns a PhysFS device. It must be destroyed while
	// PhysicsFS is still initialized, otherwise PHYSFS_close() runs on freed state.
	// A headless run writes the configuration back like an interactive one does. Skipping it made
	// the process abort during teardown instead (`corrupted double-linked list`), which is a
	// separate, latent problem in this tree's exit path - and the run is repeatable anyway because
	// `overwrite/config.ini` is the sandbox's own copy.
	{
		auto inifile = physfsSystem.openUnique("config.ini", Elv::Io::Mode::WRITE,
			std::pmr::get_default_resource());

		if (inifile && inifile->isValid()) {
			Elv::Io::DeviceStreamBuffer<char> buf(*inifile);
			std::ostream stream(&buf);
			stream << "; header test\n";
			//stream.seekg(0);
			stream << config << std::endl;
			stream.flush();
		}
		else {
			std::cerr << "Failed to open INI config for writing!" << std::endl;
		}
	}
	Sandbox::releaseHeadlessDisplay();
	JS::Core::shutdownJs();
	PhysFS::System::deinit();
	std::cout << "Goodbye!" << std::endl;
	std::cout.flush();
	std::cerr.flush();
// Everything this program owns has been released by now: `GameSystem` left its scope
	// above (the sound player, the script context, the renderer and the resource factory
	// are its members in the order that matters), and the two explicit shutdowns are done,
	// so `main` returns normally and static destructors run.
	//
	// This used to be `std::_Exit(0)`. While Lotte linked glslang and SPIRV-Tools, their
	// static tables corrupted the heap during exit - glibc reported a corrupted arena from
	// `~unordered_set<spv::Op>` on about two runs in three - so skipping the teardown was
	// the only reliable end. `offline-shaders-experiment` removed both libraries (no
	// process in this tree compiles a shader any more) and the ordinary return is clean
	// again: verified over five consecutive device runs, Vulkan, software driver.
	return 0;
}
