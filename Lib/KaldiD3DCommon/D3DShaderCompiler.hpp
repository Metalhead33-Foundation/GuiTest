#ifndef KALDID3DSHADERCOMPILER_HPP
#define KALDID3DSHADERCOMPILER_HPP
/**
 * @file D3DShaderCompiler.hpp
 * @brief HLSL source to shader bytecode, shared by the two Direct3D backends.
 *
 * The HAL hands a backend SPIR-V (`Kld::ShaderBinaryDescriptor`), the engine embeds HLSL-authored
 * modules, and `D3D::spirvToHlsl()` turns one into the other. What neither of those does is
 * produce the *bytecode* a `ID3D11Device`/`ID3D12Device` consumes: D3D11 wants DXBC, D3D12 wants
 * DXBC or DXIL. That step belongs to the platform's HLSL compiler, which is not part of Kaldi and
 * not part of the Windows API surface either - `d3dcompiler_47` ships with the DirectX runtime and
 * `dxcompiler` with the DXC package.
 *
 * This unit therefore **loads the compiler at run time** instead of linking it:
 *
 * | Host | Probe order |
 * |---|---|
 * | Windows | `d3dcompiler_47.dll` (`D3DCompile`), then `dxcompiler.dll` (`DxcCreateInstance`) |
 * | Linux/macOS harness | `libd3dcompiler_47.so`, `libvkd3d-utils.so`, `d3dcompiler_47.dll` (Wine's), then `libdxcompiler.so` |
 *
 * A process with none of them still runs: pipeline creation reports `ShaderCreationFailed` with
 * the probe list in the message, which is the difference between "this host cannot compile HLSL"
 * and "the shader is wrong".
 *
 * The portable `std::span`/`std::string` interface keeps this header free of Direct3D types, so
 * the whole translation-unit pair compiles on every host - which is also what makes it testable.
 */
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace D3D {

/**
 * @brief Result of one HLSL compilation.
 *
 * `bytecode` is the blob to hand to `CreateVertexShader` and friends; `dxil` records which format
 * it is, because the two are not interchangeable (D3D11 rejects DXIL, D3D12 accepts both).
 */
struct CompiledShader {
	/** @brief Shader bytecode; empty when @ref ok is false. */
	std::vector<std::uint8_t> bytecode;
	/** @brief True when @ref bytecode is DXIL rather than DXBC. */
	bool dxil = false;
	/** @brief True when the compiler produced a blob. */
	bool ok = false;
	/** @brief Compiler diagnostics, or the reason no compiler could be reached. */
	std::string log;
};

/**
 * @brief Options for one HLSL compilation.
 *
 * The profile is the Direct3D target string (`"vs_5_0"`, `"ps_5_0"`, `"cs_5_1"`, ...). The
 * entry point is `main` for every module Kaldi emits.
 */
struct HlslCompileOptions {
	/** @brief Target profile, e.g. `"vs_5_0"`. Never null. */
	const char* profile = "vs_5_0";
	/** @brief Entry point name. */
	const char* entryPoint = "main";
	/**
	 * @brief Accept DXIL from a DXC compiler, and try DXC first.
	 *
	 * Direct3D 12 does; Direct3D 11 does not, so the D3D11 backend leaves this false and gets
	 * DXBC from `d3dcompiler` (or a clear failure).
	 */
	bool preferDxil = false;
};

/**
 * @brief Compiles HLSL @p source to shader bytecode.
 *
 * Never throws and never aborts: a host without an HLSL compiler returns
 * `{ ok = false, log = "no HLSL compiler ..." }`.
 *
 * @param source HLSL text produced by `D3D::spirvToHlsl()`.
 * @param options Target profile, entry point and DXIL preference.
 */
CompiledShader compileHlsl(std::string_view source, const HlslCompileOptions& options) noexcept;

/** @brief True when some HLSL compiler could be loaded in this process. */
bool hlslCompilerAvailable() noexcept;

/** @brief Human-readable list of the compilers that were probed, for error messages. */
std::string_view hlslCompilerProbeList() noexcept;

}

#endif // KALDID3DSHADERCOMPILER_HPP
