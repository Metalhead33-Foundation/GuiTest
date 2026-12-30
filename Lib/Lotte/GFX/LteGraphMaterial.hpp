#ifndef LTEGRAPHMATERIAL_HPP
#define LTEGRAPHMATERIAL_HPP
/**
 * @file LteGraphMaterial.hpp
 * @brief Runtime bridge between `SpirvAsm` node-graph shaders and Lotte pipelines.
 *
 * Wraps `Spirv::Graph::generate()`, `GeneratedLayout` and `topologyHash` into the
 * types Lotte's rendering passes already consume:
 *
 *  - @ref Lotte::Gfx::GraphBindingStorage owns the tight `Kld::PipelineBindingLayout` synthesized
 *    solely from the descriptor slots reachable from the graph's sink.
 *  - @ref Lotte::Gfx::CompiledGraphMaterial pairs the generated SPIR-V module(s) with Lotte's
 *    `Pipeline`, reflected layouts and canonical vertex descriptor.
 *  - @ref Lotte::Gfx::GraphMaterialCache caches compiled modules by combined `topologyHash`, so
 *    material instances sharing a graph topology (differing only in `UniformParam`
 *    defaults or texture handles) reuse the same SPIR-V binary and backend pipeline.
 *  - @ref Lotte::Gfx::GraphMaterialInstance carries per-material uniform, texture and sampler
 *    overrides plus `Material::RenderState` and frame time for `DeferredPass`.
 *
 * @note Public headers carry no `spv::` types (`docs/graphics/SPIRV_ASM.md` §6.1).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <SpirvAsm/Graph/CodeGen.hpp>
#include <SpirvAsm/Graph/Graph.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief Owning storage for a `Kld::PipelineBindingLayout` synthesized from graph reflection.
 *
 * Copy and move operations repoint the embedded raw-pointer spans into this object's
 * own vectors so a copied or moved storage never leaves dangling pointers.
 */
struct MH_LOTTE_API GraphBindingStorage {
	std::vector<Kld::SampledTextureBindingLayout> sampledTextures; ///< Live image bindings.
	std::vector<Kld::SamplerBindingLayout> samplers;               ///< Live sampler bindings.
	std::vector<Kld::UniformBufferBindingLayout> uniformBuffers;   ///< Live uniform blocks.
	std::vector<Kld::StorageBufferBindingLayout> storageBuffers;   ///< Live read-only SSBO bindings.
	Kld::PipelineBindingLayout binding {};                         ///< View over the vectors above.

	GraphBindingStorage() = default;
	GraphBindingStorage(const GraphBindingStorage& other);
	GraphBindingStorage& operator=(const GraphBindingStorage& other);
	GraphBindingStorage(GraphBindingStorage&& other) noexcept;
	GraphBindingStorage& operator=(GraphBindingStorage&& other) noexcept;

	/** @brief Rebuilds @ref binding pointers from the current vector buffers. */
	void rebuildPointers() noexcept;
	/** @brief Returns a pointer to the owned @ref binding layout. */
	[[nodiscard]] const Kld::PipelineBindingLayout* layout() const noexcept { return &binding; }
};

/**
 * @brief Synthesizes a tight `Kld::PipelineBindingLayout` from reflected graph layouts.
 *
 * Merges `Kld::ShaderStage` flags when vertex and fragment share a slot. When
 * @p vertexLayout is null and @p pairWithLambertVert is true, Lotte's standard vertex
 * `b0` (`FrameUniforms`) and `b4` (`ObjectUniforms`) bindings are added automatically.
 *
 * @param fragmentLayout Reflected layout of the generated fragment module.
 * @param vertexLayout Optional reflected layout of a generated vertex module.
 * @param pairWithLambertVert Whether to add `lambert.vert`'s `b0`/`b4` UBOs when @p vertexLayout is null.
 * @param instanced Whether to also declare `lambert_instanced.vert`'s SSBO slot 1.
 * @return Owning binding layout containing only the bindings actually used.
 */
[[nodiscard]] MH_LOTTE_API GraphBindingStorage buildGraphBindingLayout(
	const Spirv::Graph::GeneratedLayout& fragmentLayout,
	const Spirv::Graph::GeneratedLayout* vertexLayout = nullptr,
	bool pairWithLambertVert = true,
	bool instanced = false);

/** @brief Compiled node-graph shader pair, reflected layouts and owning binding table. */
struct CompiledGraphMaterial {
	std::uint64_t topologyHash = 0; ///< Combined FNV-1a cache key (ignores `UniformParam` defaults).
	Spirv::Graph::GeneratedLayout fragmentLayout; ///< Fragment module reflection.
	std::optional<Spirv::Graph::GeneratedLayout> vertexLayout; ///< Vertex reflection when generated.
	Pipeline pipeline;            ///< Owning vertex + fragment SPIR-V and canonical vertex input.
	GraphBindingStorage bindings; ///< Tight owning descriptor layout derived from reflection.
	std::string diagnostic;       ///< Error description when @ref ok() is false.

	/** @brief True when compilation succeeded and @ref pipeline carries SPIR-V modules. */
	[[nodiscard]] bool ok() const noexcept
	{
		return diagnostic.empty() && !pipeline.shaderBinaries().empty();
	}
};

