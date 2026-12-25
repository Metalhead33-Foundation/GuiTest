#ifndef KALDIGLSPIRVSHADER_HPP
#define KALDIGLSPIRVSHADER_HPP
/**
 * @file GlSpirvShader.hpp
 * @brief SPIR-V to GLSL / GLSL ES cross-compilation shared by KaldiGL and KaldiGLES.
 *
 * Kaldi's HAL contract is SPIR-V-only (`Kld::ShaderBinaryDescriptor`) and that blob
 * is always Vulkan SPIR-V, so every GL-family backend has to turn it back into GLSL
 * text that `glShaderSource()` consumes. That translation is identical for desktop
 * OpenGL and OpenGL ES apart from the version, the `es` flag and the default
 * precisions - which is exactly what `GlslOptions` parameterises.
 *
 * @note This is the only shader path for **both** dialects, and it has to be.
 * `GL_ARB_gl_spirv` does **not** consume Vulkan SPIR-V: it takes OpenGL SPIR-V, a
 * different environment profile of the same format, which only a GLSL front end
 * (`glslang` with the OpenGL target) can produce. The chain on desktop GL is
 * therefore Vulkan SPIR-V -> this translation -> GLSL -> glslang -> OpenGL SPIR-V,
 * and feeding the Vulkan module to `glShaderBinary` directly is not a shortcut but a
 * bug: the driver need not reject it, and the one that was tried linked happily and
 * drew near-black frames. OpenGL ES has no SPIR-V loader at all. The measurement is
 * in `docs/graphics/SHADERS.md` §5.1.
 *
 * This header used to live in `KaldiGL/` and carried the legacy
 * `ShaderModuleCreateInfo(Ref)` structs. Both are gone: the entry points either
 * take a `std::span<const uint32_t>` of SPIR-V words or a
 * `Kld::ShaderBinaryDescriptor`.
 *
 * @section kaldigl_spirv_cache On-disk shader caches
 *
 * The legacy TODO asked for a shader cache "without connecting this library
 * directly to our I/O modules". That is what `GlslCacheCallbacks` is for: the
 * backend (or Lotte, or the host application) registers two plain C function
 * pointers and decides where the cache lives. Pass a default-constructed
 * `GlslCacheCallbacks` to disable caching entirely.
 */
#include "GlBackend.hpp"
#include <Kaldi/KaldiOperation.hpp>
#include <spirv_cross/spirv_glsl.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace KALDIGL_NS {

/**
 * @brief Options for the SPIR-V -> GLSL translation.
 *
 * The defaults come from defaultGlslOptions(), which is dialect-aware: 4.30
 * core on desktop OpenGL, 3.20 ES on OpenGL ES.
 */
struct GlslOptions {
	/** @brief GLSL version written into the `#version` directive (430 or 320). */
	uint32_t version = 430;
	/** @brief Emit `#version 320 es` style GLSL ES output. */
	bool es = false;
	/** @brief Rewrite clip-space Z to the OpenGL [-1, 1] convention. */
	bool fixupClipspace = true;
	/** @brief Keep Vulkan semantics (set/binding decorations, no default uniforms). */
	bool vulkanSemantics = false;
	/** @brief Default precision for floating point fragment variables. */
	spirv_cross::CompilerGLSL::Options::Precision fragmentFloatPrecision =
		spirv_cross::CompilerGLSL::Options::DontCare;
	/** @brief Default precision for integer fragment variables. */
	spirv_cross::CompilerGLSL::Options::Precision fragmentIntPrecision =
		spirv_cross::CompilerGLSL::Options::DontCare;
};

/** @brief Returns the translation defaults for the dialect this unit was built for. */
GlslOptions defaultGlslOptions() noexcept;

/**
 * @brief Optional cache hooks for an external shader cache.
 *
 * `load` returns @c true when it filled @p outGlsl from the cache. `store`
 * receives the freshly generated source and may ignore it.
 */
