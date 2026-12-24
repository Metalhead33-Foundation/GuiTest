#ifndef LTEATLASALLOCATOR_HPP
#define LTEATLASALLOCATOR_HPP
/**
 * @file LteAtlasAllocator.hpp
 * @brief Runtime allocation inside a texture atlas: the dynamic policies, plus the uv, mip and
 *        power-of-two rules an atlas consumer has to follow.
 *
 * `LteRectPacking.hpp` answers the offline question - where do these rectangles go on a sheet
 * that is produced once. A renderer's texture cache has the other question: items arrive and
 * leave every frame, so the layout has to be maintained rather than computed. This header owns
 * that side as `AtlasAllocator`, with the five policies a production browser's texture cache
 * evaluated:
 *
 * - **Guillotine** - a disjoint free-rectangle list with a merge pass. The best packing of the
 *   five, the slowest to defragment, because the merge is quadratic in the free list.
 * - **GuillotineTree** - the same geometry, but the split history is kept as a binary tree, so
 *   freeing merges two sibling free leaves in constant time instead of scanning every pair.
 * - **Slab** - the atlas is cut into square regions of one edge length, and each region is a
 *   grid of equal slabs. Allocation is O(1) and wastes a lot; the slab list carries the
 *   rectangular shapes (8x16, 16x32) that glyphs actually want.
 * - **BucketedShelf** - shelves of bump-allocated buckets. A bucket is freed as a whole, which
 *   keeps allocation and deallocation very cheap and holds space longer.
 * - **SimpleShelf** - one vertical 1D allocator over shelves and one horizontal 1D allocator per
 *   shelf, with every item freed eagerly and empty shelves merged anywhere in the atlas. The
 *   default, and the one the browser shipped: it is the middle point of packing quality,
 *   fragmentation and speed.
 *
 * The `columns`, `verticalShelves`, `alignX`/`alignY` and `powerOfTwoGrid` settings are the
 * knobs the same cache exposed: a fixed column count reduces vertical fragmentation at the
 * cost of a ragged shelf end; vertical shelves suit workloads that vary more in width than in
 * height; alignment rounds an allocation up so positions keep a grid; `powerOfTwoGrid` applies
 * the power-of-two rule below per allocation.
 *
 * @section atlasallocator_pow2 The power-of-two rule
 *
 * A sub-texture of a power-of-two size @p w must not cross a `w` power-of-two line in the
 * atlas, or a box filter generating the atlas' own mip chain averages texels of two unrelated
 * sub-textures together. `atlasPowerOfTwoAlignment()` returns the alignment that satisfies the
 * rule, `atlasCrossesPowerOfTwoLines()` tests a placement against it, and
 * `AtlasAllocatorSettings::powerOfTwoGrid` makes the allocator apply it automatically.
 *
 * @section atlasallocator_uv Coordinates and the half-texel inset
 *
 * `atlasUvRect()` turns a pixel rectangle into the normalised uv rectangle a quad samples, and
 * `atlasRemapUv()` maps a sub-texture's own `[0, 1]` coordinates into the atlas. Texture
 * coordinates of exactly 0 and 1 address the *edge* of the first and last texel, so a quad
 * spanning `[0, 1]` reads one texel outside the sub-texture; `insetHalfTexel` rescales the
 * range to `[0.5/w, 1 - 0.5/w]`, which is the only range that samples every texel once and
 * nothing else.
 *
 * @section atlasallocator_mips Mip chains
 *
 * Sub-textures carry their own mip chains, copied level by level into the atlas' levels - the
 * atlas never generates them by averaging, so no level is polluted by a neighbour. The largest
 * sub-texture decides how many levels the atlas needs; the bottommost 1x1 level of a
 * sub-texture is a single texel and is left out, exactly as the hardware vendor's white paper
 * counts it. `atlasMipLevels()` returns that count.
 *
 * @section atlasallocator_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the selection and split vocabulary | `RectPackHeuristic`, `RectPackSplitRule` (`LteRectPacking.hpp`) | a second scoring vocabulary |
 * | an integer rectangle on the sheet | `AtlasAllocation` | a second rect type |
 * | normalised texture coordinates | `glm::fvec4` / `glm::fvec2` | a second uv type |
 *
 * The whitespace list and the guillotine split rule are the same ones the offline packer uses;
 * the runtime allocator only adds the free operation a static packer cannot have
 * (`docs/REUSE.md` §1).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Procedural/LteRectPacking.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief Which dynamic allocation policy an atlas uses at run time. */
enum class AtlasAllocatorPolicy : std::uint8_t {
	Guillotine,     /**< Free-rectangle list with a quadratic merge pass. */
	GuillotineTree, /**< Guillotine whose split history is a tree, so merging is constant time. */
	Slab,           /**< Fixed slabs inside square regions. */
	BucketedShelf,  /**< Shelves of bump-allocated buckets; a bucket frees as a whole. */
	SimpleShelf,    /**< Shelves with per-item deallocation and merging anywhere in the atlas. */
	Count           /**< Number of policies; not a valid policy. */
};

