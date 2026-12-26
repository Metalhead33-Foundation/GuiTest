#ifndef LTEPIPELINECACHE_HPP
#define LTEPIPELINECACHE_HPP
/**
 * @file LtePipelineCache.hpp
 * @brief Reusable graphics-pipeline cache keyed by shader/layout content.
 *
 * Kaldi creates a graphics pipeline from SPIR-V, vertex input and binding layout;
 * rasterizer, depth-stencil and blend state are recorded dynamically. A material
 * therefore shares a backend pipeline whenever its shader and layout agree, and
 * the per-draw state is handled by `RenderStateCache` below.
 *
 * @section ltepipelinecache_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the fixed-function state a material wants | `Material::RenderState`, `pipelineStateFor` | a second state enum |
 * | Kaldi's dynamic state operations | `Kld::OpSetBlendState`/`OpSetDepthStencilState`/`OpSetRasterizerState`, `Kld::GraphicsPipelineState` | a portable state struct of our own |
 * | the backend pipeline object | `GraphicsPipelineCache` (`PipelineKey`, `pipelineKeyFor`) | a second pipeline table |
 * | the pipeline's creation record | `ResourceFactory::createPipeline` (`OpCreatePipeline::state`) | a separate create path |
 *
 * The same `Material::RenderState` drives both halves: `RenderStateCache` records it as dynamic
 * operations, `MaterialPipelineCache` bakes the identical values into the pipeline object
 * (`OpCreatePipeline::state`, additive on the HAL and carrying no version tag). A stream that bakes
 * the state gets it from the bind - it must not also assume the dynamic state is current, so the
 * two caches are alternatives for a draw, not a cascade.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Content-derived key for one backend graphics pipeline. */
struct PipelineKey {
	std::uint64_t shaderHash = 0;
	std::uint64_t vertexHash = 0;
	std::uint64_t bindingHash = 0;
	std::uint32_t patchControlPoints = 0;
	bool skinned = false;

	bool operator==(const PipelineKey&) const = default;
};

struct PipelineKeyHash {
	std::size_t operator()(const PipelineKey& key) const noexcept;
};

/** @brief Builds the key for @p pipeline and an optional resource-binding layout. */
[[nodiscard]] MH_LOTTE_API PipelineKey pipelineKeyFor(
		const Pipeline& pipeline, const Kld::PipelineBindingLayout* binding = nullptr,
		std::uint32_t patchControlPoints = 0, bool skinned = false);

/**
 * @brief Owns backend graphics pipelines and reuses equal keys.
 *
 * Entries stay alive until @ref clear or cache destruction; acquire returns the
 * stable `Kld::HandleId` the pass binds. The factory is used only on a cache miss.
 */
class MH_LOTTE_API GraphicsPipelineCache {
public:
	GraphicsPipelineCache() = default;
	GraphicsPipelineCache(const GraphicsPipelineCache&) = delete;
	GraphicsPipelineCache& operator=(const GraphicsPipelineCache&) = delete;

