/**
 * @file D3DShaderCompiler.cpp
 * @brief Implements D3DShaderCompiler.hpp: a run-time bridge to the platform HLSL compiler.
 *
 * Nothing here is Direct3D-specific beyond the `D3DCompile` signature itself: the loader calls the
 * two documented entry points through function pointers, so the same translation unit serves
 * Direct3D 11, Direct3D 12, and a Linux harness with DXVK or vkd3d.
 */
#include "D3DShaderCompiler.hpp"
#include "D3DShaderCompilerDxc.hpp"
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#	include <windows.h>
#else
#	include <dlfcn.h>
#endif

namespace D3D {

namespace {

/** @brief Signature of `d3dcompiler`'s `D3DCompile`, spelled once for both platforms. */
using CompileFn = long (*)(const void* source, std::size_t sourceSize, const char* sourceName,
			   const void* defines, void* include, const char* entryPoint,
			   const char* target, unsigned flags1, unsigned flags2, void** code,
			   void** errorMessages);

/** @brief Minimal view of a `ID3DBlob`: only `GetBufferPointer`/`GetBufferSize` are needed. */
struct BlobVtbl;

/** @brief Flags shared with the Direct3D headers (`D3DCOMPILE_*`), spelled here to avoid them. */
constexpr unsigned kCompileEnableStrictness = 1u << 11;
constexpr unsigned kCompilePackMatrixColumnMajor = 1u << 3;

/** @brief Opens a shared library, or null. */
void* openLibrary(const char* name) noexcept
{
#ifdef _WIN32
	return reinterpret_cast<void*>(LoadLibraryA(name));
#else
	return dlopen(name, RTLD_LAZY);
#endif
}

/** @brief Resolves one symbol from an opened library. */
template <typename T>
T resolve(void* library, const char* symbol) noexcept
{
#ifdef _WIN32
	return reinterpret_cast<T>(reinterpret_cast<void*>(
		GetProcAddress(reinterpret_cast<HMODULE>(library), symbol)));
#else
	return reinterpret_cast<T>(dlsym(library, symbol));
#endif
}

/** @brief The compilers this build probes, in order. */
constexpr const char* kProbes[] = {
#ifdef _WIN32
	"d3dcompiler_47.dll", "dxcompiler.dll"
#else
	"libd3dcompiler_47.so", "libvkd3d-utils.so", "libvkd3d-utils.so.1", "d3dcompiler_47.dll", "libdxcompiler.so"
#endif
};

/** @brief Cached result of the probe: one `D3DCompile` per process. */
struct CompilerProbe {
	CompileFn compile = nullptr;
	const char* source = nullptr;
};

CompilerProbe& probe() noexcept
{
	static CompilerProbe result = [] {
		CompilerProbe found;
		for (const char* name : kProbes) {
			void* library = openLibrary(name);
			if (library == nullptr) {
				continue;
			}
			if (CompileFn compile = resolve<CompileFn>(library, "D3DCompile")) {
				found.compile = compile;
				found.source = name;
				return found;
			}
			// `dxcompiler` has no `D3DCompile`; its `DxcCreateInstance` interface is not part of
			// the portable subset this bridge exposes, so the probe keeps looking.
		}
		return found;
	}();
	return result;
}

} // namespace

bool hlslCompilerAvailable() noexcept
{
	return probe().compile != nullptr;
}

std::string_view hlslCompilerProbeList() noexcept
{
	return "d3dcompiler_47.dll / libd3dcompiler_47.so / libvkd3d-utils.so / libvkd3d-utils.so.1";
}

CompiledShader compileHlsl(std::string_view source, const HlslCompileOptions& options) noexcept
{
	CompiledShader result;
	if (options.preferDxil) {
		// Direct3D 12 wants DXIL: DXC first, then `d3dcompiler` (which produces DXBC, also valid).
		result = dxc::compile(source, options);
		if (result.ok || !source.empty()) {
			return result;
		}
	}
	const CompilerProbe& compiler = probe();
	if (compiler.compile == nullptr) {
		result.log = "no HLSL compiler is reachable in this process (probed ";
		result.log += hlslCompilerProbeList();
		result.log += "); the Direct3D backends need d3dcompiler or an equivalent";
		return result;
	}
	if (source.empty()) {
		result.log = "the HLSL source is empty";
		return result;
	}
	void* code = nullptr;
	void* messages = nullptr;
	const long hr = compiler.compile(source.data(), source.size(), "kaldi.hlsl", nullptr, nullptr,
					 options.entryPoint != nullptr ? options.entryPoint : "main",
					 options.profile, kCompileEnableStrictness | kCompilePackMatrixColumnMajor,
					 0, &code, &messages);
	// Both blobs are COM objects with a two-slot vtable (`QueryInterface`/`AddRef`/`Release`
	// are the first three entries); `Release` is index 2.
	const auto releaseBlob = [](void* blob) {
		if (blob == nullptr) {
			return;
		}
		void*** vtable = static_cast<void***>(blob);
		using ReleaseFn = unsigned long (*)(void*);
		reinterpret_cast<ReleaseFn>((*vtable)[2])(blob);
	};
	const auto blobBytes = [](void* blob, std::size_t& size) -> const void* {
		if (blob == nullptr) {
			return nullptr;
		}
		void** vtable = static_cast<void**>(blob);
		using SizeFn = std::size_t (*)(void*);
		using PointerFn = const void* (*)(void*);
		size = reinterpret_cast<SizeFn>(vtable[3])(blob);
		return reinterpret_cast<PointerFn>(vtable[4])(blob);
	};
	if (messages != nullptr) {
		std::size_t length = 0;
		if (const char* text = static_cast<const char*>(blobBytes(messages, length))) {
			result.log.assign(text, length);
		}
		releaseBlob(messages);
	}
	if (hr < 0 || code == nullptr) {
		if (result.log.empty()) {
			result.log = "D3DCompile failed with HRESULT 0x";
			char text[16] = {};
			std::snprintf(text, sizeof(text), "%08lx", static_cast<unsigned long>(hr));
			result.log += text;
		}
		releaseBlob(code);
		return result;
	}
	std::size_t size = 0;
	if (const void* bytes = blobBytes(code, size)) {
		const auto* begin = static_cast<const std::uint8_t*>(bytes);
		result.bytecode.assign(begin, begin + size);
		// DXIL blobs start with 'DXIL'; DXBC ones with 'DXBC'.
		result.dxil = result.bytecode.size() >= 4 && std::memcmp(result.bytecode.data(), "DXIL", 4) == 0;
		result.ok = !result.bytecode.empty();
	}
	releaseBlob(code);
	return result;
}

}