/// @brief Number of @ref AtlasAllocatorPolicy values that name a policy.
inline constexpr std::size_t AtlasAllocatorPolicyCount = static_cast<std::size_t>(AtlasAllocatorPolicy::Count);

/**
 * @brief Stable name of an allocator policy.
 * @param policy Policy to name (`"guillotine"`, `"guillotine_tree"`, `"slab"`, `"bucketed_shelf"`,
 *        `"simple_shelf"`).
 * @return The identifier; never null, an empty string for an invalid value.
 */
MH_LOTTE_API const char* atlasAllocatorPolicyName(AtlasAllocatorPolicy policy) noexcept;

/**
 * @brief Resolves an allocator policy from its stable name.
 * @param name Identifier as returned by @ref atlasAllocatorPolicyName.
 * @param policy Receives the policy on success; untouched otherwise.
 * @return True when @p name named a policy.
 */
MH_LOTTE_API bool parseAtlasAllocatorPolicy(std::string_view name, AtlasAllocatorPolicy& policy) noexcept;

/**
 * @brief The default slab sizes of the slab policy.
 * @return Power-of-two squares from 1x1 up to 512x512 plus the 8x16 and 16x32 slabs a glyph
 *         cache wants, smallest first.
 */
MH_LOTTE_API std::vector<glm::uvec2> defaultAtlasSlabs();

/** @brief A live allocation in the atlas, in pixels. */
struct AtlasAllocation {
	/** @brief Handle to free it with; zero means "not allocated". */
	std::uint32_t id = 0;
	/** @brief Left edge of the requested rectangle. */
	std::uint32_t x = 0;
	/** @brief Top edge of the requested rectangle. */
	std::uint32_t y = 0;
	/** @brief Requested width, padding and alignment excluded. */
	std::uint32_t width = 0;
	/** @brief Requested height, padding and alignment excluded. */
	std::uint32_t height = 0;

	/** @brief True when @ref id names a live allocation. */
	bool isValid() const noexcept { return id != 0; }
};

/** @brief Everything an atlas allocator needs to know. */
struct AtlasAllocatorSettings {
	/** @brief Dynamic policy. */
	AtlasAllocatorPolicy policy = AtlasAllocatorPolicy::SimpleShelf;
	/** @brief Atlas edge length in pixels, horizontal. */
	std::uint32_t width = 1024;
	/** @brief Atlas edge length in pixels, vertical. */
	std::uint32_t height = 1024;
	/** @brief Padding kept after every allocation, in pixels. */
	std::uint32_t padding = 0;
	/** @brief Horizontal alignment positions are rounded up to; 1 disables it. */
	std::uint32_t alignX = 1;
	/** @brief Vertical alignment positions are rounded up to; 1 disables it. */
	std::uint32_t alignY = 1;
	/** @brief Apply the power-of-two rule per allocation instead of the fixed alignment. */
	bool powerOfTwoGrid = false;
	/** @brief Shelf policies: fixed column count; 1 keeps one full-width column. */
	std::uint32_t columns = 1;
	/** @brief Shelf policies: stack shelves left-to-right instead of bottom-up. */
	bool verticalShelves = false;
	/** @brief Slab policy: edge length of a square region in pixels. */
	std::uint32_t regionSize = 512;
	/** @brief Slab policy: slab shapes; empty uses @ref defaultAtlasSlabs. */
	std::vector<glm::uvec2> slabs;
	/** @brief Bucketed shelf: bucket width in pixels; zero divides the atlas by @ref columns. */
	std::uint32_t bucketWidth = 0;
	/** @brief Simple shelf: open a new shelf instead of reusing one that wastes more than this;
	 *         zero never refuses a shelf. */
	std::uint32_t maxShelfWaste = 0;
	/** @brief Guillotine policies: selection rule. */
	RectPackHeuristic guillotineHeuristic = RectPackHeuristic::BestAreaFit;
	/** @brief Guillotine policies: split rule. */
	RectPackSplitRule guillotineSplit = RectPackSplitRule::ShorterLeftoverAxis;
};

/**
 * @brief A texture atlas whose sub-rectangles are allocated and freed at run time.
 *
 * The allocator owns its bookkeeping, not the pixels: it hands out rectangles and takes them
 * back. Every policy keeps its own state behind a pimpl, so the header does not leak the
 * slab bitmaps, shelf lists or split trees into callers. A failed allocation returns an invalid
 * @ref AtlasAllocation rather than throwing; the caller decides between growing the atlas,
 * evicting, or opening a second one.
 */
class MH_LOTTE_API AtlasAllocator {
public:
	/// @brief Builds an allocator with the default settings (a 1024x1024 simple-shelf atlas).
	AtlasAllocator();
	/**
	 * @brief Builds an allocator with the given settings.
	 * @param settings Policy, atlas size, padding, alignment and policy-specific knobs.
	 */
	explicit AtlasAllocator(const AtlasAllocatorSettings& settings);
	/// @brief Releases the policy state.
	~AtlasAllocator();
	/// @brief Moves the allocator's state into a new object.
	AtlasAllocator(AtlasAllocator&&) noexcept;
	/// @brief Moves the allocator's state into an existing object.
	AtlasAllocator& operator=(AtlasAllocator&&) noexcept;
	AtlasAllocator(const AtlasAllocator&) = delete;
	AtlasAllocator& operator=(const AtlasAllocator&) = delete;

