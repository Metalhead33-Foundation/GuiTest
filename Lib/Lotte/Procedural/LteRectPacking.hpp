#ifndef LTERECTPACKING_HPP
#define LTERECTPACKING_HPP
/**
 * @file LteRectPacking.hpp
 * @brief Two-dimensional rectangle bin packing: the survey's algorithm vocabulary and the one
 *        packer that runs every variant of it.
 *
 * The procedural atlases used to place their elements with a single shelf rule
 * (`LteShelfPack.hpp`). That rule is one variant of one family in the classical
 * rectangle-bin-packing survey, which classifies the heuristics into four families - shelf,
 * guillotine, maximal rectangles and skyline - and crosses each family with a selection
 * rule, a split rule, a bin rule, an input order and three optional improvements
 * (`-WM` waste map, `-RM` rectangle merge, `-GLOBAL` globally best choice). This header owns
 * that whole vocabulary as enums plus a single `packRectangles()` entry point, so a caller
 * picks a variant by naming it instead of by finding another implementation.
 *
 * - **A family is a free-space data structure**: the shelf list, the disjoint guillotine free
 *   rectangles, the maximal (overlapping) free rectangles, or the skyline horizon.
 * - **A heuristic is how a placement is scored**: best/worst area, short and long side fit,
 *   bottom-left, minimum waste or contact point.
 * - **A split rule** (guillotine only) decides which way the L-shaped remainder is cut.
 * - **A bin rule** decides how several bins are used: next fit forgets a closed bin, first
 *   fit and best fit keep them open.
 * - **A sort rule** reorders the input before packing; `RectPackSortRule::None` keeps it.
 *
 * @section rectpacking_units Sizes, gap and rotation
 *
 * Every size is in whole pixels. `RectPackSettings::gap` is padding placed *after* each
 * rectangle (to its right and below it); the packer inflates every request by the gap while
 * packing and reports the requested (uninflated) size in the result, so the sheet grows by at
 * most one gap at its right and bottom edges. `rotate` lets the packer turn a rectangle by
 * 90 degrees; the result says which rectangles were turned.
 *
 * `binHeight == 0` means "no height limit": the bin is as tall as the packing needs, which is
 * the strip-packing mode an atlas builder wants. A non-zero height turns on the multi-bin
 * rules - the packer keeps opening bins of that size until every rectangle is placed.
 *
 * @section rectpacking_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | an integer point and size | `glm::uvec2` | a second `Size` type |
 * | the atlas placement records | `ShelfPlacement` (`LteShelfPack.hpp`) | a second placement struct |
 * | the GUI atlas vocabulary | `GuiAtlasPart` (`LteGuiAtlasParts.hpp`) | a second manifest |
 *
 * `shelfPack()` in `LteShelfPack.hpp` is this packer in its next-fit shelf configuration,
 * and `GuiAtlasSettings` names the family/heuristic it wants instead of forking the caller's
 * walk (`docs/REUSE.md` §1).
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief The free-space data structure a packing run uses. */
enum class RectPackFamily : std::uint8_t {
	Shelf,      /**< Shelves: each row is one horizontal strip with its own cursor. */
	Guillotine, /**< Disjoint free rectangles, split by one straight cut per placement. */
	MaxRects,   /**< Maximal (overlapping) free rectangles: both cuts at once, then prune. */
	Skyline,    /**< The horizon of the packed top edges; holes are not tracked. */
	Count       /**< Number of families; not a valid family. */
};

/// @brief Number of @ref RectPackFamily values that name a family.
inline constexpr std::size_t RectPackFamilyCount = static_cast<std::size_t>(RectPackFamily::Count);

/**
 * @brief How a candidate placement is scored; lower is always better.
 *
 * Shelf, guillotine and maximal-rectangle variants share the vocabulary because the same
 * words mean the same arithmetic in each family: `BestAreaFit` minimises the area left over in
 * the chosen free space, `BestShortSideFit` the shorter leftover side, and so on. The
 * `NextFit`, `FirstFit`, `BestWidthFit`, `BestHeightFit`, `WorstWidthFit`, `WorstAreaFit` and
 * `FloorCeiling` values are shelf-family only (the other families fall back to `BestAreaFit`
 * when handed one of them) and `BottomLeft`, `MinWaste` and `ContactPoint` are defined for the
 * families that have a position or a contact perimeter to score: `skyline` for `MinWaste`,
 * maximal rectangles for `ContactPoint`, every family for `BottomLeft`.
 */
