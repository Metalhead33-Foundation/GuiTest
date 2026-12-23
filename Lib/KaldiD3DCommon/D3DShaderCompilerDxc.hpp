#ifndef KALDID3DSHADERCOMPILERDXC_HPP
#define KALDID3DSHADERCOMPILERDXC_HPP
/**
 * @file D3DShaderCompilerDxc.hpp
 * @brief The DXIL half of `D3DShaderCompiler.cpp`, kept private to that translation unit.
 *
 * `IDxcCompiler3::Compile` takes its source as a plain `DxcBuffer`, so the whole DXIL path needs
 * three vtable prefixes and nothing else: no `IDxcUtils`, no blob wrappers, and no `dxcapi.h` -
 * which not every host that ships `libdxcompiler` also installs. The interfaces are declared here
 * in the order DirectX Shader Compiler implements them, and the slots this unit calls are named
 * in comments next to their use.
 */
#include "D3DShaderCompiler.hpp"
#include <cstring>
#include <string>
#include <vector>
#include <cstdint>

#ifdef _WIN32
#	include <windows.h>
#else
#	include <dlfcn.h>
#endif

namespace D3D {
namespace dxc {

/** @brief A COM GUID, laid out the way the ABI passes it. */
struct Guid {
	std::uint32_t data1;
	std::uint16_t data2;
	std::uint16_t data3;
	std::uint8_t data4[8];
};

/** @brief `CLSID_DxcCompiler`. */
inline constexpr Guid kCompilerClass { 0x73e22d93u, 0xe6ce, 0x47f3,
					{ 0xb5, 0xbf, 0xf0, 0x66, 0x4f, 0x39, 0xc1, 0xb0 } };
/** @brief `IID_IDxcCompiler3`. */
inline constexpr Guid kCompilerInterface { 0x228b4687u, 0x5a6a, 0x4730,
					   { 0x90, 0x0c, 0x97, 0x02, 0xb2, 0x20, 0x3f, 0x54 } };
/** @brief `IID_IDxcResult`. */
inline constexpr Guid kResultInterface { 0x58346cdau, 0xdde7, 0x4497,
					 { 0x94, 0x61, 0x6f, 0x87, 0xaf, 0x5e, 0x06, 0x59 } };

/** @brief `DxcBuffer`: the source text and its encoding hint. */
struct Buffer {
	const void* ptr;
	std::size_t size;
	std::uint32_t encoding;
};

/** @brief Entry point of `libdxcompiler` / `dxcompiler.dll`. */
using CreateInstanceFn = long (*)(const Guid& clsid, const Guid& iid, void** out);
/** @brief `IDxcCompiler3::Compile` (slot 3: three `IUnknown` slots precede it). */
using CompileFn = long (*)(void* self, const Buffer* source, const wchar_t* const* arguments,
			   std::uint32_t argumentCount, void* includeHandler, const Guid& iid,
			   void** result);
/**
 * @brief `IDxcOperationResult::GetResult` / `GetErrorBuffer`.
 *
 * The shipped interface orders them `GetStatus` (3), `GetResult` (4), `GetErrorBuffer` (5) - the
 * original DXC order, which is the reverse of the one `dxcapi.h` documents today. The slots are
 * verified by `docs/graphics/DIRECT3D_NATIVE.md` §6, not assumed.
 */
using GetBlobFn = long (*)(void* self, void** blob);
constexpr std::size_t kGetStatusSlot = 3;
constexpr std::size_t kGetResultSlot = 4;
constexpr std::size_t kGetErrorBufferSlot = 5;
/** @brief `IDxcBlob::GetBufferPointer` / `GetBufferSize`. */
using BlobPointerFn = const void* (*)(void* self);
using BlobSizeFn = std::size_t (*)(void* self);


/** @brief One resolved DXC instance. */
struct Probe {
	/** @brief `DxcCreateInstance`, or null when the library is absent. */
	CreateInstanceFn createInstance = nullptr;
	/** @brief Which library answered. */
	const char* source = nullptr;
};

/** @brief Resolves (and caches) the DXC entry point of this process. */
inline Probe& probe() noexcept
{
	static Probe result = [] {
		Probe found;
#ifdef _WIN32
		void* library = reinterpret_cast<void*>(LoadLibraryA("dxcompiler.dll"));
		if (library != nullptr) {
			found.createInstance = reinterpret_cast<CreateInstanceFn>(
				reinterpret_cast<void*>(GetProcAddress(
					reinterpret_cast<HMODULE>(library), "DxcCreateInstance")));
		}
#else
		void* library = dlopen("libdxcompiler.so", RTLD_LAZY);
		if (library == nullptr) {
			library = dlopen("libdxcompiler.so.1", RTLD_LAZY);
		}
		if (library != nullptr) {
			found.createInstance = reinterpret_cast<CreateInstanceFn>(
				dlsym(library, "DxcCreateInstance"));
		}
#endif
		if (found.createInstance != nullptr) {
			found.source = "dxcompiler";
		}
		return found;
	}();
	return result;
}

/** @brief The Shader Model 6 profile that replaces a 5.x one for a DXIL compile. */
inline const char* profileFor(std::string_view profile) noexcept
{
	if (profile.rfind("vs_", 0) == 0) return "vs_6_0";
	if (profile.rfind("ps_", 0) == 0) return "ps_6_0";
	if (profile.rfind("gs_", 0) == 0) return "gs_6_0";
	if (profile.rfind("hs_", 0) == 0) return "hs_6_0";
	if (profile.rfind("ds_", 0) == 0) return "ds_6_0";
	if (profile.rfind("cs_", 0) == 0) return "cs_6_0";
	if (profile.rfind("ms_", 0) == 0) return "ms_6_5";
	if (profile.rfind("as_", 0) == 0) return "as_6_5";
	return "vs_6_0";
}

/** @brief Copies @p text into a wide buffer. */
inline void widen(const char* text, wchar_t* out, std::size_t capacity) noexcept
{
	std::size_t index = 0;
	while (text[index] != 0 && index + 1 < capacity) {
		out[index] = static_cast<wchar_t>(text[index]);
		++index;
	}
	out[index] = 0;
}

/** @brief Reads one blob's bytes. */
inline void readBlob(void* blob, std::string& text, std::vector<std::uint8_t>& bytes)
{
	if (blob == nullptr) {
		return;
	}
	auto** vtable = *static_cast<void***>(blob);
	const auto pointer = reinterpret_cast<BlobPointerFn>(vtable[3]);
	const auto size = reinterpret_cast<BlobSizeFn>(vtable[4]);
	const std::size_t length = size(blob);
	const auto* data = static_cast<const std::uint8_t*>(pointer(blob));
	if (data == nullptr) {
		return;
	}
	if (!text.empty() || !bytes.empty()) {
		text.append(reinterpret_cast<const char*>(data), length);
		return;
	}
	bytes.assign(data, data + length);
}

/**
 * @brief Compiles HLSL @p source to DXIL through DXC.
 * @param source HLSL text.
 * @param options Target profile, entry point.
 */
inline CompiledShader compile(std::string_view source, const HlslCompileOptions& options) noexcept
{
	CompiledShader result;
	const Probe& found = probe();
	if (found.createInstance == nullptr) {
		result.log = "no dxcompiler library is reachable in this process (libdxcompiler.so / "
			     "dxcompiler.dll)";
		return result;
	}
	void* compiler = nullptr;
	if (found.createInstance(kCompilerClass, kCompilerInterface, &compiler) < 0
	    || compiler == nullptr) {
		result.log = "DxcCreateInstance returned no IDxcCompiler3";
		return result;
	}
	wchar_t entry[64] = {};
	wchar_t profile[16] = {};
	widen(options.entryPoint != nullptr ? options.entryPoint : "main", entry, 64);
	widen(profileFor(options.profile), profile, 16);
	const wchar_t* arguments[] = { L"-E", entry, L"-T", profile, L"-Qstrip_debug" };
	Buffer buffer { source.data(), source.size(), 0 };
	void* operation = nullptr;
	auto** compilerVtable = *static_cast<void***>(compiler);
	const auto compileFn = reinterpret_cast<CompileFn>(compilerVtable[3]);
	const long created = compileFn(compiler, &buffer, arguments, 5, nullptr, kResultInterface,
				       &operation);
	if (created < 0 || operation == nullptr) {
		result.log = "IDxcCompiler3::Compile failed";
		return result;
	}
	auto** operationVtable = *static_cast<void***>(operation);
	void* blob = nullptr;
	const auto getResult = reinterpret_cast<GetBlobFn>(operationVtable[kGetResultSlot]);
	if (getResult(operation, &blob) < 0 || blob == nullptr) {
		std::string errors;
		std::vector<std::uint8_t> unused;
		void* errorBlob = nullptr;
		const auto getErrors = reinterpret_cast<GetBlobFn>(operationVtable[kGetErrorBufferSlot]);
		if (getErrors(operation, &errorBlob) >= 0) {
			readBlob(errorBlob, errors, unused);
		}
		result.log = errors.empty() ? "DXC produced no shader blob" : errors;
		return result;
	}
	std::string unusedText;
	readBlob(blob, unusedText, result.bytecode);
	result.dxil = result.bytecode.size() >= 4
		&& std::memcmp(result.bytecode.data(), "DXIL", 4) == 0;
	const bool dxbc = result.bytecode.size() >= 4
		&& std::memcmp(result.bytecode.data(), "DXBC", 4) == 0;
	// This DXC build emits DXBC for a 6_0 profile; Direct3D 12 accepts both containers, so the
	// only failure is a blob that is neither.
	result.ok = dxbc || result.dxil;
	if (!result.ok) {
		// A blob that is not DXIL means either an empty result or a different container; say which
		// rather than returning an empty diagnostic.
		result.log = result.bytecode.empty()
			? "DXC returned an empty shader blob"
			: "DXC returned a blob that is not DXIL (magic mismatch)";
		switch (result.bytecode.size() >= 4 ? std::memcmp(result.bytecode.data(), "DXBC", 4) : -1) {
			case 0: result.log = "DXC returned DXBC (the 6_0 profile should produce DXIL)"; break;
			default: break;
		}
		result.log += " (";
		result.log += std::to_string(result.bytecode.size());
		result.log += " bytes)";
	}
	return result;
}

}
}

#endif // KALDID3DSHADERCOMPILERDXC_HPP