/**
 * @brief Caches compiled node-graph materials by combined `topologyHash`.
 *
 * Uses Lotte's non-colliding descriptor slot defaults:
 *
 * | Set | Binding | Contents |
 * |---|---|---|
 * | 0 | `firstTextureSlot + i` | Live `Texture2D` images |
 * | 1 | `firstTextureSlot + i` | Live paired `Sampler` states |
 * | 2 | 0 | `FrameUniforms` (`lambert.vert` / `VertexTransform`) |
 * | 2 | 1 | Fragment `GraphMaterialUniforms` (`UniformParam`) |
 * | 2 | 2 | `GraphFrameUniforms` (`Time`) |
 * | 2 | 3 | Vertex `GraphMaterialUniforms` (`UniformParam`) |
 * | 2 | 4 | `ObjectUniforms` (`lambert.vert` / `VertexTransform`) |
 */
class MH_LOTTE_API GraphMaterialCache {
public:
	GraphMaterialCache() = default;
	GraphMaterialCache(const GraphMaterialCache&) = delete;
	GraphMaterialCache& operator=(const GraphMaterialCache&) = delete;

	/**
	 * @brief Compiles (or retrieves from cache) a graph material.
	 * @param fragmentGraph Fragment shader node graph (`Output` or `SurfaceOutput` sink).
	 * @param vertexGraph Optional vertex shader node graph (`VertexOutput` sink).
	 *        When null, pairs the fragment module with embedded `"lambert.vert"`.
	 * @param fragmentOptions Optional codegen override for the fragment stage.
	 * @param vertexOptions Optional codegen override for the vertex stage.
	 * @param instanced When true and @p vertexGraph is null, pairs with `"lambert_instanced.vert"`
	 *        and declares vertex SSBO slot 1.
	 * @return Shared compiled material; failed results carry `diagnostic` and are not cached.
	 */
	[[nodiscard]] std::shared_ptr<const CompiledGraphMaterial> compile(
		const Spirv::Graph::Graph& fragmentGraph,
		const Spirv::Graph::Graph* vertexGraph = nullptr,
		const Spirv::Graph::CodeGenOptions* fragmentOptions = nullptr,
		const Spirv::Graph::CodeGenOptions* vertexOptions = nullptr,
		bool instanced = false);

	/**
	 * @brief Acquires a state-baked backend pipeline handle for @p compiled.
	 * @param factory Factory creating the backend pipeline on a miss.
	 * @param pipelineCache Material pipeline cache receiving the tight binding layout.
	 * @param compiled Valid compiled graph material.
	 * @param state Fixed-function render state to bake into the pipeline.
	 * @param frontFace Winding the backend treats as front-facing.
	 * @param debugName Debug label recorded on creation.
	 * @return Backend pipeline handle id.
	 */
	[[nodiscard]] Kld::HandleId acquirePipeline(
		ResourceFactory& factory,
		MaterialPipelineCache& pipelineCache,
		const CompiledGraphMaterial& compiled,
		const Material::RenderState& state,
		Kld::FrontFace frontFace,
		const char* debugName = "LotteGraphMaterial") const;

	/** @brief Number of distinct compiled topologies currently cached. */
	[[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
	/** @brief Total number of cache misses that invoked `Spirv::Graph::generate()`. */
	[[nodiscard]] std::size_t compileCount() const noexcept { return compileCount_; }
	/** @brief Drops all cached compiled modules. */
	void clear() noexcept { entries_.clear(); }

private:
	std::unordered_map<std::uint64_t, std::shared_ptr<const CompiledGraphMaterial>> entries_;
	std::size_t compileCount_ = 0;
};

/**
 * @brief One drawable material instance backed by a @ref CompiledGraphMaterial.
 *
 * Multiple instances may share one `compiled` pointer while overriding logical
 * `UniformParam` values, texture handles, sampler handles, render state and time.
 */
struct GraphMaterialInstance {
	std::shared_ptr<const CompiledGraphMaterial> compiled; ///< Shared compiled shader pair.
	std::unordered_map<std::uint32_t, glm::fvec4> uniformOverrides; ///< Overrides keyed by `paramIndex`.
	std::unordered_map<std::uint32_t, Kld::HandleId> textureOverrides; ///< Image handles keyed by `paramIndex`.
	std::unordered_map<std::uint32_t, Kld::HandleId> samplerOverrides; ///< Sampler handles keyed by `paramIndex`.
	/** @brief Read-only SSBO override `(bufferHandle, byteSize)` keyed by logical `paramIndex`. */
	std::unordered_map<std::uint32_t, std::pair<Kld::HandleId, std::uint32_t>> storageBufferOverrides;
	Material::RenderState renderState {}; ///< Fixed-function state baked into the pipeline.
	float timeSeconds = 0.0f; ///< Frame time uploaded when `Time` is reachable.

	/**
	 * @brief Packs fragment `GraphMaterialUniforms` slots, applying @ref uniformOverrides over defaults.
	 * @return One `glm::fvec4` per live reflected uniform slot in offset order.
	 */
	[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec4> packMaterialUniforms() const;

	/**
	 * @brief Resolves the image handle for logical @p paramIndex, falling back when absent or zero.
	 */
	[[nodiscard]] MH_LOTTE_API Kld::HandleId textureFor(
		std::uint32_t paramIndex, Kld::HandleId fallback) const noexcept;

	/**
	 * @brief Resolves the sampler handle for logical @p paramIndex, falling back when absent or zero.
	 */
	[[nodiscard]] MH_LOTTE_API Kld::HandleId samplerFor(
		std::uint32_t paramIndex, Kld::HandleId fallback) const noexcept;

	/**
	 * @brief Resolves the read-only SSBO `(handle, byteSize)` for logical @p paramIndex.
	 */
	[[nodiscard]] MH_LOTTE_API std::pair<Kld::HandleId, std::uint32_t> storageBufferFor(
		std::uint32_t paramIndex, Kld::HandleId fallbackHandle,
		std::uint32_t fallbackBytes) const noexcept;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEGRAPHMATERIAL_HPP