enum class RectPackHeuristic : std::uint8_t {
	NextFit,           /**< Shelf: the open shelf only; a miss closes it. */
	FirstFit,          /**< Shelf: the lowest-index shelf that fits. */
	BestWidthFit,      /**< Shelf: smallest leftover width. */
	BestHeightFit,     /**< Shelf: smallest leftover height. */
	BestAreaFit,       /**< Smallest leftover area. */
	WorstWidthFit,     /**< Shelf: largest leftover width, an exact-width fit wins outright. */
	WorstAreaFit,      /**< Shelf/guillotine: largest leftover area. */
	BestShortSideFit,  /**< Smallest shorter leftover side. */
	BestLongSideFit,   /**< Smallest longer leftover side. */
	WorstShortSideFit, /**< Guillotine: largest shorter leftover side. */
	WorstLongSideFit,  /**< Guillotine: largest longer leftover side. */
	BottomLeft,        /**< Lowest top edge, then lowest left edge. */
	MinWaste,          /**< Skyline: smallest area lost under the horizon; ties by bottom-left. */
	ContactPoint,      /**< Maximal rectangles: longest perimeter against edges and packed rects. */
	FloorCeiling,      /**< Shelf: floor left-to-right first, then closed shelves' ceiling right-to-left. */
	Count              /**< Number of heuristics; not a valid heuristic. */
};

/// @brief Number of @ref RectPackHeuristic values.
inline constexpr std::size_t RectPackHeuristicCount = static_cast<std::size_t>(RectPackHeuristic::Count);

/** @brief Which way a guillotine placement cuts its free rectangle. */
enum class RectPackSplitRule : std::uint8_t {
	ShorterAxis,         /**< Cut horizontally when the free rectangle is wider than tall (`-SAS`). */
	LongerAxis,          /**< Cut horizontally when the free rectangle is taller or square (`-LAS`). */
	ShorterLeftoverAxis, /**< Cut horizontally when the width remainder is the shorter one (`-SLAS`). */
	LongerLeftoverAxis,  /**< Cut horizontally when the height remainder is the shorter one (`-LLAS`). */
	MaxArea,             /**< Join the corner with the *smaller* strip, keeping the two strips even (`-MAXAS`). */
	MinArea,             /**< Join the corner with the *larger* strip (`-MINAS`). */
	Count                /**< Number of split rules; not a valid rule. */
};

/// @brief Number of @ref RectPackSplitRule values.
inline constexpr std::size_t RectPackSplitRuleCount = static_cast<std::size_t>(RectPackSplitRule::Count);

/** @brief How a packing with more than one bin chooses among them. */
enum class RectPackBinRule : std::uint8_t {
	NextFit,  /**< One open bin: a miss closes it for good (`-BNF`). */
	FirstFit, /**< The lowest-index bin that accepts the rectangle (`-BFF`). */
	BestFit,  /**< The bin that yields the best score (`-BBF`). */
	Count     /**< Number of bin rules; not a valid rule. */
};

/// @brief Number of @ref RectPackBinRule values.
inline constexpr std::size_t RectPackBinRuleCount = static_cast<std::size_t>(RectPackBinRule::Count);

/**
 * @brief Input order applied before packing.
 *
 * The side comparisons use the rectangle's shorter side as its width and its longer side as its
 * height, so a rotated request and its unrotated twin sort identically.
 */
enum class RectPackSortRule : std::uint8_t {
	None,           /**< Keep the caller's order. */
	AscArea,        /**< Smallest area first (`-ASCA`). */
	DescArea,       /**< Largest area first (`-DESCA`). */
	AscShortSide,   /**< Short side ascending, then long side (`-ASCSS`). */
	DescShortSide,  /**< Short side descending, then long side (`-DESCSS`). */
	AscLongSide,    /**< Long side ascending, then short side (`-ASCLS`). */
	DescLongSide,   /**< Long side descending, then short side (`-DESCLS`). */
	AscPerimeter,   /**< Short + long ascending (`-ASCPERIM`). */
	DescPerimeter,  /**< Short + long descending (`-DESCPERIM`). */
	AscDifference,  /**< `|long - short|` ascending (`-ASCDIFF`). */
	DescDifference, /**< `|long - short|` descending (`-DESCDIFF`). */
	AscRatio,       /**< Short/long ascending (`-ASCRATIO`). */
	DescRatio,      /**< Short/long descending (`-DESCRATIO`). */
	Count           /**< Number of sort rules; not a valid rule. */
};