	/// @brief The settings this allocator was built with.
	const AtlasAllocatorSettings& settings() const noexcept;

	/**
	 * @brief Reserves a rectangle of @p width by @p height pixels.
	 * @param width Requested width; zero never allocates.
	 * @param height Requested height; zero never allocates.
	 * @return The allocation, or an invalid one when the atlas has no space left.
	 *
	 * The returned rectangle is the requested size at the allocated origin. Padding, alignment
	 * and the slab rounding happen around it: the caller may only write inside the returned
	 * rectangle, and the allocator keeps the rest for itself.
	 */
	AtlasAllocation allocate(std::uint32_t width, std::uint32_t height);

	/**
	 * @brief Returns an allocation to the atlas.
	 * @param id Handle from @ref AtlasAllocation::id.
	 * @return True when @p id named a live allocation; false for an unknown or already freed one.
	 */
	bool deallocate(std::uint32_t id) noexcept;

	/// @brief Frees every allocation and returns the atlas to its empty state.
	void reset();

	/// @brief Number of live allocations.
	std::uint32_t allocationCount() const noexcept;

	/// @brief Sum of the requested areas of the live allocations, in pixels.
	std::uint64_t allocatedArea() const noexcept;

	/// @brief The live allocations, in id order; useful for generating a debug view or a test.
	std::vector<AtlasAllocation> liveAllocations() const;

private:
	/// @brief Policy state; defined in the implementation file.
	struct Impl;
	/// @brief Owned policy state.
	std::unique_ptr<Impl> impl_;
};

/**
 * @brief Normalised uv rectangle of an allocation inside an atlas.
 * @param region Allocation to map.
 * @param atlasWidth Atlas width in pixels.
 * @param atlasHeight Atlas height in pixels.
 * @param insetHalfTexel Rescale each axis to `[0.5/size, 1 - 0.5/size]` so the quad samples
 *        texel centres and never a neighbouring sub-texture.
 * @return `(u0, v0, u1, v1)`; all zero when the atlas has no area.
 */
MH_LOTTE_API glm::fvec4 atlasUvRect(const AtlasAllocation& region, std::uint32_t atlasWidth,
									std::uint32_t atlasHeight, bool insetHalfTexel = false);

/**
 * @brief Maps a sub-texture's own uv coordinates into the atlas.
 * @param subUv Coordinates in the sub-texture's `[0, 1]` square.
 * @param region Allocation the sub-texture lives in.
 * @param atlasWidth Atlas width in pixels.
 * @param atlasHeight Atlas height in pixels.
 * @param insetHalfTexel Sample texel centres instead of edges.
 * @return The atlas uv; clamped to the region when @p insetHalfTexel is set.
 */
MH_LOTTE_API glm::fvec2 atlasRemapUv(glm::fvec2 subUv, const AtlasAllocation& region, std::uint32_t atlasWidth,
									 std::uint32_t atlasHeight, bool insetHalfTexel = false);

/**
 * @brief Number of mip levels an atlas needs for its largest sub-texture.
 * @param atlasWidth Atlas width in pixels.
 * @param atlasHeight Atlas height in pixels.
 * @param largestSubTexture Longest edge of the largest sub-texture in pixels.
 * @return The chain depth, capped by the atlas' own chain, with the bottom 1x1 level dropped:
 *         a 1024x1024 atlas holding 256x256 sub-textures needs 8 levels.
 */
MH_LOTTE_API std::uint32_t atlasMipLevels(std::uint32_t atlasWidth, std::uint32_t atlasHeight,
										  std::uint32_t largestSubTexture);

/**
 * @brief The origin alignment the power-of-two rule asks for.
 * @param width Sub-texture width in pixels.
 * @param height Sub-texture height in pixels.
 * @return For a power-of-two extent, that extent; 1 on an axis whose extent is not one.
 *
 * A sub-texture of a power-of-two size @p w must not cross a `w` power-of-two line, so its
 * origin has to be a multiple of @p w on that axis.
 */
MH_LOTTE_API glm::uvec2 atlasPowerOfTwoAlignment(std::uint32_t width, std::uint32_t height);

/**
 * @brief Tests a pixel rectangle against the power-of-two rule.
 * @param x Left edge in the atlas.
 * @param y Top edge in the atlas.
 * @param width Width in pixels.
 * @param height Height in pixels.
 * @return True when a power-of-two extent of the rectangle is not aligned to its own size, so
 *         the rectangle straddles a power-of-two line.
 */
MH_LOTTE_API bool atlasCrossesPowerOfTwoLines(std::uint32_t x, std::uint32_t y, std::uint32_t width,
											  std::uint32_t height);

} // namespace Procedural
} // namespace Lotte

#endif // LTEATLASALLOCATOR_HPP



