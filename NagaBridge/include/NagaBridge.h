#ifndef NAGABRIDGE_H
#define NAGABRIDGE_H
/**
 * @file NagaBridge.h
 * @brief C ABI over [Naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga): shader source in, Vulkan SPIR-V out.
 *
 * Naga is a Rust crate and publishes no C or C++ bindings. This header is the
 * hand-written contract of the thin Rust `cdylib` in `NagaBridge/src/lib.rs`,
 * which compiles one shader stage at a time and returns the SPIR-V words or an
 * error message. It exists so a C++ library (Lotte) can call Naga at run time
 * without a Rust toolchain in the consuming build: only `NagaBridge` itself is
 * built by cargo.
 *
 * The generated module is the one the rest of the engine expects:
 *
 * - **Vulkan SPIR-V 1.0**, because one blob serves every backend (Vulkan reads
 *   it as-is, GL/GLES and D3D cross-compile it with SPIRV-Cross);
 * - **explicit bindings and locations**: WGSL's `@group`/`@binding` become
 *   `DescriptorSet`/`Binding`, and `@location(n)` becomes `Location(n)`;
 * - **no coordinate-space flip**: Naga's `ADJUST_COORDINATE_SPACE` writer flag is
 *   deliberately off, because Kaldi's clip-space conventions already map the
 *   engine's top-left pixel space onto the backend (`Gfx::ClipSpaceConventions`).
 *
 * Every function is safe to call from C and C++; no Rust type appears in the
 * ABI. A panic inside Naga is caught and reported as
 * @ref NAGA_BRIDGE_STATUS_INTERNAL_ERROR, never unwound across the boundary.
 *
 * @section nagabridge_usage Typical use
 *
 * @code{.c}
 * NagaBridgeCompileRequest request = {0};
 * request.source = sourceText;
 * request.sourceLength = sourceLength;
 * request.fileName = "ui.vert.wgsl";
 * request.entryPoint = "main";
 * request.language = NAGA_BRIDGE_LANGUAGE_WGSL;
 * request.stage = NAGA_BRIDGE_STAGE_VERTEX;
 *
 * NagaBridgeResult result = naga_bridge_compile(&request);
 * if (result.status != NAGA_BRIDGE_STATUS_OK) {
 *     fprintf(stderr, "%s\n", result.message);
 *     naga_bridge_free_string(result.message);
 *     return;
 * }
 * // result.words[0] == 0x07230203, result.wordCount > 5
 * naga_bridge_free_words(result.words, result.wordCount);
 * @endcode
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief ABI revision of this header and the library behind it. */
#define NAGA_BRIDGE_ABI_VERSION 1u

/** @brief Writer flag: emit `OpLine`/`OpSource` debug information. */
#define NAGA_BRIDGE_FLAG_DEBUG_INFO 1u

/** @brief Shading language of the supplied source. */
typedef enum NagaBridgeLanguage {
	/** @brief WebGPU Shading Language, full module with entry-point attributes. */
	NAGA_BRIDGE_LANGUAGE_WGSL = 0,
	/** @brief GLSL, one stage per source (`#version` required). */
	NAGA_BRIDGE_LANGUAGE_GLSL = 1
} NagaBridgeLanguage;

/**
 * @brief Pipeline stage the source implements.
 *
 * Naga's front ends and its SPIR-V writer know only these three stages; a
 * geometry or tessellation stage is rejected with
 * @ref NAGA_BRIDGE_STATUS_INVALID_ARGUMENT.
 */
typedef enum NagaBridgeStage {
	/** @brief Vertex shader. */
	NAGA_BRIDGE_STAGE_VERTEX = 0,
	/** @brief Fragment (pixel) shader. */
	NAGA_BRIDGE_STAGE_FRAGMENT = 1,
	/** @brief Compute shader. */
	NAGA_BRIDGE_STAGE_COMPUTE = 2
} NagaBridgeStage;