/// @brief Number of @ref RectPackSortRule values.
inline constexpr std::size_t RectPackSortRuleCount = static_cast<std::size_t>(RectPackSortRule::Count);

/** @brief Optional improvements a packing run can switch on. */
enum class RectPackImprovement : std::uint8_t {
	WasteMap = 1u << 0,       /**< Shelf/skyline: spill wasted strips into a guillotine sub-packer (`-WM`). */
	RectangleMerge = 1u << 1, /**< Guillotine: merge neighbouring free rectangles after each placement (`-RM`). */
	Global = 1u << 2          /**< Consider every unpacked rectangle at every step (`-GLOBAL`). */
};

/** @brief A set of @ref RectPackImprovement bits. */
using RectPackImprovements = std::uint8_t;

/**
 * @brief Combines two improvement flags.
 * @param a First flag.
 * @param b Second flag.
 * @return The combined bit set.
 */
constexpr RectPackImprovements operator|(RectPackImprovement a, RectPackImprovement b) noexcept
{
	return static_cast<RectPackImprovements>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}

/**
 * @brief Adds a flag to an existing set.
 * @param set Existing set.
 * @param flag Flag to add.
 * @return The set with @p flag present.
 */
constexpr RectPackImprovements operator|(RectPackImprovements set, RectPackImprovement flag) noexcept
{
	return static_cast<RectPackImprovements>(set | static_cast<std::uint8_t>(flag));
}

/**
 * @brief Tests whether a set contains a flag.
 * @param set Set to test.
 * @param flag Flag to look for.
 * @return True when @p flag is set in @p set.
 */
constexpr bool hasRectPackImprovement(RectPackImprovements set, RectPackImprovement flag) noexcept
{
	return (set & static_cast<std::uint8_t>(flag)) != 0;
}

/**
 * @brief Wraps one flag as a set, for single-flag assignments.
 * @param flag Flag to wrap.
 * @return A set holding only @p flag.
 */
constexpr RectPackImprovements toRectPackImprovements(RectPackImprovement flag) noexcept
{
	return static_cast<RectPackImprovements>(flag);
}

/**
 * @brief Stable name of a packer family (`"shelf"`, `"guillotine"`, `"maxrects"`, `"skyline"`).
 * @param family Family to name.
 * @return The identifier; never null, an empty string for an invalid value.
 */
MH_LOTTE_API const char* rectPackFamilyName(RectPackFamily family) noexcept;

/**
 * @brief Stable name of a selection heuristic (`"next_fit"`, `"best_short_side_fit"`, ...).
 * @param heuristic Heuristic to name.
 * @return The identifier; never null, an empty string for an invalid value.
 */
MH_LOTTE_API const char* rectPackHeuristicName(RectPackHeuristic heuristic) noexcept;

/**
 * @brief Stable name of a guillotine split rule, with the survey's abbreviation as the name
 *        (`"sas"`, `"las"`, `"slas"`, `"llas"`, `"maxas"`, `"minas"`).
 * @param rule Rule to name.
 * @return The identifier; never null, an empty string for an invalid value.
 */
MH_LOTTE_API const char* rectPackSplitRuleName(RectPackSplitRule rule) noexcept;

/**
 * @brief Stable name of a bin rule (`"bnf"`, `"bff"`, `"bbf"`).
 * @param rule Rule to name.
 * @return The identifier; never null, an empty string for an invalid value.
 */
MH_LOTTE_API const char* rectPackBinRuleName(RectPackBinRule rule) noexcept;

/**
 * @brief Stable name of an input order (`"none"`, `"asc_area"`, `"desc_short_side"`, ...).
 * @param rule Sort rule to name.
 * @return The identifier; never null, an empty string for an invalid value.
 */
MH_LOTTE_API const char* rectPackSortRuleName(RectPackSortRule rule) noexcept;