struct GlslCacheCallbacks {
	/** @brief Cache lookup; may be @c nullptr. */
	bool (*load)(void* userData, std::span<const uint32_t> spirv, std::string& outGlsl);
	/** @brief Cache fill; may be @c nullptr. */
	void (*store)(void* userData, std::span<const uint32_t> spirv, std::string_view glsl);
	/** @brief Opaque pointer forwarded to both callbacks. */
	void* userData;
};

/**
 * @brief Heuristically validates a SPIR-V word blob.
 *
 * Checks the magic number and that at least the five-word module header is present.
 */
bool isSpirvBinary(std::span<const uint32_t> spirv) noexcept;

/**
 * @brief One merged sampler-to-texture-unit pair a GL program uses.
 *
 * OpenGL has no separate sampler descriptors: the combined `sampler2D` variable's binding is
 * its texture unit (the image's binding), and the sampler object is attached to that unit with
 * `glBindSampler(unit, sampler)`. Vulkan and D3D bind the sampler by its set-1 binding instead.
 * This record translates the two so `OpBindSampler(slot)` reaches every unit that samples
 * through `samplerBinding`.
 */
struct GlSamplerUnit {
	/// @brief Set-1 sampler binding from SPIR-V.
	std::uint32_t samplerBinding = 0;
	/// @brief Set-0 image binding, which is the GL texture unit of the merged sampler.
	std::uint32_t textureUnit = 0;
};

/**
 * @brief Maps sampler bindings to the GL texture units that use them.
 * @param spirv Validated Vulkan SPIR-V words.
 * @return One entry per real (image, sampler) pair, sorted by sampler binding then unit.
 *
 * Dummy samplers created for image-only queries/fetches are omitted: those GLSL variables carry
 * no user sampler state.
 */
[[nodiscard]] std::vector<GlSamplerUnit> spirvSamplerUnits(std::span<const std::uint32_t> spirv);

/** @brief Same as above for a Kaldi shader binary descriptor. */
[[nodiscard]] std::vector<GlSamplerUnit> spirvSamplerUnits(const Kld::ShaderBinaryDescriptor& binary);

/**
 * @brief True when a module reads or writes the sample variables `gl_SampleID`,
 *        `gl_SamplePosition` or `gl_SampleMask`.
 * @param spirv Validated Vulkan SPIR-V words.
 * @return True for a fragment module that uses any of the three builtins.
 *
 * Desktop OpenGL only runs a fragment shader once per sample when `GL_SAMPLE_SHADING` is
 * enabled at a minimum rate of 1.0 - and a program that reads `gl_SampleID` gets undefined
 * values otherwise - while OpenGL ES 3.2 has no such state and derives per-sample execution
 * from the builtins. The executor therefore asks this of a program it is about to bind and
 * toggles the state with it; the check is a reflection over the module's builtin interface.
 */
[[nodiscard]] bool spirvUsesSampleVariables(std::span<const std::uint32_t> spirv);

/** @brief Same as above for a Kaldi shader binary descriptor. */
[[nodiscard]] bool spirvUsesSampleVariables(const Kld::ShaderBinaryDescriptor& binary);

/** @brief Cross-compiles SPIR-V words to GLSL source text. */
std::string spirvToGlsl(std::span<const uint32_t> spirv, const GlslOptions& options = defaultGlslOptions());

/** @brief Same as above, but consults the supplied shader cache first. */
std::string spirvToGlsl(std::span<const uint32_t> spirv, const GlslOptions& options, const GlslCacheCallbacks& cache);

/** @brief Cross-compiles a Kaldi shader binary handed over by the HAL. */
std::string spirvToGlsl(const Kld::ShaderBinaryDescriptor& binary, const GlslOptions& options = defaultGlslOptions());

/** @brief Same as above, but consults the supplied shader cache first. */
std::string spirvToGlsl(const Kld::ShaderBinaryDescriptor& binary, const GlslOptions& options, const GlslCacheCallbacks& cache);

}
#endif // KALDIGLSPIRVSHADER_HPP