	/** @brief Returns the cached or newly created pipeline handle for @p pipeline. */
	[[nodiscard]] Kld::HandleId acquire(ResourceFactory& factory, const char* name,
					    const Pipeline& pipeline,
					    const Kld::PipelineBindingLayout* binding = nullptr,
					    std::uint32_t patchControlPoints = 0,
					    bool skinned = false);
	/** @brief Number of distinct cached pipelines. */
	[[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
	/** @brief Drops every cached handle, destroying them through their RAII owners. */
	void clear() noexcept { entries_.clear(); }

private:
	struct Entry;
	std::unordered_map<PipelineKey, std::shared_ptr<Entry>, PipelineKeyHash> entries_;
};

/** @brief Convenience alias matching the short name used in design notes. */
using PipelineCache = GraphicsPipelineCache;

/** @brief Converts a material state to Kaldi's dynamic state operations. */
MH_LOTTE_API void applyMaterialState(CommandBuffer& commands,
				    const Material::RenderState& state,
				    Kld::FrontFace frontFace);

/**
 * @brief The fixed-function state a material state means, in Kaldi's own blocks.
 * @param state Material render state (`Material::RenderState`).
 * @param frontFace Winding the backend calls front-facing (`ClipSpaceConventions::frontFace`).
 * @return The three blocks `OpSet*State` record, in the shape `OpCreatePipeline::state` bakes.
 *
 * This is the one mapping from `Material::RenderState` to HAL state: `applyMaterialState`
 * records the result as three dynamic operations and `MaterialPipelineCache` bakes the same three
 * blocks into a pipeline - so a draw either records the ops or binds a pipeline, and both carry
 * exactly the same values.
 */
[[nodiscard]] MH_LOTTE_API Kld::GraphicsPipelineState pipelineStateFor(
		const Material::RenderState& state, Kld::FrontFace frontFace);

/**
 * @brief Hash of one fixed pipeline state, the state half of a @ref MaterialPipelineKey.
 * @param state The baked state; every field the backends read is folded in.
 * @return A content hash that is stable for equal states and changes when any mapped field does.
 */
[[nodiscard]] MH_LOTTE_API std::uint64_t pipelineStateHash(
		const Kld::GraphicsPipelineState& state) noexcept;

/** @brief Content key for one state-baked material pipeline. */
struct MaterialPipelineKey {
	PipelineKey pipeline;         ///< Shader, vertex layout and binding content (@ref pipelineKeyFor).
	std::uint64_t stateHash = 0;  ///< @ref pipelineStateHash of the baked state.

	bool operator==(const MaterialPipelineKey&) const = default;
};

/** @brief Hash functor for @ref MaterialPipelineKey. */
struct MaterialPipelineKeyHash {
	std::size_t operator()(const MaterialPipelineKey& key) const noexcept;
};

/**
 * @brief Reusable material-to-pipeline cache: backend pipelines with their state baked in.
 *
 * `GraphicsPipelineCache` shares one pipeline between every material whose shader and layout
 * agree and leaves the state to `RenderStateCache`'s dynamic ops. This cache keys on the state
 * too and creates the pipeline with it (`OpCreatePipeline::state`), so a draw binds a pipeline
 * whose blend, depth-stencil and rasterizer state were part of its creation. That is what a
 * backend wants that specialises a pipeline object per state - a Vulkan variant, a Direct3D 12
 * PSO, a Direct3D 11 state object set - and it is the reusable piece the forward pass was
 * missing.
 *
 * Entries stay alive until @ref clear or cache destruction; @ref acquire returns the stable
 * `Kld::HandleId` a pass binds. The factory is used only on a miss, and the entry is retained by
 * the factory so a cache cleared before submission cannot leave the create command's pointers
 * dangling.
 */
class MH_LOTTE_API MaterialPipelineCache {
public:
	MaterialPipelineCache() = default;
	MaterialPipelineCache(const MaterialPipelineCache&) = delete;
	MaterialPipelineCache& operator=(const MaterialPipelineCache&) = delete;

	/**
	 * @brief Returns the cached or newly created pipeline for @p pipeline at @p state.
	 * @param factory Factory that records the create command on a miss.
	 * @param name Debug name; copied into the entry.
	 * @param pipeline Shader modules and vertex layout.
	 * @param state Material render state to bake in (@ref pipelineStateFor).
	 * @param frontFace Winding the backend calls front-facing.
	 * @param binding Optional resource-binding layout.
	 * @param patchControlPoints Tessellation patch size, or zero.
	 * @param skinned Whether the pipeline's shaders are the skinned pair.
	 * @return The backend pipeline handle; the same value for equal content and state.
	 */
	[[nodiscard]] Kld::HandleId acquire(ResourceFactory& factory, const char* name,
					    const Pipeline& pipeline,
					    const Material::RenderState& state, Kld::FrontFace frontFace,
					    const Kld::PipelineBindingLayout* binding = nullptr,
					    std::uint32_t patchControlPoints = 0,
					    bool skinned = false);
	/** @brief Returns the cached or newly created pipeline for a precomputed @p fixed state. */
	[[nodiscard]] Kld::HandleId acquireFixed(ResourceFactory& factory, const char* name,
						 const Pipeline& pipeline,
						 const Kld::GraphicsPipelineState& fixed,
						 const Kld::PipelineBindingLayout* binding = nullptr,
						 std::uint32_t patchControlPoints = 0,
						 bool skinned = false);
	/**
	 * @brief Returns the cached or newly created pipeline for a precomputed @p pipelineKey and @p fixed state.
	 *
	 * Avoids calling @ref pipelineKeyFor when the caller already computed the shader/layout/binding key.
	 */
	[[nodiscard]] Kld::HandleId acquireFixedWithKey(ResourceFactory& factory, const char* name,
							const Pipeline& pipeline,
							const PipelineKey& pipelineKey,
							const Kld::GraphicsPipelineState& fixed,
							const Kld::PipelineBindingLayout* binding = nullptr);
	/** @brief Number of distinct cached pipelines. */
	[[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
	/** @brief Drops every cached handle, destroying them through their RAII owners. */
	void clear() noexcept { entries_.clear(); }

private:
	struct Entry;
	std::unordered_map<MaterialPipelineKey, std::shared_ptr<Entry>, MaterialPipelineKeyHash>
		entries_;
};

/**
 * @brief Coalesces repeated material fixed-function state inside one frame.
 *
 * Rasterizer, depth-stencil and blend state are separate Kaldi operations, so a
 * material-to-pipeline cache never needs to key on them. This cache records only
 * the operations whose state differs from the previous draw.
 */
class MH_LOTTE_API RenderStateCache {
public:
	RenderStateCache() = default;
	/** @brief Forgets the previous state (call at frame or pass boundaries). */
	void reset() noexcept { known_ = false; }
	/** @brief Records state changes needed to make @p state current. */
	void record(CommandBuffer& commands, const Material::RenderState& state,
		    Kld::FrontFace frontFace);
	/** @brief True once at least one state was recorded. */
	[[nodiscard]] bool hasState() const noexcept { return known_; }

private:
	bool known_ = false;
	Material::RenderState last_;
	Kld::FrontFace lastFrontFace_ = Kld::FrontFace::CounterClockwise;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEPIPELINECACHE_HPP
