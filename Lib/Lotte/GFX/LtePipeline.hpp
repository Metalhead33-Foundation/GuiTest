#ifndef LTEPIPELINE_HPP
#define LTEPIPELINE_HPP
/**
 * @file LtePipeline.hpp
 * @brief Graphics-pipeline ownership for Lotte.
 *
 * @section ltepipeline_design Design notes
 *
 * **Where the SPIR-V comes from.** Not from here. `offline-shaders-experiment`
 * removed the run-time compiler from this library completely: `compileShaderProgram()`,
 * its include resolver, its language enum and the shader cache that existed only to
 * make that call cheap are all gone. Modules are produced at build time by
  * `ShaderGen` (dxc for HLSL, naga for WGSL - both host tools, never vendored),
 * validated, optimized and linked
 * into the binary; @ref Lotte::Gfx::embeddedShader looks them up by name. A pipeline
 * is therefore built from data that cannot fail, cannot be missing and costs nothing
 * to obtain - see `docs/graphics/OFFLINE_SHADERS.md`.
 *
 * **Why keep the class at all?** Because it is not a compiler. A `Pipeline` owns the
 * compiled stages plus the vertex input Kaldi needs, and hands both to the backend:
 * `shaderDescriptors()` produces the `Kld::ShaderBinaryDescriptor` views that
 * `Kld::oop_detail<>::createPipeline` consumes. Materials, effect graphs and
 * node-based shader authoring are a higher layer that does not exist yet; when it
 * does, it will *produce* a `Pipeline`, not replace it.
 *
 * **Lotte stops at SPIR-V.** Cross-compiling SPIR-V to GLSL/HLSL is a backend
 * concern (`KaldiGLCommon/GlSpirvShader.hpp`, `KaldiD3DCommon/D3DSpirvShader.hpp`),
 * exactly like the Vulkan backend consuming SPIR-V directly.
 *
 * @section ltepipeline_usage Typical use
 *
 * @code
 * const auto& vs = Lotte::Gfx::embeddedShader("gui.colour.vert");
 * const auto& fs = Lotte::Gfx::embeddedShader("gui.colour.frag");
 * Lotte::Gfx::Pipeline pipeline(
 *     { Lotte::Gfx::ShaderBinary(vs.stage, vs.wordSpan()),
 *       Lotte::Gfx::ShaderBinary(fs.stage, fs.wordSpan()) },
 *     attributes, stride);
 * const auto binaries = pipeline.shaderDescriptors();  // hand these to createPipeline
 * @endcode
 */
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <Lotte/LotteLib.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief Stable lower-case name of a pipeline stage.
 *
 * Used by diagnostics and by `ShaderGen`'s manifest, whose `stage` column uses the
 * same spelling, so this table is part of the tree's vocabulary.
 *
 * @param stage Stage to name.
 * @return `"vertex"`, `"fragment"`, `"geometry"`, `"tess-control"`,
 *         `"tess-evaluation"` or `"compute"`.
 */
MH_LOTTE_API const char* shaderStageName(Kld::ShaderStage stage) noexcept;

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

	/**
	 * @brief Creates a binary by copying a non-owning run of words.
	 * @param stage Pipeline stage the words implement.
	 * @param words SPIR-V words (magic number included), for example
	 *        `EmbeddedShader::wordSpan()`.
	 */
	ShaderBinary(Kld::ShaderStage stage, std::span<const uint32_t> words);

	/** @brief Pipeline stage this binary implements. */
	Kld::ShaderStage stage() const noexcept { return stage_; }
	/** @brief Read-only access to the SPIR-V words. */
	const std::vector<uint32_t>& words() const noexcept { return words_; }
	/** @brief Mutable access to the SPIR-V words (invalidates outstanding descriptors and cached hash). */
	std::vector<uint32_t>& words() noexcept { hashValid_ = false; return words_; }
	/** @brief Cached FNV/mix hash of stage, word count, and SPIR-V words. */
	[[nodiscard]] std::uint64_t contentHash() const noexcept;
	/** @brief True when no SPIR-V words are stored. */
	bool empty() const noexcept { return words_.empty(); }
	/** @brief Size of the blob in bytes. */
	std::size_t byteSize() const noexcept { return words_.size() * sizeof(uint32_t); }

	/** @brief Non-owning Kaldi view over the stored words. */
	Kld::ShaderBinaryDescriptor descriptor() const noexcept;

private:
	Kld::ShaderStage stage_;
	std::vector<uint32_t> words_;
	mutable std::uint64_t cachedHash_ = 0u;
	mutable bool hashValid_ = false;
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
	 * @param instanceStride Byte size of one instance record; `0` when no attribute is
	 *        `Kld::VertexStepMode::Instance`.
	 */
	Pipeline(std::vector<ShaderBinary> shaderBinaries,
			 std::vector<Kld::AttributeDescriptor> attributes,
			 std::size_t stride,
			 std::size_t instanceStride = 0);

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
	void setVertexAttributes(std::vector<Kld::AttributeDescriptor> attributes, std::size_t stride,
							 std::size_t instanceStride = 0);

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
	std::size_t instanceStride_ = 0;
};

}
}

#endif // LTEPIPELINE_HPP