/**
 * @brief Resolves a family from its stable name.
 * @param name Identifier as returned by @ref rectPackFamilyName.
 * @param family Receives the family on success; untouched otherwise.
 * @return True when @p name named a family.
 */
MH_LOTTE_API bool parseRectPackFamily(std::string_view name, RectPackFamily& family) noexcept;

/**
 * @brief Resolves a heuristic from its stable name.
 * @param name Identifier as returned by @ref rectPackHeuristicName.
 * @param heuristic Receives the heuristic on success; untouched otherwise.
 * @return True when @p name named a heuristic.
 */
MH_LOTTE_API bool parseRectPackHeuristic(std::string_view name, RectPackHeuristic& heuristic) noexcept;

/**
 * @brief Resolves a split rule from its name or from the survey's `-XYZ` abbreviation.
 * @param name Identifier as returned by @ref rectPackSplitRuleName, with or without a leading `-`.
 * @param rule Receives the rule on success; untouched otherwise.
 * @return True when @p name named a split rule.
 */
MH_LOTTE_API bool parseRectPackSplitRule(std::string_view name, RectPackSplitRule& rule) noexcept;

/**
 * @brief Resolves a bin rule from its name or from the survey's `-XYZ` abbreviation.
 * @param name Identifier as returned by @ref rectPackBinRuleName, with or without a leading `-`.
 * @param rule Receives the rule on success; untouched otherwise.
 * @return True when @p name named a bin rule.
 */
MH_LOTTE_API bool parseRectPackBinRule(std::string_view name, RectPackBinRule& rule) noexcept;

/**
 * @brief Resolves an input order from its stable name.
 * @param name Identifier as returned by @ref rectPackSortRuleName.
 * @param rule Receives the rule on success; untouched otherwise.
 * @return True when @p name named a sort rule.
 */
MH_LOTTE_API bool parseRectPackSortRule(std::string_view name, RectPackSortRule& rule) noexcept;

/**
 * @brief Score of placing a @p width by @p height rectangle in a free rectangle; lower is better.
 * @param heuristic Selection rule.
 * @param freeWidth Free rectangle width.
 * @param freeHeight Free rectangle height.
 * @param width Placed width.
 * @param height Placed height.
 * @param x Placed left edge, for the position rules.
 * @param y Placed top edge, for the position rules.
 * @return A two-part score; compare the first part, then the second. The score arithmetic lives
 *         here so the offline packer and the runtime atlas allocator (`LteAtlasAllocator.hpp`)
 *         cannot disagree about what "best area fit" means.
 */
MH_LOTTE_API std::array<std::int64_t, 2> rectPackPlacementScore(RectPackHeuristic heuristic,
	std::uint32_t freeWidth, std::uint32_t freeHeight, std::uint32_t width, std::uint32_t height,
	std::uint32_t x, std::uint32_t y) noexcept;

/**
 * @brief Decides whether a guillotine cut is horizontal.
 * @param freeWidth Free rectangle width.
 * @param freeHeight Free rectangle height.
 * @param placedWidth Placed width.
 * @param placedHeight Placed height.
 * @param rule Split rule.
 * @return True for a horizontal cut: the full-width strip sits above the placed rectangle and
 *         the right strip beside it. False for a vertical cut: the full-height strip sits to the
 *         right and the top strip above the rectangle alone.
 */
MH_LOTTE_API bool rectPackSplitIsHorizontal(std::uint32_t freeWidth, std::uint32_t freeHeight,
	std::uint32_t placedWidth, std::uint32_t placedHeight, RectPackSplitRule rule) noexcept;

/** @brief Everything a packing run needs to know. */
struct RectPackSettings {
	/** @brief Free-space data structure; its own defaults pick the plainest variant. */
	RectPackFamily family = RectPackFamily::Shelf;
	/** @brief Placement score; `NextFit` is the shelf default and every other family wants one
	 *         of the shared fit heuristics. */
	RectPackHeuristic heuristic = RectPackHeuristic::NextFit;
	/** @brief Guillotine split rule; ignored by the other families. */
	RectPackSplitRule split = RectPackSplitRule::ShorterLeftoverAxis;
	/** @brief How several bins are chosen among (only used when @ref binHeight is non-zero). */
	RectPackBinRule bin = RectPackBinRule::NextFit;
	/** @brief Input order; the survey's offline configurations sort descending. */
	RectPackSortRule sort = RectPackSortRule::None;
	/** @brief Improvements layered on top of the family (`-WM`, `-RM`, `-GLOBAL`). */
	RectPackImprovements improvements = 0;
	/** @brief Allow a 90-degree rotation per rectangle. */
	bool rotate = false;
	/** @brief Padding placed after each rectangle, in pixels. */
	std::uint32_t gap = 0;
	/** @brief Bin width in pixels; zero makes the run fail every rectangle. */
	std::uint32_t binWidth = 0;
	/** @brief Bin height in pixels; zero means "grow as tall as needed" (strip packing). */
	std::uint32_t binHeight = 0;
};

