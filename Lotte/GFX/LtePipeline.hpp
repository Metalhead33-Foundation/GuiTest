#ifndef LTEPIPELINE_HPP
#define LTEPIPELINE_HPP
/**
 * @file LtePipeline.hpp
 * @brief Shader compilation and graphics-pipeline ownership for Lotte.
 *
 * @section ltepipeline_design Design notes
 *
 * The legacy version of this file carried two throw-away structs
 * (`ShaderModuleCreateInfo` / `ShaderModuleCreateInfoRef`) so that code could be
 * written "quickly". They are gone; the wire format between Lotte and Kaldi is
 * `Kld::ShaderBinaryDescriptor`, and `ShaderBinary` below is its owning
 * counterpart (Kaldi's descriptor is a non-owning view by contract).
 *
 * **Does shader compilation belong in Lotte?** Yes, but only as a library
 * function, never as a hidden side effect:
 *
 *  - the same `compileShaderProgram()` can be driven by a build tool for offline
 *    pre-compilation *or* at runtime for hot-reload/generated shaders, because it
 *    has no global state between calls;
 *  - Lotte stops at SPIR-V. Cross-compiling SPIR-V to GLSL/HLSL is a backend
 *    concern (`KaldiGLCommon/GlSpirvShader.hpp`, `KaldiD3DCommon/D3DSPirvShader.hpp`),
 *    exactly like the Vulkan backend consuming SPIR-V directly.
 *
 * **Which compiler?** [Naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga). This
 * header used to wrap glslang's HLSL front end; the `naga-experiment` branch
 * replaced it, and WGSL replaced HLSL as the authoring language. Naga is a Rust
 * crate, so the call goes through the C ABI declared in
 * `NagaBridge/include/NagaBridge.h` (see \ref mod_nagabridge). Nothing outside that
 * subproject depends on Rust, and nothing in this header depends on the bridge:
 * the contract is still SPIR-V 1.0 words plus a stage, not a compiler.
 * `docs/graphics/SHADERS.md` records why, what the change costs (no cross-stage
 * linking, no `#include` in the language, the coordinate-space flag) and what was
 * verified.
 *
 * **Is "Pipeline" too low level for Lotte?** A `Pipeline` here is a thin owning
 * container of compiled stages plus the vertex input Kaldi needs. Materials,
 * effect graphs and node-based shader authoring are a higher layer that does not
 * exist yet; when it does, it will *produce* a `Pipeline`, not replace it. That
 * decision is recorded here instead of being left as a TODO.
 *
 * @section ltepipeline_usage Typical use
 *
 * @code
 * Lotte::Gfx::IoShaderIncludeResolver includes(iosys);
 * std::vector<Lotte::Gfx::ShaderStageSource> stages = {
 *     { Kld::ShaderStage::Vertex,   vertexSource,   "ui.vs.hlsl" },
 *     { Kld::ShaderStage::Fragment, fragmentSource, "ui.ps.hlsl" },
 * };
 * Lotte::Gfx::Pipeline pipeline(Lotte::Gfx::compileShaderProgram(&includes, stages), attributes, stride);
 * auto binaries = pipeline.shaderDescriptors();  // hand these to Kld::oop_detail<>::createPipeline
 * @endcode
 */
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gfx {

class ShaderCache;

/**
 * @brief Identity of the shader compiler behind @ref compileShaderProgram.
 *
 * The tag names the bridge ABI, the Naga version and the SPIR-V target the bridge
 * is pinned to. It is part of every shader id (@ref computeShaderId), which is what
 * makes an upgraded compiler invalidate the cache instead of serving a module the
 * previous one wrote: the caller never has to remember to clear it.
 *
 * A build tool that wants to pre-populate the cache must use this same tag, which
 * is why it is public and why `naga-cli` is built from the same vendored crate.
 *
 * @return A stable, human-readable tag, for example
 *         `"naga 30.0.0 bridge-abi 1 vulkan-spirv1.0"`.
 */
MH_LOTTE_API std::string shaderToolchainTag();

/**
 * @brief Shading language the stage sources are authored in.
 *
 * HLSL is gone: from the `naga-experiment` branch on, WGSL is the engine's
 * authoring language. GLSL stays because Naga parses it as well, and a tool that
 * only has GLSL (or a shader ported from an older tree) should not need a
 * hand-written WGSL translation.
 */
enum class ShaderSourceLanguage : uint8_t {
	/** @brief WebGPU Shading Language (the engine's authoring language). */
	Wgsl,
	/** @brief OpenGL shading language, one stage per source, `#version` required. */
	Glsl
};

/**
 * @brief Stable lower-case name of a source language.
 * @param language Language to name.
 * @return `"wgsl"` or `"glsl"`; also the spelling that enters a shader id.
 */
MH_LOTTE_API const char* shaderSourceLanguageName(ShaderSourceLanguage language) noexcept;

/**
 * @brief Stable lower-case name of a pipeline stage.
 *
 * Covers all six `Kld::ShaderStage` values, including the two Naga cannot compile,
 * because a diagnostic has to be able to name what was asked for. The same
 * spelling is part of every shader cache key, so it must not change casually.
 *
 * @param stage Stage to name.
 * @return `"vertex"`, `"fragment"`, `"geometry"`, `"tess-control"`,
 *         `"tess-evaluation"` or `"compute"`.
 */
MH_LOTTE_API const char* shaderStageName(Kld::ShaderStage stage) noexcept;

/**
 * @brief Resolution hook for `#include` directives.
 *
 * Lotte deliberately does not depend on a specific file system here, so the
 * engine can feed includes from a PhysFS archive, a memory blob or the real
 * filesystem. Implementations must return the *complete* text of the include.
 *
 * @note WGSL has no `#include` directive, and Naga therefore has no includer
 * hook. `compileShaderProgram()` expands `#include "name"` / `#include <name>`
 * lines itself, recursively and with a depth limit, before the source reaches
 * Naga. Without a resolver an `#include` is an error rather than a silently
 * unparsable token.
 */
class MH_LOTTE_API ShaderIncludeResolver {
public:
	/** @brief Virtual destructor for implementations. */
	virtual ~ShaderIncludeResolver();

	/**
	 * @brief Resolves one include request.
	 * @param name The name written inside the `#include` directive.
	 * @param requestingFile The file that contains the directive (may be empty).
	 * @param outSource Receives the include text on success.
	 * @return @c true when the include was resolved.
	 */
	virtual bool resolve(std::string_view name, std::string_view requestingFile, std::string& outSource) = 0;
};

/**
 * @brief `ShaderIncludeResolver` backed by an Elvavena I/O system.
 *
 * The provided directory (default `/shaders/`) is prepended to every include name.
 */
class MH_LOTTE_API IoShaderIncludeResolver final : public ShaderIncludeResolver {
public:
	/**
	 * @brief Creates a resolver over @p iosys.
	 * @param iosys The I/O system include files are read from.
	 * @param directory Prefix prepended to every include name.
	 */
	explicit IoShaderIncludeResolver(Elv::Io::System& iosys, std::string_view directory = "/shaders/");

	/** @copydoc ShaderIncludeResolver::resolve */
	bool resolve(std::string_view name, std::string_view requestingFile, std::string& outSource) override;

private:
	Elv::Io::System* iosys_;
	std::string directory_;
};

/** @brief One stage of a shader program, as authored by the engine. */
struct ShaderStageSource {
	/** @brief Pipeline stage this source implements. */
	Kld::ShaderStage stage = Kld::ShaderStage::Vertex;
	/** @brief Complete source text; must stay alive for the duration of the call. */
	std::string_view source;
	/** @brief Optional file/debug name used in diagnostics and include resolution. */
	std::string_view debugName;
};

/**
 * @brief Options for compileShaderProgram().
 *
 * @note There is deliberately no "target environment" option. Lotte always emits
 * **Vulkan** SPIR-V 1.0, because that single blob has to serve every backend:
 *
 *  - the Vulkan backend consumes it as-is, so it must be Vulkan-legal;
 *  - the GL/GLES and D3D11/D3D12 backends cross-compile it with SPIRV-Cross, whose
 *    tested and documented input is Vulkan SPIR-V;
 *  - Naga's output is Vulkan SPIR-V by construction, so a second target would be a
 *    second contract.
 *
 * The SPIR-V -> GLSL/GLSL ES/HLSL translation belongs to the backends
 * (`KaldiGLCommon/GlSpirvShader`, `KaldiD3DCommon/D3DSpirvShader`), not to Lotte.
 *
 * @note Validation is not optional: Naga's SPIR-V writer consumes the module *and*
 * its `ModuleInfo`, so a module that validates is the only module that can be
 * written. The old `validate` knob would have meant writing unvalidated SPIR-V.
 */
struct ShaderCompileOptions {
	/** @brief Language of the supplied sources. */
	ShaderSourceLanguage language = ShaderSourceLanguage::Wgsl;
	/** @brief Entry point name inside every stage. */
	std::string_view entryPoint = "main";
	/**
	 * @brief Emit `OpSource`/`OpLine` debug information.
	 *
	 * Useful for a SPIR-V disassembler or a debugger; it makes the blob larger and
	 * is therefore off by default.
	 */
	bool generateDebugInfo = false;
};

/**
 * @brief Owning SPIR-V blob tagged with its pipeline stage.
 *
 * Kaldi's `Kld::ShaderBinaryDescriptor` is a non-owning `(stage, words, count)`
 * view; `ShaderBinary` is the owning counterpart so shader binaries can be
 * stored, moved and released safely. `descriptor()` produces a view that stays
 * valid as long as this object is alive and not modified.
 */
class MH_LOTTE_API ShaderBinary {
public:
	/** @brief Creates an empty binary; `stage()` is `Vertex` and `empty()` is true. */
	ShaderBinary();

	/**
	 * @brief Creates a binary from already compiled SPIR-V words.
	 * @param stage Pipeline stage the words implement.
	 * @param words SPIR-V words (magic number included).
	 */
	ShaderBinary(Kld::ShaderStage stage, std::vector<uint32_t> words);

	/** @brief Pipeline stage this binary implements. */
	Kld::ShaderStage stage() const noexcept { return stage_; }
	/** @brief Read-only access to the SPIR-V words. */
	const std::vector<uint32_t>& words() const noexcept { return words_; }
	/** @brief Mutable access to the SPIR-V words (invalidates outstanding descriptors). */
	std::vector<uint32_t>& words() noexcept { return words_; }
	/** @brief True when no SPIR-V words are stored. */
	bool empty() const noexcept { return words_.empty(); }
	/** @brief Size of the blob in bytes. */
	std::size_t byteSize() const noexcept { return words_.size() * sizeof(uint32_t); }

	/** @brief Non-owning Kaldi view over the stored words. */
	Kld::ShaderBinaryDescriptor descriptor() const noexcept;

private:
	Kld::ShaderStage stage_;
	std::vector<uint32_t> words_;
};

/**
 * @brief Owns the shader binaries and vertex input of one graphics pipeline.
 *
 * The class deliberately does not own Kaldi handles: creating the backend
 * pipeline happens through `Kld::oop_detail<>::createPipeline`, so a Lotte
 * pipeline can be reused for several backends or recorded into several command
 * buffers.
 */
class MH_LOTTE_API Pipeline {
public:
	/** @brief Creates an empty pipeline. */
	Pipeline();

	/**
	 * @brief Creates a pipeline from compiled stages and a vertex layout.
	 * @param shaderBinaries Compiled stages; at least one should be present.
	 * @param attributes Attribute descriptors describing the vertex stream.
	 * @param stride Byte size of one vertex.
	 */
	Pipeline(std::vector<ShaderBinary> shaderBinaries,
			 std::vector<Kld::AttributeDescriptor> attributes,
			 std::size_t stride);

	/** @brief The compiled stages. */
	const std::vector<ShaderBinary>& shaderBinaries() const noexcept { return shaderBinaries_; }
	/** @brief Mutable access to the compiled stages (invalidates outstanding descriptors). */
	std::vector<ShaderBinary>& shaderBinaries() noexcept { return shaderBinaries_; }

	/**
	 * @brief Kaldi vertex input view.
	 *
	 * The returned span points into this object and stays valid until the
	 * attribute list is replaced or the object is moved.
	 */
	Kld::VertexDescriptor vertexInput() const noexcept;

	/** @brief Replaces the vertex attribute list used by vertexInput(). */
	void setVertexAttributes(std::vector<Kld::AttributeDescriptor> attributes, std::size_t stride);

	/**
	 * @brief Builds the descriptor array Kaldi's create-pipeline command expects.
	 *
	 * The descriptors point into the stored binaries; keep this object alive and
	 * unmodified until the backend has processed the command queue.
	 */
	std::vector<Kld::ShaderBinaryDescriptor> shaderDescriptors() const;

	/** @brief Finds a stage by name; returns @c nullptr when absent. */
	const ShaderBinary* findStage(Kld::ShaderStage stage) const noexcept;

private:
	std::vector<ShaderBinary> shaderBinaries_;
	std::vector<Kld::AttributeDescriptor> attributes_;
	std::size_t stride_ = 0;
};

/**
 * @brief Compiles every stage independently to one Vulkan SPIR-V 1.0 blob per stage.
 *
 * @note **Stages are no longer linked together.** glslang could parse a vertex and
 * a fragment stage as one program and report an interface mismatch up front; a
 * WGSL module *is* one stage, and Naga has no linker, so a mismatched `@location`
 * between two stages is caught by the driver/pipeline creation instead. The one
 * thing that still catches mistakes early is within-module validation: types,
 * resource bindings and uniformity are checked per stage before any SPIR-V is
 * emitted.
 *
 * The ordering of the result matches the ordering of @p stages.
 *
 * @param includes Optional include resolver; pass @c nullptr to reject `#include`.
 *        WGSL has no `#include`, so this expands Lotte's `#include` lines before
 *        Naga sees the source (see @ref ShaderIncludeResolver).
 * @param stages Source of every stage of the program.
 * @param options Language, entry point and debug-info knobs.
 * @param cache Optional shader cache; @c nullptr compiles every call.
 *        When given, each stage is looked up by the id of its *expanded* source
 *        (see @ref computeShaderId) and a hit skips the compiler entirely, so a
 *        warm cache removes Naga from the start-up path. The cache owns the
 *        decision to store; this function only offers the fresh bytes, and it
 *        records its own compiler time in the cache's stats.
 * @return One SPIR-V binary per entry of @p stages.
 *
 * @throws std::invalid_argument When the stage list is empty, a stage is duplicated,
 *         a source is empty or a stage Naga cannot express (geometry, tessellation)
 *         is requested.
 * @throws std::runtime_error When Naga rejects the source or fails to emit SPIR-V;
 *         the message contains Naga's diagnostics.
 *
 * @note A cached entry is trusted only as far as @ref shaderArtifactIsValid can
 * check it: a truncated file is rejected and recompiled, but the cache cannot tell
 * whether a well-formed module is *current*. That is why the toolchain tag is part
 * of the id rather than a version stored in the file.
 *
 * @note The bridge keeps no state between calls, but Naga is not documented as
 * reentrant with respect to one another. Compile from one thread at a time.
 */
std::vector<ShaderBinary> compileShaderProgram(ShaderIncludeResolver* includes,
											   std::span<const ShaderStageSource> stages,
											   const ShaderCompileOptions& options = {},
											   ShaderCache* cache = nullptr);

}
}

#endif // LTEPIPELINE_HPP
