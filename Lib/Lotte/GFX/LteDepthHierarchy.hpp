#ifndef LTEDEPTHHIERARCHY_HPP
#define LTEDEPTHHIERARCHY_HPP
/**
 * @file LteDepthHierarchy.hpp
 * @brief The GPU two-channel Hi-Z chain and the pass that builds it.
 *
 * Two consumers answer their tile skip from two channels of one chain, the GPU twin of
 * `HierarchicalDepthBuffer`'s pair (`GFX/LteOcclusion.hpp`):
 *
 * - **nearest** (`nearestImageHandle()`): every texel is the minimum depth of its 2x2 footprint.
 *   `ScreenSpaceReflectionPass` skips the tiles a reflected ray passes *in front of*: a ray in
 *   front of the tile's nearest surface at both ends of the crossing cannot hit anything inside.
 * - **farthest** (`farthestImageHandle()`): every texel is the maximum depth of its footprint.
 *   `TransmissionPass` skips the tiles that cannot hide a background *behind* the transmissive
 *   entry plane: a hit needs a depth greater than `entryDepth + hitTolerance`, and no depth in
 *   the tile exceeds its farthest value.
 *
 * Level 0 of both is the depth image and each level above halves its parent, the same layout
 * `HierarchicalDepthBuffer::reset` allocates. The chain lives in two `R32F` images with
 * `mipLevels = levelCount()`: written one level at a time through `BindStorageImage`'s mip slot
 * (`depth_hierarchy.comp`, one dispatch per level writing both channels and an `OpImageBarrier`
 * per image between them), read by the passes through `Load` at the level they need.
 *
 * @section lte_depth_hierarchy_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the chain's level layout | the halving `HierarchicalDepthBuffer::reset` does (`LteOcclusion.hpp`) | a second pyramid shape |
 * | the reduction | `depth_hierarchy.comp` mirrors `HierarchicalDepthBuffer::build` (min into nearest, max into farthest) | a CPU-only chain |
 * | a mip-chained storage image | `ResourceFactory::createImage2D` + `Image::bindStorage`'s mip slot | a second texture wrapper |
 * | pipeline, uniform block, barriers | `ResourceFactory`, `recordImageBarrier` (`LteRenderTarget.hpp`) | a private sync path |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Records the GPU build of the two-channel Hi-Z chain the screen-space passes skip with. */
class MH_LOTTE_API DepthHierarchyPass {
public:
	DepthHierarchyPass();
	~DepthHierarchyPass();
	DepthHierarchyPass(const DepthHierarchyPass&) = delete;
	DepthHierarchyPass& operator=(const DepthHierarchyPass&) = delete;
	DepthHierarchyPass(DepthHierarchyPass&&) noexcept;
	DepthHierarchyPass& operator=(DepthHierarchyPass&&) noexcept;

	/**
	 * @brief Creates the pipeline, the uniform block and both `R32F` chain images.
	 * @param factory Factory that records every create/destroy command.
	 * @param width,height Extent of the depth image the chain is built from; both must be non-zero.
	 * @throws std::invalid_argument When an extent is zero.
	 */
	[[nodiscard]] static DepthHierarchyPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height);

	/** @brief True when the pipeline and both chain images exist. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && hierarchy_.id() != 0 && farthest_.id() != 0;
	}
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
	 * @brief The nearest channel's image handle, for `ScreenSpaceReflectionPass` (and sampling).
	 *
	 * One `R32F` texture with one mip per level: a shader reads a level through
	 * `Load(int3(texel, level))`, which is what `ssr.comp.hlsl` does when a hierarchy is bound.
	 */
	[[nodiscard]] Kld::HandleId nearestImageHandle() const noexcept { return hierarchy_.id(); }
	/**
	 * @brief The farthest channel's image handle, for `TransmissionPass` (and sampling).
	 *
	 * Same layout as `nearestImageHandle()`: one `R32F` texture with one mip per level, the
	 * maximum depth of each footprint - the channel `transmission.comp.hlsl` holds the
	 * refraction march's entry plane against.
	 */
	[[nodiscard]] Kld::HandleId farthestImageHandle() const noexcept { return farthest_.id(); }
	/** @brief Dispatches one @ref record call records (one per level). */
	[[nodiscard]] std::uint32_t dispatchCount() const noexcept { return levelCount_; }

	/**
	 * @brief Builds both channels of the chain from @p sceneDepth.
	 * @param sceneDepth Sampleable opaque scene depth of @ref width by @ref height, `[0, 1]`
	 *        zero-is-near (the channels' polarity; the CPU twin's `ZeroIsNear`).
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * Level 0 copies the depth image into both channels, every level above reduces the previous
	 * one (minimum into nearest, maximum into farthest); an `OpImageBarrier` per image after each
	 * level publishes it to the next dispatch and to the consuming pass, so the caller records
	 * the reflection or transmission resolve next.
	 */
	void record(Kld::HandleId sceneDepth);

private:
	struct Uniforms;
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	/// @brief One uniform buffer per level (created once): a recorded update reads its pointer
	///        at submit time, so a shared block would give every dispatch the last level's values.
	std::vector<Lotte::Buffer> levelUniforms_;
	std::vector<std::shared_ptr<Uniforms>> levelUniformData_;
	Lotte::Image hierarchy_;
	Lotte::Image farthest_;
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;
	std::uint32_t levelCount_ = 0;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEDEPTHHIERARCHY_HPP
