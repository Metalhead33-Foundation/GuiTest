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
