// An out-of-tree MhLib consumer: the smallest game that proves an installed MhLib is usable.
//
// It checks the two halves of "using the engine from another repository":
//   1. link time  - headers resolve from <prefix>/include/MhLib and Lotte records a command;
//   2. run time   - every dlopen-ed module (Kaldi backends, the WasmJIT code generator) is found
//                   in the executable's own directory, the shipped-game layout.
//
// `--require-local` turns "found somewhere" into "found beside this executable"; the packaging
// check (check.sh) runs with it. Nothing here opens a window or creates a GPU device.
#include <Elvavena/Util/Core/ElvDynamicLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

namespace {

/// @brief One runtime module the game ships beside its binary, and a symbol it must export.
struct RuntimeModule {
	const char* file;
	const char* symbol;
	bool optional;
};

constexpr RuntimeModule kModules[] = {
	{ "libKaldiGL.so", "kld_create_rendering_device", false },
	{ "libKaldiGLES.so", "kld_create_rendering_device", false },
	{ "libKaldiVK.so", "kld_create_rendering_device", false },
	{ "libwasmjit-backend-libjit.so", "wasmjit_backend_query", true },
};

std::string directoryOf(const char* path)
{
	const std::string text = path != nullptr ? path : "";
	const std::size_t slash = text.find_last_of('/');
	return slash == std::string::npos ? std::string() : text.substr(0, slash);
}

} // namespace

int main(int argc, char** argv)
{
	bool requireLocal = false;
	for (int index = 1; index < argc; ++index) {
		if (std::strcmp(argv[index], "--require-local") == 0)
			requireLocal = true;
	}

	// 1. Link time: the installed headers and libraries are enough to record GPU work.
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	const Lotte::Buffer buffer = factory.createBuffer(256u, Kld::BUFFER_USAGE_UNIFORM);
	if (buffer.id() == 0u) {
		std::fprintf(stderr, "FAIL: Lotte did not allocate a buffer handle\n");
		return 1;
	}
	std::printf("link: Lotte recorded buffer handle %u\n", unsigned(buffer.id()));

	// 2. Run time: each module by its bare soname, the way a game names its backend.
	const std::string& gameDirectory = Elv::Util::executableDirectory();
	std::printf("game directory: %s\n", gameDirectory.c_str());
	int failures = 0;
	for (const RuntimeModule& module : kModules) {
		if (module.optional
			&& !std::filesystem::exists(std::filesystem::path(gameDirectory) / module.file)) {
			std::printf("skip: %s (not built in this prefix)\n", module.file);
			continue;
		}
		// Scoped: each module is closed before the next opens, so two GL flavours never share
		// one global symbol namespace.
		Elv::Util::DynamicLibrary library(module.file);
		void* symbol = library.link(module.symbol);
		if (symbol == nullptr) {
			std::printf("FAIL: %s: not loadable or no '%s'\n", module.file, module.symbol);
			++failures;
			continue;
		}
		Dl_info info {};
		const char* where = dladdr(symbol, &info) != 0 ? info.dli_fname : "(unknown)";
		const bool local = directoryOf(where) == gameDirectory;
		std::printf("%s: %s -> %s%s\n", local || !requireLocal ? "ok" : "FAIL", module.file,
			where, local ? " (game directory)" : "");
		if (requireLocal && !local)
			++failures;
	}
	// Verify WasmJIT runtime (and always-vendored Sljit backend) deployed beside the binary.
	const std::filesystem::path sljitPath = std::filesystem::path(gameDirectory) / "libSljit.so";
	const std::filesystem::path wasmBasePath =
		std::filesystem::path(gameDirectory) / "libWasmBase.so.1";
	if (requireLocal && !std::filesystem::exists(sljitPath)
		&& !std::filesystem::exists(wasmBasePath)) {
		std::printf("FAIL: neither libSljit.so nor libWasmBase.so.1 is in game directory\n");
		++failures;
	} else {
		std::printf("ok: WasmJIT runtime deployed (%s)\n",
			std::filesystem::exists(sljitPath) ? "libSljit.so" : "libWasmBase.so.1");
	}
	if (failures != 0) {
		std::fprintf(stderr, "%d runtime module(s) failed\n", failures);
		return 1;
	}
	std::printf("MhLib consumer: OK\n");
	return 0;
}