/** @brief Outcome of a call; every non-OK value still carries a message. */
typedef enum NagaBridgeStatus {
	/** @brief Success: @ref NagaBridgeResult::words holds the module. */
	NAGA_BRIDGE_STATUS_OK = 0,
	/** @brief A null pointer, an unknown enum value or a non-UTF-8 source. */
	NAGA_BRIDGE_STATUS_INVALID_ARGUMENT = 1,
	/** @brief The front end rejected the source; the message contains its diagnostics. */
	NAGA_BRIDGE_STATUS_PARSE_ERROR = 2,
	/** @brief The module parsed but failed validation (types, bindings, uniformity). */
	NAGA_BRIDGE_STATUS_VALIDATION_ERROR = 3,
	/** @brief The entry point is absent or declared for a different stage. */
	NAGA_BRIDGE_STATUS_ENTRY_POINT_ERROR = 4,
	/** @brief The SPIR-V writer failed after a successful validation. */
	NAGA_BRIDGE_STATUS_EMIT_ERROR = 5,
	/** @brief Naga panicked; the process survives and the message names the panic. */
	NAGA_BRIDGE_STATUS_INTERNAL_ERROR = 6
} NagaBridgeStatus;

/** @brief Arguments of @ref naga_bridge_compile; zero-initialise before filling. */
typedef struct NagaBridgeCompileRequest {
	/** @brief Source text; required, need not be NUL-terminated when @ref sourceLength is set. */
	const char* source;
	/** @brief Source length in bytes, or `0` when @ref source is NUL-terminated. */
	size_t sourceLength;
	/** @brief Optional file name used in diagnostics and debug info; may be `NULL`. */
	const char* fileName;
	/** @brief Entry point name; `NULL` or empty means `main`. */
	const char* entryPoint;
	/** @brief One of @ref NagaBridgeLanguage. */
	uint32_t language;
	/** @brief One of @ref NagaBridgeStage. */
	uint32_t stage;
	/** @brief Bit mask of `NAGA_BRIDGE_FLAG_*` values. */
	uint32_t flags;
} NagaBridgeCompileRequest;

/** @brief Outcome of @ref naga_bridge_compile. */
typedef struct NagaBridgeResult {
	/** @brief Status code; everything except @ref NAGA_BRIDGE_STATUS_OK is a failure. */
	NagaBridgeStatus status;
	/** @brief SPIR-V words (magic included), owned by the caller; `NULL` on failure. */
	uint32_t* words;
	/** @brief Number of words in @ref words; `0` on failure. */
	size_t wordCount;
	/** @brief NUL-terminated diagnostic on failure, `NULL` on success; free with @ref naga_bridge_free_string. */
	char* message;
} NagaBridgeResult;

/**
 * @brief Compiles one shader stage to Vulkan SPIR-V 1.0.
 *
 * Validation is always on: the SPIR-V writer needs Naga's `ModuleInfo`, and an
 * unvalidated module would be a blob the Vulkan backend could only reject later.
 *
 * @param request Compile arguments; must not be `NULL`.
 * @return The module or a diagnostic. Both payloads are caller-owned and must be
 *         released with @ref naga_bridge_free_words / @ref naga_bridge_free_string.
 */
NagaBridgeResult naga_bridge_compile(const NagaBridgeCompileRequest* request);

/**
 * @brief Releases the word buffer of a successful @ref naga_bridge_compile.
 * @param words Pointer from @ref NagaBridgeResult::words; `NULL` is ignored.
 * @param wordCount Count from @ref NagaBridgeResult::wordCount.
 */
void naga_bridge_free_words(uint32_t* words, size_t wordCount);

/**
 * @brief Releases a diagnostic string.
 * @param text Pointer from @ref NagaBridgeResult::message; `NULL` is ignored.
 */
void naga_bridge_free_string(char* text);

/** @brief Returns the ABI revision; equals @ref NAGA_BRIDGE_ABI_VERSION. */
uint32_t naga_bridge_abi_version(void);

/**
 * @brief Returns a static, never-freed description of the bridge and its Naga version.
 * @return NUL-terminated string that lives for the whole process.
 */
const char* naga_bridge_version(void);

#ifdef __cplusplus
}
#endif

#endif // NAGABRIDGE_H
