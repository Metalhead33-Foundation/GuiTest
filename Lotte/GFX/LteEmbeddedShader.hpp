#ifndef LTEEMBEDDEDSHADER_HPP
#define LTEEMBEDDEDSHADER_HPP
/**
 * @file LteEmbeddedShader.hpp
 * @brief The shader modules compiled into the library at build time.
 *
 * This is the `offline-shaders-experiment` answer to a question the previous branch
 * answered differently: *where does SPIR-V come from?* There it was produced at run
 * time by Naga, hidden behind `Gfx::compileShaderProgram()` and a cache that existed
 * only to make that call cheap. Here it is produced **once, at build time**, by
 * `ShaderGen`, and Lotte links the words as plain `const std::uint32_t` arrays.
 *
 * @section lteembedded_design Why embedding and not a file
 *
 * A shipped engine cannot assume it owns the working directory, that a `.spv` beside
 * the executable is the right one, or that the file survived an installer. Compiling
 * the modules into the binary removes all three questions: a module is available
 * exactly when the code that needs it is. Qt's `qrc` does the same thing, and it is
 * not an option here - this is a non-Qt project that will be converted to CMake - so
 * the embedder is a generated `.cpp` with byte arrays, which every toolchain links.
 *
 * @section lteembedded_lookup Lookup
 *
 * Modules are addressed by name (`"gui.colour.vert"`), the name that also appears in
 * the manifest (`Lotte/Shaders/shaders.manifest`) and in the generated table. The
 * lookup is a linear scan over six to a few dozen entries performed once per
 * pipeline, so it is not worth a map; `embeddedShader()` throws for an unknown
 * name because that is a programming error, not a run-time condition.
 *
 * @section lteembedded_toolchain What produced the words
 *
 * HLSL goes through `dxc -spirv ... -fspv-target-env=vulkan1.0`, WGSL through
 * `naga-cli --keep-coordinate-space`, and every module is validated and optimized
 * (`spirv-opt -O`) by the same tool before it is embedded. `ShaderGen` records the
 * versions it used in `embeddedShaderToolchainTag()` - the build log is the
 * evidence, and the string is what a stale binary reports when it is asked.
 *
 * @note The modules are **Vulkan SPIR-V 1.0**, like every other blob in this tree: the
 * Vulkan backend consumes them, the GL family translates them with SPIRV-Cross and
 * Direct3D with the same library. Nothing in this header depends on how that works.
 */
#include <Lotte/LotteLib.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace Lotte {
namespace Gfx {

/**
 * @brief One shader module compiled into the library.
 *
 * Aggregate, trivially constructible and pointing into static storage: the generated
 * table is a `const` array of these, so no module is copied, allocated or
 * registered at run time.
 */
struct EmbeddedShader {
	/** @brief Stable identifier, for example `"gui.colour.vert"`. */
	const char* name = "";
	/** @brief Pipeline stage the module implements. */
	Kld::ShaderStage stage = Kld::ShaderStage::Vertex;
	/**
	 * @brief Entry point the module exports.
	 *
	 * Always `"main"` today: `Kld::ShaderBinaryDescriptor` has no field to name
	 * another one, so a module with a different entry point could not be bound.
	 */
	const char* entryPoint = "main";
	/** @brief Authoring language the module was compiled from: `"hlsl"` or `"wgsl"`. */
	const char* sourceLanguage = "hlsl";
	/** @brief First word of the module; starts with the SPIR-V magic number. */
	const std::uint32_t* words = nullptr;
	/** @brief Number of words in the module. */
	std::size_t wordCount = 0;

	/** @brief Size of the module in bytes. */
	std::size_t byteSize() const noexcept { return wordCount * sizeof(std::uint32_t); }

	/** @brief Non-owning view over the words. */
	std::span<const std::uint32_t> wordSpan() const noexcept { return { words, wordCount }; }

	/** @brief Non-owning Kaldi view, ready to be handed to a pipeline command. */
	Kld::ShaderBinaryDescriptor descriptor() const noexcept;
};

/**
 * @brief Every module compiled into this build, in manifest order.
 * @return A static span; never empty in a correctly built tree.
 */
MH_LOTTE_API std::span<const EmbeddedShader> embeddedShaders() noexcept;

/**
 * @brief Finds a module by name.
 * @param name Manifest name, for example `"text.frag"`.
 * @return The module, or @c nullptr when the name is not part of this build.
 */
MH_LOTTE_API const EmbeddedShader* findEmbeddedShader(std::string_view name) noexcept;

/**
 * @brief Finds a module by name, or throws.
 * @param name Manifest name.
 * @return A reference into the static table.
 * @throws std::out_of_range When the name is not part of this build; the message
 *         lists the names that are.
 */
MH_LOTTE_API const EmbeddedShader& embeddedShader(std::string_view name);

/**
 * @brief The compilers that produced the modules in this binary.
 * @return For example `"dxc 1.8(dev;4597-fd7e54bc) + spirv-opt v2026.4 -O"`.
 */
MH_LOTTE_API std::string_view embeddedShaderToolchainTag() noexcept;

} // namespace Gfx
} // namespace Lotte

#endif // LTEEMBEDDEDSHADER_HPP
