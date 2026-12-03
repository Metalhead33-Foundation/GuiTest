#include "sandbox.hpp"
#include "GameSystem.hpp"
#include "Headless.hpp"
#include "ThemeDemo.hpp"
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <Euphemy/Io/PhysFS.hpp>
#include <sstream>
#include <Elvavena/Io/ElvStreamBuffer.hpp>
#include "JS/JsCore.hpp"

int main(int argc, char *argv[])
{
	// The headless options are removed from `argv` before anything else looks at it: SDL
	// parses the vector itself and an unknown flag there is fatal.
	Sandbox::HeadlessOptions headless = Sandbox::parseHeadlessArguments(argc, argv);
	PhysFS::System::init(argv[0]);
	JS::Core::inintializeJs();
	// Before SDL initializes video, not after: the video subsystem picks its driver and its
	// display the first time it is asked for a window, so a virtual server has to exist by then.
	if (headless.enabled && !Sandbox::ensureHeadlessDisplay(headless)) {
		std::cerr << "Headless: no display available" << std::endl;
		JS::Core::shutdownJs();
		return 1;
	}
	SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
	SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS,"1");
	PhysFS::System physfsSystem;
	std::string writepath = std::string(physfsSystem.getBaseDir()) + physfsSystem.separator() + "overwrite";
	physfsSystem.setWriteDir(writepath.c_str());
	physfsSystem.mount(physfsSystem.getBaseDir(),"/");
	physfsSystem.mount(writepath.c_str(),"/");
	Euph::Conf::Configuration config;
	{
		auto inifile = physfsSystem.open("config.ini", Elv::Io::Mode::READ);

		if(inifile->isValid()) {
			Elv::Io::DeviceStreamBuffer<char> buf(*inifile);
			std::istream stream(&buf);
			stream.seekg(0);
			config.fromString(stream);
		}
	}
	{
		std::string paths = std::string(config.getString("Game","sModPaths"));
		std::string token;
		std::stringstream ss(paths);
		// Extract tokens separated by semicolons
		while (getline(ss, token, ';')) {
			physfsSystem.mount(token.c_str(),"");
		}

	}
	physfsSystem.mount("/home/legacy/blenda","/");
	physfsSystem.mount("/home/legacy/zene/GameMusic/Unreal Tournament/mod","/music");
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

	// A terminal-only path: parse the theme document, generate its procedural atlas,
	// dump the PNG next to the working directory and exit. It needs no window, no GPU
	// and no audio device, which is what makes it usable from CI.
	if (argc > 1 && std::string(argv[1]) == "--theme") {
		const int exitCode = Sandbox::runThemeDemo(physfsSystem, "/gfx/theme_000.json", "theme_out");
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
		auto inifile = physfsSystem.open("config.ini", Elv::Io::Mode::WRITE);

		if(inifile->isValid()) {
			Elv::Io::DeviceStreamBuffer<char> buf(*inifile);
			std::ostream stream(&buf);
			stream << "; header test\n";
			//stream.seekg(0);
			stream << config << std::endl;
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