/** @brief Where one requested rectangle landed. */
struct RectPackPlacement {
	/** @brief Index into the request span, so the caller can map back without a sort. */
	std::uint32_t index = 0;
	/** @brief Zero-based bin the rectangle was placed in. */
	std::uint32_t bin = 0;
	/** @brief Left edge in the bin. */
	std::uint32_t x = 0;
	/** @brief Top edge in the bin. */
	std::uint32_t y = 0;
	/** @brief Placed width (the request's height when @ref rotated). */
	std::uint32_t width = 0;
	/** @brief Placed height (the request's width when @ref rotated). */
	std::uint32_t height = 0;
	/** @brief True when the packer turned the rectangle by 90 degrees. */
	bool rotated = false;
};

/** @brief The placements plus the measured bin extents. */
struct RectPackResult {
	/** @brief One placement per placed rectangle, in the requested order. */
	std::vector<RectPackPlacement> placements;
	/** @brief Number of bins that received at least one rectangle. */
	std::uint32_t binCount = 0;
	/** @brief Widest used column across every bin, in pixels (padding excluded). */
	std::uint32_t width = 0;
	/** @brief Tallest used row across every bin, in pixels (padding excluded). */
	std::uint32_t height = 0;
	/** @brief Sum of the requested areas of the placed rectangles. */
	std::uint64_t usedArea = 0;
	/** @brief True when every requested rectangle was placed. */
	bool complete = false;
};

/**
 * @brief Packs rectangle sizes into one or more bins with the configured variant.
 * @param sizes Requested sizes (x = width, y = height) in pixels, in the caller's order.
 * @param settings Family, heuristic, split rule, bin rule, order and improvements.
 * @return The placements in request order plus the measured extents; an empty result for an
 *         empty request or a zero @ref RectPackSettings::binWidth. A rectangle that does not
 *         fit anywhere is left out and clears @ref RectPackResult::complete.
 *
 * The packer never reorders the caller's records: @ref RectPackPlacement::index is the request
 * index, and @ref RectPackResult::placements is sorted by it even when a sort rule ran.
 */
MH_LOTTE_API RectPackResult packRectangles(std::span<const glm::uvec2> sizes,
										   const RectPackSettings& settings);

/**
 * @brief The survey's best online single-bin configuration (maximal rectangles, best short side
 *        fit, next-fit bins).
 * @param binWidth Bin width in pixels.
 * @param binHeight Bin height in pixels; zero for strip packing.
 * @return Settings for `MAXRECTS-BSSF-BNF`.
 */
MH_LOTTE_API RectPackSettings bestOnlineRectPack(std::uint32_t binWidth, std::uint32_t binHeight);

/**
 * @brief The survey's best offline configuration (maximal rectangles, best short side fit,
 *        best-fit bins, globally best choice).
 * @param binWidth Bin width in pixels.
 * @param binHeight Bin height in pixels; zero for strip packing.
 * @return Settings for `MAXRECTS-BSSF-BBF-GLOBAL`.
 */
MH_LOTTE_API RectPackSettings bestOfflineRectPack(std::uint32_t binWidth, std::uint32_t binHeight);

/**
 * @brief The fastest configuration the survey considers competitive (skyline bottom-left with
 *        the waste map).
 * @param binWidth Bin width in pixels.
 * @param binHeight Bin height in pixels; zero for strip packing.
 * @return Settings for `SKYLINE-BL-WM-BNF`.
 */
MH_LOTTE_API RectPackSettings fastestRectPack(std::uint32_t binWidth, std::uint32_t binHeight);




} // namespace Procedural
} // namespace Lotte

#endif // LTERECTPACKING_HPP
