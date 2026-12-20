#ifndef LTEDEPTHHIERARCHY_HPP
#define LTEDEPTHHIERARCHY_HPP
/**
 * @file LteDepthHierarchy.hpp
 * @brief The GPU nearest-depth Hi-Z chain and the pass that builds it.
 *
 * `ScreenSpaceReflectionPass` skips the tiles a reflected ray passes in front of with a mip chain
 * whose every texel is the **nearest** depth of its 2x2 footprint - the GPU twin of
 * `HierarchicalDepthBuffer::nearestDepth` (`GFX/LteOcclusion.hpp`), whose farthest channel serves
 * the box occlusion test instead. Level 0 is the depth image and each level above halves its
 * parent, the same layout `HierarchicalDepthBuffer::reset` allocates.
 *
 * The chain lives in one `R32F` image with `mipLevels = levelCount()`: written one level at a
 * time through `BindStorageImage`'s mip slot (`depth_hierarchy.comp`, one dispatch per level and
 * an `OpImageBarrier` between them), read by the reflection pass through `Load` at the level it
 * needs.
 *
 * @section lte_depth_hierarchy_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the chain's level layout | the halving `HierarchicalDepthBuffer::reset` does (`LteOcclusion.hpp`) | a second pyramid shape |
 * | the reduction | `depth_hierarchy.comp` mirrors `HierarchicalDepthBuffer::build` | a CPU-only chain |
 * | a mip-chained storage image | `ResourceFactory::createImage2D` + `Image::bindStorage`'s mip slot | a second texture wrapper |
 * | pipeline, uniform block, barriers | `ResourceFactory`, `recordImageBarrier` (`LteRenderTarget.hpp`) | a private sync path |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace Lotte {
namespace Gfx {

/** @brief Records the GPU build of the nearest-depth Hi-Z chain the reflection pass skips with. */
class MH_LOTTE_API DepthHierarchyPass {
public:
	DepthHierarchyPass();
	~DepthHierarchyPass();
	DepthHierarchyPass(const DepthHierarchyPass&) = delete;
	DepthHierarchyPass& operator=(const DepthHierarchyPass&) = delete;
	DepthHierarchyPass(DepthHierarchyPass&&) noexcept;
	DepthHierarchyPass& operator=(DepthHierarchyPass&&) noexcept;

	/**
	 * @brief Creates the pipeline, the uniform block and the `R32F` chain image.
	 * @param factory Factory that records every create/destroy command.
	 * @param width,height Extent of the depth image the chain is built from; both must be non-zero.
	 * @throws std::invalid_argument When an extent is zero.
	 */
	[[nodiscard]] static DepthHierarchyPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height);

	/** @brief True when the pipeline and the chain image exist. */
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && hierarchy_.id() != 0; }
	/** @brief Base width in texels (the depth image's extent). */
	[[nodiscard]] std::uint16_t width() const noexcept { return width_; }
	/** @brief Base height in texels. */
	[[nodiscard]] std::uint16_t height() const noexcept { return height_; }
	/** @brief Number of levels, level 0 included. */
	[[nodiscard]] std::uint32_t levelCount() const noexcept { return levelCount_; }
	/** @brief Width of one level in texels: the halving `HierarchicalDepthBuffer::reset` uses. */
	[[nodiscard]] std::uint16_t levelWidth(std::uint32_t level) const noexcept;
	/** @brief Height of one level in texels. */
	[[nodiscard]] std::uint16_t levelHeight(std::uint32_t level) const noexcept;
	/**
	 * @brief The chain's image handle, for `BindTexture` (sampled) and the reflection pass.
	 *
	 * One `R32F` texture with one mip per level: a shader reads a level through
	 * `Load(int3(texel, level))`, which is what `ssr.comp.hlsl` does when a hierarchy is bound.
	 */
	[[nodiscard]] Kld::HandleId imageHandle() const noexcept { return hierarchy_.id(); }
	/** @brief Dispatches one @ref record call records (one per level). */
	[[nodiscard]] std::uint32_t dispatchCount() const noexcept { return levelCount_; }

	/**
	 * @brief Builds the whole chain from @p sceneDepth.
	 * @param sceneDepth Sampleable opaque scene depth of @ref width by @ref height, `[0, 1]`
	 *        zero-is-near (the nearest channel's polarity; the CPU twin's `ZeroIsNear`).
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * Level 0 copies the depth image, every level above reduces the previous one; an
	 * `OpImageBarrier` after each level publishes it to the next dispatch and to the final
	 * consumer (the reflection pass), so the caller records the reflection resolve next.
	 */
	void record(Kld::HandleId sceneDepth);

private:
	struct Uniforms;
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	Lotte::Image hierarchy_;
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;
	std::uint32_t levelCount_ = 0;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEDEPTHHIERARCHY_HPP
