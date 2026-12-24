#include "LteRectPacking.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <numeric>
#include <utility>

namespace Lotte {
namespace Procedural {

namespace {

/// @brief Names in the order of @ref RectPackFamily.
constexpr std::array<const char*, RectPackFamilyCount> FamilyNames = { "shelf", "guillotine", "maxrects",
	"skyline" };

/// @brief Names in the order of @ref RectPackHeuristic.
constexpr std::array<const char*, RectPackHeuristicCount> HeuristicNames = { "next_fit", "first_fit",
	"best_width_fit", "best_height_fit", "best_area_fit", "worst_width_fit", "worst_area_fit", "best_short_side_fit",
	"best_long_side_fit", "worst_short_side_fit", "worst_long_side_fit", "bottom_left", "min_waste", "contact_point",
	"floor_ceiling" };

/// @brief Names in the order of @ref RectPackSplitRule: the survey's own abbreviations.
constexpr std::array<const char*, RectPackSplitRuleCount> SplitNames = { "sas", "las", "slas", "llas", "maxas",
	"minas" };

/// @brief Names in the order of @ref RectPackBinRule.
constexpr std::array<const char*, RectPackBinRuleCount> BinNames = { "bnf", "bff", "bbf" };

/// @brief Names in the order of @ref RectPackSortRule.
constexpr std::array<const char*, RectPackSortRuleCount> SortNames = { "none", "asc_area", "desc_area",
	"asc_short_side", "desc_short_side", "asc_long_side", "desc_long_side", "asc_perimeter", "desc_perimeter",
	"asc_difference", "desc_difference", "asc_ratio", "desc_ratio" };

/// @brief Returns the name at @p index, or an empty string when the index is out of range.
/// @param names Name table.
/// @param index Enumerator value.
/// @return The table entry or `""`.
template <std::size_t N>
const char* nameAt(const std::array<const char*, N>& names, std::size_t index) noexcept
{
	return index < N ? names[index] : "";
}

/// @brief Finds @p name in a name table.
/// @param names Name table.
/// @param name Identifier to look for.
/// @param index Receives the matching enumerator on success.
/// @return True when the table had a matching entry.
template <std::size_t N>
bool findName(const std::array<const char*, N>& names, std::string_view name, std::size_t& index) noexcept
{
	for (std::size_t candidate = 0; candidate < N; ++candidate) {
		if (name == names[candidate]) {
			index = candidate;
			return true;
		}
	}
	return false;
}

/// @brief Strips one leading `-`, so the survey's `-BNF` spelling parses like `bnf`.
/// @param name Identifier as written.
/// @return The identifier without its leading dash.
std::string_view withoutDash(std::string_view name) noexcept
{
	return !name.empty() && name.front() == '-' ? name.substr(1) : name;
}

/// @brief An integer rectangle in packing space.
struct Box {
	std::uint32_t x = 0;
	std::uint32_t y = 0;
	std::uint32_t w = 0;
	std::uint32_t h = 0;

	/// @brief True when the rectangle has no area.
	bool isEmpty() const noexcept { return w == 0 || h == 0; }
};

/// @brief Area of a box as a 64-bit count, so large sheets cannot overflow.
/// @param box Box to measure.
/// @return Width times height.
std::uint64_t boxArea(const Box& box) noexcept
{
	return static_cast<std::uint64_t>(box.w) * box.h;
}

/// @brief True when @p inner lies entirely inside @p outer (boundaries included).
/// @param outer Container box.
/// @param inner Box being tested.
/// @return True when @p inner is contained in @p outer.
bool boxContains(const Box& outer, const Box& inner) noexcept
{
	return outer.x <= inner.x && outer.y <= inner.y
		&& static_cast<std::uint64_t>(outer.x) + outer.w >= static_cast<std::uint64_t>(inner.x) + inner.w
		&& static_cast<std::uint64_t>(outer.y) + outer.h >= static_cast<std::uint64_t>(inner.y) + inner.h;
}

/// @brief A two-part score; lower is better in both parts.
struct Score {
	std::int64_t primary = 0;
	std::int64_t secondary = 0;
};

/// @brief Strict "is @p a better than @p b" comparison.
/// @param a Candidate score.
/// @param b Incumbent score.
/// @return True when @p a ranks before @p b.
bool scoreBetter(const Score& a, const Score& b) noexcept
{
	return a.primary < b.primary || (a.primary == b.primary && a.secondary < b.secondary);
}

/// @brief The score of placing a @p w by @p h rectangle at (@p x, @p y) of a free box.
/// @param heuristic Selection rule.
/// @param fw Free box width.
/// @param fh Free box height.
/// @param w Placed width.
/// @param h Placed height.
/// @param x Placed left edge (for position rules).
/// @param y Placed top edge (for position rules).
/// @return The score; heuristics a family does not define fall back to best area fit.
Score placementScore(RectPackHeuristic heuristic, std::uint32_t fw, std::uint32_t fh, std::uint32_t w, std::uint32_t h,
					 std::uint32_t x, std::uint32_t y) noexcept
{
	const std::int64_t restW = static_cast<std::int64_t>(fw) - w;
	const std::int64_t restH = static_cast<std::int64_t>(fh) - h;
	const std::int64_t leftoverArea = static_cast<std::int64_t>(static_cast<std::uint64_t>(fw) * fh)
		- static_cast<std::int64_t>(static_cast<std::uint64_t>(w) * h);
	switch (heuristic) {
	case RectPackHeuristic::BestAreaFit: return { leftoverArea, 0 };
	case RectPackHeuristic::BestShortSideFit: return { std::min(restW, restH), 0 };
	case RectPackHeuristic::BestLongSideFit: return { std::max(restW, restH), 0 };
	case RectPackHeuristic::WorstAreaFit: return { -leftoverArea, 0 };
	case RectPackHeuristic::WorstShortSideFit: return { -std::min(restW, restH), 0 };
	case RectPackHeuristic::WorstLongSideFit: return { -std::max(restW, restH), 0 };
	case RectPackHeuristic::BottomLeft:
		return { static_cast<std::int64_t>(y) + h, static_cast<std::int64_t>(x) };
	default: return { leftoverArea, 0 };
	}
}

/// @brief Decides whether a guillotine placement cuts its free box with a horizontal line.
/// @param freeBox Free rectangle the placement went into.
/// @param w Placed width.
/// @param h Placed height.
/// @param rule Split rule.
/// @return True for a horizontal cut (a full-width strip above the rectangle, a right strip beside it).
bool splitHorizontally(const Box& freeBox, std::uint32_t w, std::uint32_t h, RectPackSplitRule rule) noexcept
{
	const std::uint32_t restW = freeBox.w - w;
	const std::uint32_t restH = freeBox.h - h;
	switch (rule) {
	case RectPackSplitRule::ShorterAxis: return freeBox.w < freeBox.h;
	case RectPackSplitRule::LongerAxis: return freeBox.w >= freeBox.h;
	case RectPackSplitRule::ShorterLeftoverAxis: return restW < restH;
	case RectPackSplitRule::LongerLeftoverAxis: return restW >= restH;
	// The corner (w x restH) joins the strip above when the cut is horizontal, and the strip
	// beside the rectangle when it is vertical. MAXAS joins it with the smaller strip, MINAS
	// with the larger one.
	case RectPackSplitRule::MaxArea:
		return static_cast<std::uint64_t>(w) * restH <= static_cast<std::uint64_t>(restW) * h;
	case RectPackSplitRule::MinArea:
		return static_cast<std::uint64_t>(w) * restH > static_cast<std::uint64_t>(restW) * h;
	default: return false;
	}
}

/// @brief Tries to merge two free boxes into one when their union is a rectangle.
/// @param a First box.
/// @param b Second box.
/// @param merged Receives the union on success.
/// @return True when the two boxes share a side along their full length and touch.
bool mergeBoxes(const Box& a, const Box& b, Box& merged) noexcept
{
	const std::uint64_t aRight = static_cast<std::uint64_t>(a.x) + a.w;
	const std::uint64_t aBottom = static_cast<std::uint64_t>(a.y) + a.h;
	const std::uint64_t bRight = static_cast<std::uint64_t>(b.x) + b.w;
	const std::uint64_t bBottom = static_cast<std::uint64_t>(b.y) + b.h;
	if (a.x == b.x && a.w == b.w && (aBottom == b.y || bBottom == a.y)) {
		merged.x = a.x;
		merged.y = std::min(a.y, b.y);
		merged.w = a.w;
		merged.h = static_cast<std::uint32_t>(std::max(aBottom, bBottom) - merged.y);
		return true;
	}
	if (a.y == b.y && a.h == b.h && (aRight == b.x || bRight == a.x)) {
		merged.x = std::min(a.x, b.x);
		merged.y = a.y;
		merged.w = static_cast<std::uint32_t>(std::max(aRight, bRight) - merged.x);
		merged.h = a.h;
		return true;
	}
	return false;
}

/// @brief Collapses adjacent free boxes until no pair can merge (`-RM`).
/// @param freeBoxes Free list, edited in place.
void mergeFreeBoxes(std::vector<Box>& freeBoxes)
{
	bool merged = true;
	while (merged) {
		merged = false;
		for (std::size_t i = 0; i < freeBoxes.size() && !merged; ++i) {
			for (std::size_t j = i + 1; j < freeBoxes.size(); ++j) {
				Box unionBox;
				if (!mergeBoxes(freeBoxes[i], freeBoxes[j], unionBox))
					continue;
				freeBoxes[i] = unionBox;
				freeBoxes.erase(freeBoxes.begin() + static_cast<std::ptrdiff_t>(j));
				merged = true;
				break;
			}
		}
	}
}

/// @brief A candidate placement found by a family, before it is committed.
struct Candidate {
	/// @brief True when a placement was found.
	bool valid = false;
	/// @brief Score the heuristic gave it.
	Score score { 0, 0 };
	/// @brief Placed left edge.
	std::uint32_t x = 0;
	/// @brief Placed top edge.
	std::uint32_t y = 0;
	/// @brief Placed width.
	std::uint32_t w = 0;
	/// @brief Placed height.
	std::uint32_t h = 0;
	/// @brief True when the rectangle was turned.
	bool rotated = false;
	/// @brief Family-specific handle: free box, shelf, skyline node or bin index.
	std::uint32_t slot = 0;
	/// @brief Family-specific second handle (the ceiling half of a shelf, a bin index, ...).
	std::uint32_t slot2 = 0;
};

/// @brief The guillotine free-rectangle list, shared by the guillotine family and the waste maps.
struct GuillotineFree {
	/// @brief Pairwise disjoint free rectangles.
	std::vector<Box> free;

	/// @brief Restarts the list with the whole bin free.
	/// @param start The bin's full rectangle.
	void reset(const Box& start)
	{
		free.clear();
		free.push_back(start);
	}

	/// @brief Finds the best placement of a @p w by @p h rectangle.
	/// @param heuristic Selection rule.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param rotate Whether a 90-degree turn is allowed.
	/// @return The best candidate, invalid when nothing fits.
	Candidate find(RectPackHeuristic heuristic, std::uint32_t w, std::uint32_t h, bool rotate) const
	{
		Candidate best;
		for (std::size_t i = 0; i < free.size(); ++i) {
			const Box& f = free[i];
			const int turns = rotate ? 2 : 1;
			for (int turn = 0; turn < turns; ++turn) {
				const std::uint32_t ow = turn == 0 ? w : h;
				const std::uint32_t oh = turn == 0 ? h : w;
				if (ow > f.w || oh > f.h)
					continue;
				Candidate candidate;
				candidate.valid = true;
				candidate.x = f.x;
				candidate.y = f.y;
				candidate.w = ow;
				candidate.h = oh;
				candidate.rotated = turn != 0;
				candidate.slot = static_cast<std::uint32_t>(i);
				if (ow == f.w && oh == f.h) {
					// The survey's perfect-match rule: an exact fit wins outright, including
					// for the worst-fit heuristics.
					candidate.score = { std::numeric_limits<std::int64_t>::min(), 0 };
					return candidate;
				}
				candidate.score = placementScore(heuristic, f.w, f.h, ow, oh, f.x, f.y);
				if (!best.valid || scoreBetter(candidate.score, best.score))
					best = candidate;
			}
		}
		return best;
	}

	/// @brief Commits a candidate: replaces its free box with the two guillotine remainders.
	/// @param candidate Placement returned by @ref find.
	/// @param rule Split rule.
	/// @param merge True to run the rectangle-merge pass afterwards (`-RM`).
	void commit(const Candidate& candidate, RectPackSplitRule rule, bool merge)
	{
		const Box f = free[candidate.slot];
		Box beside;
		Box above;
		if (splitHorizontally(f, candidate.w, candidate.h, rule)) {
			beside = Box { f.x + candidate.w, f.y, f.w - candidate.w, candidate.h };
			above = Box { f.x, f.y + candidate.h, f.w, f.h - candidate.h };
		} else {
			beside = Box { f.x + candidate.w, f.y, f.w - candidate.w, f.h };
			above = Box { f.x, f.y + candidate.h, candidate.w, f.h - candidate.h };
		}
		free.erase(free.begin() + static_cast<std::ptrdiff_t>(candidate.slot));
		if (!beside.isEmpty())
			free.push_back(beside);
		if (!above.isEmpty())
			free.push_back(above);
		if (merge)
			mergeFreeBoxes(free);
	}
};

/// @brief The maximal-rectangles free space: overlapping rectangles, pruned after each step.
struct MaxRectsState {
	/// @brief Maximal free rectangles.
	std::vector<Box> freeBoxes;
	/// @brief Rectangles already placed, needed by the contact-point score.
	std::vector<Box> used;

	/// @brief Restarts the state with the whole bin free.
	/// @param start The bin's full rectangle.
	void reset(const Box& start)
	{
		freeBoxes.assign(1, start);
		used.clear();
	}

	/// @brief Perimeter of a candidate placement that touches bin edges or packed rectangles.
	/// @param x Placed left edge.
	/// @param y Placed top edge.
	/// @param w Placed width.
	/// @param h Placed height.
	/// @param binWidth Bin width.
	/// @param binHeight Bin height.
	/// @return Touched length in pixels.
	std::uint64_t contactLength(std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h,
								std::uint32_t binWidth, std::uint32_t binHeight) const noexcept
	{
		const std::uint64_t right = static_cast<std::uint64_t>(x) + w;
		const std::uint64_t bottom = static_cast<std::uint64_t>(y) + h;
		std::uint64_t contact = 0;
		if (x == 0)
			contact += h;
		if (right == binWidth)
			contact += h;
		if (y == 0)
			contact += w;
		if (bottom == binHeight)
			contact += w;
		for (const Box& box : used) {
			const std::uint64_t boxRight = static_cast<std::uint64_t>(box.x) + box.w;
			const std::uint64_t boxBottom = static_cast<std::uint64_t>(box.y) + box.h;
			if (boxRight == x || box.x == right) {
				const std::uint64_t top = std::max<std::uint64_t>(y, box.y);
				const std::uint64_t low = std::min(bottom, boxBottom);
				if (low > top)
					contact += low - top;
			}
			if (boxBottom == y || box.y == bottom) {
				const std::uint64_t left = std::max<std::uint64_t>(x, box.x);
				const std::uint64_t far = std::min(right, boxRight);
				if (far > left)
					contact += far - left;
			}
		}
		return contact;
	}

	/// @brief Finds the best placement of a @p w by @p h rectangle.
	/// @param heuristic Selection rule.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param rotate Whether a 90-degree turn is allowed.
	/// @param binWidth Bin width in pixels.
	/// @param binHeight Bin height in pixels.
	/// @return The best candidate, invalid when nothing fits.
	Candidate find(RectPackHeuristic heuristic, std::uint32_t w, std::uint32_t h, bool rotate,
				   std::uint32_t binWidth, std::uint32_t binHeight) const
	{
		Candidate best;
		for (std::size_t i = 0; i < freeBoxes.size(); ++i) {
			const Box& f = freeBoxes[i];
			const int turns = rotate ? 2 : 1;
			for (int turn = 0; turn < turns; ++turn) {
				const std::uint32_t ow = turn == 0 ? w : h;
				const std::uint32_t oh = turn == 0 ? h : w;
				if (ow > f.w || oh > f.h)
					continue;
				Candidate candidate;
				candidate.valid = true;
				candidate.x = f.x;
				candidate.y = f.y;
				candidate.w = ow;
				candidate.h = oh;
				candidate.rotated = turn != 0;
				candidate.slot = static_cast<std::uint32_t>(i);
				if (heuristic == RectPackHeuristic::ContactPoint) {
					const std::uint64_t contact = contactLength(f.x, f.y, ow, oh, binWidth, binHeight);
					candidate.score = { -static_cast<std::int64_t>(contact),
						static_cast<std::int64_t>(f.y) + oh };
				} else {
					candidate.score = placementScore(heuristic, f.w, f.h, ow, oh, f.x, f.y);
					// The survey breaks a best-area tie with the shorter leftover side.
					if (heuristic == RectPackHeuristic::BestAreaFit) {
						const std::int64_t restW = static_cast<std::int64_t>(f.w) - ow;
						const std::int64_t restH = static_cast<std::int64_t>(f.h) - oh;
						candidate.score.secondary = std::min(restW, restH);
					}
				}
				if (!best.valid || scoreBetter(candidate.score, best.score))
					best = candidate;
			}
		}
		return best;
	}

	/// @brief Commits a candidate: cuts it out of every free box it intersects and prunes.
	/// @param candidate Placement returned by @ref find.
	void commit(const Candidate& candidate)
	{
		const Box placed { candidate.x, candidate.y, candidate.w, candidate.h };
		used.push_back(placed);
		const std::uint64_t placedRight = static_cast<std::uint64_t>(placed.x) + placed.w;
		const std::uint64_t placedBottom = static_cast<std::uint64_t>(placed.y) + placed.h;
		std::vector<Box> next;
		next.reserve(freeBoxes.size() + 4);
		for (const Box& f : freeBoxes) {
			const std::uint64_t right = static_cast<std::uint64_t>(f.x) + f.w;
			const std::uint64_t bottom = static_cast<std::uint64_t>(f.y) + f.h;
			const bool overlaps = f.x < placedRight && placed.x < right && f.y < placedBottom && placed.y < bottom;
			if (!overlaps) {
				next.push_back(f);
				continue;
			}
			// The up-to-four remainders of f minus the placed rectangle.
			if (placed.x > f.x)
				next.push_back(Box { f.x, f.y, placed.x - f.x, f.h });
			if (placedRight < right)
				next.push_back(Box { static_cast<std::uint32_t>(placedRight), f.y,
					static_cast<std::uint32_t>(right - placedRight), f.h });
			if (placed.y > f.y)
				next.push_back(Box { f.x, f.y, f.w, placed.y - f.y });
			if (placedBottom < bottom)
				next.push_back(Box { f.x, static_cast<std::uint32_t>(placedBottom), f.w,
					static_cast<std::uint32_t>(bottom - placedBottom) });
		}
		// Prune: drop empty boxes and every box contained in another one (the earlier of two
		// identical boxes survives, so the pruning is deterministic).
		freeBoxes.clear();
		for (std::size_t i = 0; i < next.size(); ++i) {
			if (next[i].isEmpty())
				continue;
			bool redundant = false;
			for (std::size_t j = 0; j < next.size() && !redundant; ++j) {
				if (i == j || next[j].isEmpty())
					continue;
				if (!boxContains(next[j], next[i]))
					continue;
				// Identical boxes: keep only the first one.
				if (boxContains(next[i], next[j]) && j > i)
					continue;
				redundant = true;
			}
			if (!redundant)
				freeBoxes.push_back(next[i]);
		}
	}

};

/// @brief Shelf handle meaning "a new shelf has to be opened".
constexpr std::uint32_t NewShelfSlot = 0xFFFFFFFFu;

/// @brief One shelf of the shelf family: a horizontal strip, filled bottom-up.
struct ShelfRow {
	/// @brief Top edge of the shelf.
	std::uint32_t y = 0;
	/// @brief Shelf height; the open shelf may grow, a closed shelf may not.
	std::uint32_t height = 0;
	/// @brief Next free left edge on the floor.
	std::uint32_t cursorX = 0;
	/// @brief Exclusive right end for ceiling packing; equal to the bin width until a ceiling item lands.
	std::uint32_t ceilingX = 0;
	/// @brief True once a later shelf was opened above this one.
	bool closed = false;
	/// @brief Rectangles already placed on this shelf.
	std::vector<Box> items;
};

/// @brief The shelf free space: a list of rows plus an optional waste map.
struct ShelfState {
	/// @brief Bin width in pixels.
	std::uint32_t width = 0;
	/// @brief Bin height in pixels.
	std::uint32_t height = 0;
	/// @brief Shelves, bottom-up; the last one is the open shelf.
	std::vector<ShelfRow> shelves;
	/// @brief The guillotine sub-packer the `-WM` improvement spills wasted strips into.
	GuillotineFree waste;

	/// @brief Restarts the state with an empty bin.
	/// @param binWidth Bin width in pixels.
	/// @param binHeight Bin height in pixels.
	void reset(std::uint32_t binWidth, std::uint32_t binHeight)
	{
		width = binWidth;
		height = binHeight;
		shelves.clear();
		waste.free.clear();
	}

	/// @brief Chooses the orientation the survey's shelf rules prescribe.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param shelfHeight Height of the shelf the rectangle would go onto; ignored for a new shelf.
	/// @param newShelf True when the rectangle would be the first on a shelf.
	/// @param rotate Whether turning is allowed.
	/// @param ow Receives the placed width.
	/// @param oh Receives the placed height.
	/// @param rotated Receives whether the rectangle was turned.
	static void orient(std::uint32_t w, std::uint32_t h, std::uint32_t shelfHeight, bool newShelf, bool rotate,
					   std::uint32_t& ow, std::uint32_t& oh, bool& rotated) noexcept
	{
		if (!rotate) {
			ow = w;
			oh = h;
			rotated = false;
			return;
		}
		const std::uint32_t shortSide = std::min(w, h);
		const std::uint32_t longSide = std::max(w, h);
		// Upright is short-by-long, sideways is long-by-short. A new shelf is opened sideways to
		// keep its ceiling low; afterwards the rectangle goes upright while its long side still
		// fits under the ceiling, and sideways otherwise.
		if (newShelf || longSide > shelfHeight) {
			ow = longSide;
			oh = shortSide;
		} else {
			ow = shortSide;
			oh = longSide;
		}
		rotated = ow != w || oh != h;
	}

	/// @brief The y a new shelf would start at.
	/// @return Bottom edge of the last shelf, or zero for an empty bin.
	std::uint32_t nextShelfY() const noexcept
	{
		return shelves.empty() ? 0 : shelves.back().y + shelves.back().height;
	}

	/// @brief Finds the best placement of a @p w by @p h rectangle.
	/// @param heuristic Selection rule.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param rotate Whether a 90-degree turn is allowed.
	/// @return The best candidate; @ref NewShelfSlot in `slot` means a new shelf has to be opened.
	Candidate find(RectPackHeuristic heuristic, std::uint32_t w, std::uint32_t h, bool rotate) const;

	/// @brief Commits a candidate, opening a shelf when the candidate asked for one.
	/// @param candidate Placement returned by @ref find.
	/// @param wasteMap True to spill a closing shelf's waste into @ref waste (`-WM`).
	void commit(const Candidate& candidate, bool wasteMap);

	/// @brief Spills the free area of a closing shelf into the waste map.
	/// @param row Shelf being closed; its floor cursor is retired so the shelf's own rule cannot
	///            hand the spilled strips out a second time.
	void spillWaste(ShelfRow& row);
};

Candidate ShelfState::find(RectPackHeuristic heuristic, std::uint32_t w, std::uint32_t h, bool rotate) const
{
	Candidate best;
	const bool nextFit = heuristic == RectPackHeuristic::NextFit;
	const bool floorCeiling = heuristic == RectPackHeuristic::FloorCeiling;
	for (std::size_t i = 0; i < shelves.size(); ++i) {
		if (nextFit && i + 1 != shelves.size())
			continue;
		const ShelfRow& row = shelves[i];
		std::uint32_t ow = 0;
		std::uint32_t oh = 0;
		bool rotated = false;
		orient(w, h, row.height, row.items.empty(), rotate, ow, oh, rotated);
		if (floorCeiling) {
			// Floor first, left to right; a closed shelf may then take items from its ceiling.
			if (static_cast<std::uint64_t>(row.cursorX) + ow <= width && (!row.closed || oh <= row.height)) {
				Candidate candidate;
				candidate.valid = true;
				candidate.x = row.cursorX;
				candidate.y = row.y;
				candidate.w = ow;
				candidate.h = oh;
				candidate.rotated = rotated;
				candidate.slot = static_cast<std::uint32_t>(i);
				candidate.score = { static_cast<std::int64_t>(row.y) + oh, row.cursorX };
				if (!best.valid || scoreBetter(candidate.score, best.score))
					best = candidate;
				continue;
			}
			if (row.closed && oh <= row.height && row.ceilingX >= ow + row.cursorX) {
				Candidate candidate;
				candidate.valid = true;
				candidate.x = row.ceilingX - ow;
				candidate.y = row.y;
				candidate.w = ow;
				candidate.h = oh;
				candidate.rotated = rotated;
				candidate.slot = static_cast<std::uint32_t>(i);
				candidate.slot2 = 1;
				candidate.score = { static_cast<std::int64_t>(row.y) + oh, candidate.x };
				if (!best.valid || scoreBetter(candidate.score, best.score))
					best = candidate;
			}
			continue;
		}
		if (static_cast<std::uint64_t>(row.cursorX) + ow > width)
			continue;
		if (row.closed && oh > row.height)
			continue;
		Candidate candidate;
		candidate.valid = true;
		candidate.x = row.cursorX;
		candidate.y = row.y;
		candidate.w = ow;
		candidate.h = oh;
		candidate.rotated = rotated;
		candidate.slot = static_cast<std::uint32_t>(i);
		const std::int64_t leftoverW = static_cast<std::int64_t>(width) - row.cursorX - ow;
		const std::int64_t shelfHeight = row.closed ? row.height : std::max(row.height, oh);
		const std::int64_t shelfArea = static_cast<std::int64_t>(width) * shelfHeight;
		const std::int64_t usedArea = static_cast<std::int64_t>(static_cast<std::uint64_t>(ow) * oh);
		switch (heuristic) {
		case RectPackHeuristic::NextFit: candidate.score = { 0, 0 }; break;
		case RectPackHeuristic::FirstFit: candidate.score = { static_cast<std::int64_t>(i), 0 }; break;
		case RectPackHeuristic::BestWidthFit: candidate.score = { leftoverW, 0 }; break;
		case RectPackHeuristic::BestHeightFit: candidate.score = { shelfHeight - oh, 0 }; break;
		case RectPackHeuristic::BestAreaFit: candidate.score = { shelfArea - usedArea, 0 }; break;
		case RectPackHeuristic::WorstWidthFit:
			// An exact-width shelf is picked immediately, whatever the remaining width is.
			if (leftoverW == 0)
				return candidate;
			candidate.score = { -leftoverW, 0 };
			break;
		case RectPackHeuristic::WorstAreaFit: candidate.score = { -(shelfArea - usedArea), 0 }; break;
		case RectPackHeuristic::BottomLeft:
			candidate.score = { static_cast<std::int64_t>(row.y) + oh, row.cursorX };
			break;
		default: candidate.score = { leftoverW, 0 }; break;
		}
		if (!best.valid || scoreBetter(candidate.score, best.score))
			best = candidate;
	}
	if (!best.valid) {
		// No shelf accepts the rectangle: open a new shelf, sideways, and let it set the height.
		const std::uint32_t newY = nextShelfY();
		std::uint32_t ow = 0;
		std::uint32_t oh = 0;
		bool rotated = false;
		orient(w, h, 0, true, rotate, ow, oh, rotated);
		if (static_cast<std::uint64_t>(newY) + oh <= height) {
			Candidate candidate;
			candidate.valid = true;
			candidate.x = 0;
			candidate.y = newY;
			candidate.w = ow;
			candidate.h = oh;
			candidate.rotated = rotated;
			candidate.slot = NewShelfSlot;
			// A new shelf costs a row, so it ranks after every existing shelf in the bin rules.
			candidate.score = { std::numeric_limits<std::int64_t>::max() / 4, newY };
			best = candidate;
		}
	}
	return best;
}

void ShelfState::commit(const Candidate& candidate, bool wasteMap)
{
	if (candidate.slot == NewShelfSlot) {
		if (!shelves.empty()) {
			ShelfRow& previous = shelves.back();
			previous.closed = true;
			if (wasteMap)
				spillWaste(previous);
		}
		ShelfRow row;
		row.y = candidate.y;
		row.height = candidate.h;
		row.cursorX = candidate.x + candidate.w;
		row.ceilingX = width;
		row.closed = false;
		row.items.push_back(Box { candidate.x, candidate.y, candidate.w, candidate.h });
		shelves.push_back(std::move(row));
		return;
	}
	ShelfRow& row = shelves[candidate.slot];
	if (candidate.slot2 == 1)
		row.ceilingX = candidate.x;
	else
		row.cursorX = candidate.x + candidate.w;
	if (!row.closed)
		row.height = std::max(row.height, candidate.h);
	row.items.push_back(Box { candidate.x, candidate.y, candidate.w, candidate.h });
}

void ShelfState::spillWaste(ShelfRow& row)
{
	const std::uint32_t bottom = row.y + row.height;
	for (const Box& item : row.items) {
		const std::uint32_t top = item.y + item.h;
		if (bottom > top)
			waste.free.push_back(Box { item.x, top, item.w, bottom - top });
	}
	if (row.ceilingX > row.cursorX) {
		waste.free.push_back(Box { row.cursorX, row.y, row.ceilingX - row.cursorX, row.height });
		// The strip now belongs to the waste map; retiring the floor cursor keeps the shelf's
		// own rule from handing the same pixels out twice.
		row.cursorX = row.ceilingX;
	}
}

/// @brief One segment of the skyline horizon.
struct SkylineNode {
	/// @brief Left edge of the segment.
	std::uint32_t x = 0;
	/// @brief Top edge of the packing under the segment.
	std::uint32_t y = 0;
	/// @brief Segment width; segments tile the bin from zero to its width.
	std::uint32_t width = 0;
};

/// @brief The skyline free space: the horizon of the packed top edges plus an optional waste map.
struct SkylineState {
	/// @brief Bin width in pixels.
	std::uint32_t width = 0;
	/// @brief Segments, left to right.
	std::vector<SkylineNode> nodes;
	/// @brief The guillotine sub-packer the `-WM` improvement spills holes into.
	GuillotineFree waste;

	/// @brief Restarts the state with a flat skyline over the whole bin.
	/// @param binWidth Bin width in pixels.
	void reset(std::uint32_t binWidth)
	{
		width = binWidth;
		nodes.assign(1, SkylineNode { 0, 0, binWidth });
		waste.free.clear();
	}

	/// @brief Tests whether a @p w by @p h rectangle fits at skyline segment @p index.
	/// @param index Segment the rectangle's left edge sits on.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param binHeight Bin height in pixels.
	/// @param y Receives the resolved top edge (the highest covered segment).
	/// @return True when the rectangle fits inside the bin.
	bool fits(std::size_t index, std::uint32_t w, std::uint32_t h, std::uint32_t binHeight, std::uint32_t& y) const
	{
		const SkylineNode& start = nodes[index];
		if (static_cast<std::uint64_t>(start.x) + w > width)
			return false;
		std::uint64_t widthLeft = w;
		y = start.y;
		for (std::size_t i = index; widthLeft > 0; ++i) {
			if (i >= nodes.size())
				return false;
			y = std::max(y, nodes[i].y);
			if (static_cast<std::uint64_t>(y) + h > binHeight)
				return false;
			widthLeft -= std::min<std::uint64_t>(nodes[i].width, widthLeft);
		}
		return true;
	}

	/// @brief Area lost under the horizon when a @p w wide rectangle lands at top edge @p y.
	/// @param index Segment the rectangle's left edge sits on.
	/// @param w Inflated width.
	/// @param y Resolved top edge.
	/// @return Wasted area in pixels.
	std::uint64_t wastedArea(std::size_t index, std::uint32_t w, std::uint32_t y) const
	{
		std::uint64_t wasted = 0;
		std::uint64_t widthLeft = w;
		for (std::size_t i = index; widthLeft > 0 && i < nodes.size(); ++i) {
			const std::uint64_t covered = std::min<std::uint64_t>(nodes[i].width, widthLeft);
			if (nodes[i].y < y)
				wasted += covered * (y - nodes[i].y);
			widthLeft -= covered;
		}
		return wasted;
	}

	/// @brief Finds the best placement of a @p w by @p h rectangle.
	/// @param heuristic Selection rule: `MinWaste` scores the lost area, anything else bottom-left.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param rotate Whether a 90-degree turn is allowed.
	/// @param binHeight Bin height in pixels.
	/// @return The best candidate, invalid when nothing fits.
	Candidate find(RectPackHeuristic heuristic, std::uint32_t w, std::uint32_t h, bool rotate,
				   std::uint32_t binHeight) const
	{
		Candidate best;
		const int turns = rotate ? 2 : 1;
		for (std::size_t i = 0; i < nodes.size(); ++i) {
			for (int turn = 0; turn < turns; ++turn) {
				const std::uint32_t ow = turn == 0 ? w : h;
				const std::uint32_t oh = turn == 0 ? h : w;
				std::uint32_t y = 0;
				if (!fits(i, ow, oh, binHeight, y))
					continue;
				Candidate candidate;
				candidate.valid = true;
				candidate.x = nodes[i].x;
				candidate.y = y;
				candidate.w = ow;
				candidate.h = oh;
				candidate.rotated = turn != 0;
				candidate.slot = static_cast<std::uint32_t>(i);
				if (heuristic == RectPackHeuristic::MinWaste) {
					candidate.score = { static_cast<std::int64_t>(wastedArea(i, ow, y)),
						static_cast<std::int64_t>(y) + oh };
				} else {
					candidate.score = { static_cast<std::int64_t>(y) + oh, nodes[i].x };
				}
				if (!best.valid || scoreBetter(candidate.score, best.score))
					best = candidate;
			}
		}
		return best;
	}

	/// @brief Spills the holes a placement bridges into the waste map.
	/// @param candidate Placement returned by @ref find.
	void spillHoles(const Candidate& candidate)
	{
		std::uint64_t widthLeft = candidate.w;
		for (std::size_t i = candidate.slot; widthLeft > 0 && i < nodes.size(); ++i) {
			const std::uint64_t covered = std::min<std::uint64_t>(nodes[i].width, widthLeft);
			if (nodes[i].y < candidate.y) {
				waste.free.push_back(Box { nodes[i].x, nodes[i].y,
					static_cast<std::uint32_t>(covered), candidate.y - nodes[i].y });
			}
			widthLeft -= covered;
		}
	}

	/// @brief Commits a candidate: raises the horizon under it and merges equal neighbours.
	/// @param candidate Placement returned by @ref find.
	void commit(const Candidate& candidate)
	{
		const std::uint64_t end = static_cast<std::uint64_t>(candidate.x) + candidate.w;
		const std::size_t index = candidate.slot;
		nodes.insert(nodes.begin() + static_cast<std::ptrdiff_t>(index),
					 SkylineNode { candidate.x, candidate.y + candidate.h, candidate.w });
		// Trim or drop the segments the new one covers.
		for (std::size_t i = index + 1; i < nodes.size();) {
			if (nodes[i].x >= end)
				break;
			const std::uint64_t nodeRight = static_cast<std::uint64_t>(nodes[i].x) + nodes[i].width;
			if (nodeRight <= end) {
				nodes.erase(nodes.begin() + static_cast<std::ptrdiff_t>(i));
				continue;
			}
			nodes[i].x = static_cast<std::uint32_t>(end);
			nodes[i].width = static_cast<std::uint32_t>(nodeRight - end);
			break;
		}
		// Equal-height neighbours describe one level.
		for (std::size_t i = 0; i + 1 < nodes.size();) {
			if (nodes[i].y == nodes[i + 1].y) {
				nodes[i].width += nodes[i + 1].width;
				nodes.erase(nodes.begin() + static_cast<std::ptrdiff_t>(i + 1));
				continue;
			}
			++i;
		}
	}
};

/// @brief Second-handle value marking a placement that came out of a waste map.
constexpr std::uint32_t WasteSlot = 0xFFFFFFFFu;

/// @brief One bin: the configured family's free space.
struct BinState {
	/// @brief Shelf free space (shelf family).
	ShelfState shelf;
	/// @brief Disjoint free rectangles (guillotine family).
	GuillotineFree guillotine;
	/// @brief Maximal free rectangles (maximal-rectangles family).
	MaxRectsState maxRects;
	/// @brief Skyline horizon (skyline family).
	SkylineState skyline;
	/// @brief True once a rectangle has been placed here.
	bool used = false;

	/// @brief Resets the family state to an empty bin of @p binWidth by @p binHeight.
	/// @param family Family the bin belongs to.
	/// @param binWidth Effective bin width (padding included).
	/// @param binHeight Effective bin height (padding included).
	void reset(RectPackFamily family, std::uint32_t binWidth, std::uint32_t binHeight)
	{
		switch (family) {
		case RectPackFamily::Shelf: shelf.reset(binWidth, binHeight); break;
		case RectPackFamily::Guillotine: guillotine.reset(Box { 0, 0, binWidth, binHeight }); break;
		case RectPackFamily::MaxRects: maxRects.reset(Box { 0, 0, binWidth, binHeight }); break;
		case RectPackFamily::Skyline: skyline.reset(binWidth); break;
		default: break;
		}
	}
};

/// @brief Compares two requests by the configured input order.
/// @param a First request.
/// @param b Second request.
/// @param rule Input order.
/// @return True when @p a sorts before @p b; both false on a tie.
bool sortBefore(glm::uvec2 a, glm::uvec2 b, RectPackSortRule rule) noexcept
{
	const std::uint32_t aShort = std::min(a.x, a.y);
	const std::uint32_t aLong = std::max(a.x, a.y);
	const std::uint32_t bShort = std::min(b.x, b.y);
	const std::uint32_t bLong = std::max(b.x, b.y);
	const std::uint64_t aArea = static_cast<std::uint64_t>(a.x) * a.y;
	const std::uint64_t bArea = static_cast<std::uint64_t>(b.x) * b.y;
	switch (rule) {
	case RectPackSortRule::AscArea: return aArea < bArea;
	case RectPackSortRule::DescArea: return aArea > bArea;
	case RectPackSortRule::AscShortSide: return aShort != bShort ? aShort < bShort : aLong < bLong;
	case RectPackSortRule::DescShortSide: return aShort != bShort ? aShort > bShort : aLong > bLong;
	case RectPackSortRule::AscLongSide: return aLong != bLong ? aLong < bLong : aShort < bShort;
	case RectPackSortRule::DescLongSide: return aLong != bLong ? aLong > bLong : aShort > bShort;
	case RectPackSortRule::AscPerimeter: return aShort + aLong < bShort + bLong;
	case RectPackSortRule::DescPerimeter: return aShort + aLong > bShort + bLong;
	case RectPackSortRule::AscDifference: return aLong - aShort < bLong - bShort;
	case RectPackSortRule::DescDifference: return aLong - aShort > bLong - bShort;
	// Ratios are compared by cross multiplication, so no float rounding can reorder a tie.
	case RectPackSortRule::AscRatio:
		return static_cast<std::uint64_t>(aShort) * bLong < static_cast<std::uint64_t>(bShort) * aLong;
	case RectPackSortRule::DescRatio:
		return static_cast<std::uint64_t>(aShort) * bLong > static_cast<std::uint64_t>(bShort) * aLong;
	default: return false;
	}
}

/// @brief The packing state: the bins and the configuration they share.
class Packer {
public:
	/// @brief Binds the configuration and the effective (padding-inflated) bin size.
	/// @param settings Family, heuristic, split rule, bin rule and improvements.
	/// @param binWidth Effective bin width.
	/// @param binHeight Effective bin height.
	Packer(const RectPackSettings& settings, std::uint32_t binWidth, std::uint32_t binHeight)
		: cfg_(settings), binWidth_(binWidth), binHeight_(binHeight)
	{
	}

	/// @brief Places one inflated rectangle according to the bin rule.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param binIndex Receives the bin it landed in.
	/// @param out Receives the placement.
	/// @return False when no bin - old or fresh - can hold it.
	bool place(std::uint32_t w, std::uint32_t h, std::size_t& binIndex, Candidate& out)
	{
		switch (cfg_.bin) {
		case RectPackBinRule::NextFit: {
			if (!bins_.empty()) {
				const Candidate candidate = findInBin(bins_.back(), w, h);
				if (candidate.valid) {
					commitInBin(bins_.back(), candidate);
					binIndex = bins_.size() - 1;
					out = candidate;
					return true;
				}
			}
			return placeInFreshBin(w, h, binIndex, out);
		}
		case RectPackBinRule::FirstFit: {
			for (std::size_t i = 0; i < bins_.size(); ++i) {
				const Candidate candidate = findInBin(bins_[i], w, h);
				if (!candidate.valid)
					continue;
				commitInBin(bins_[i], candidate);
				binIndex = i;
				out = candidate;
				return true;
			}
			return placeInFreshBin(w, h, binIndex, out);
		}
		case RectPackBinRule::BestFit: {
			bool found = false;
			std::size_t bestBin = 0;
			Candidate best;
			for (std::size_t i = 0; i < bins_.size(); ++i) {
				const Candidate candidate = findInBin(bins_[i], w, h);
				if (!candidate.valid)
					continue;
				if (!found || scoreBetter(candidate.score, best.score)) {
					found = true;
					best = candidate;
					bestBin = i;
				}
			}
			if (found) {
				commitInBin(bins_[bestBin], best);
				binIndex = bestBin;
				out = best;
				return true;
			}
			return placeInFreshBin(w, h, binIndex, out);
		}
		default: return false;
		}
	}

	/// @brief Places the globally best (rectangle, placement) pair of the pending set (`-GLOBAL`).
	/// @param inflated Inflated sizes, indexed by request index.
	/// @param pending Request indices still unplaced.
	/// @param requestIndex Receives the request that was placed.
	/// @param binIndex Receives the bin it landed in.
	/// @param out Receives the placement.
	/// @return False when no pending rectangle fits any bin, old or fresh.
	bool placeGlobal(const std::vector<glm::uvec2>& inflated, const std::vector<std::uint32_t>& pending,
					 std::uint32_t& requestIndex, std::size_t& binIndex, Candidate& out)
	{
		bool found = false;
		std::uint32_t bestRequest = 0;
		std::size_t bestBin = 0;
		Candidate best;
		for (const std::uint32_t request : pending) {
			const glm::uvec2 size = inflated[request];
			for (std::size_t b = 0; b < bins_.size(); ++b) {
				const Candidate candidate = findInBin(bins_[b], size.x, size.y);
				if (!candidate.valid)
					continue;
				if (!found || scoreBetter(candidate.score, best.score)) {
					found = true;
					best = candidate;
					bestBin = b;
					bestRequest = request;
				}
			}
		}
		if (found) {
			commitInBin(bins_[bestBin], best);
			requestIndex = bestRequest;
			binIndex = bestBin;
			out = best;
			return true;
		}
		// Nothing fits an existing bin: open a fresh one and take its best-scoring request.
		openBin();
		for (const std::uint32_t request : pending) {
			const glm::uvec2 size = inflated[request];
			const Candidate candidate = findInBin(bins_.back(), size.x, size.y);
			if (!candidate.valid)
				continue;
			if (!found || scoreBetter(candidate.score, best.score)) {
				found = true;
				best = candidate;
				bestRequest = request;
			}
		}
		if (!found) {
			bins_.pop_back();
			return false;
		}
		commitInBin(bins_.back(), best);
		requestIndex = bestRequest;
		binIndex = bins_.size() - 1;
		out = best;
		return true;
	}

	/// @brief Number of bins that hold at least one rectangle.
	/// @return The used bin count.
	std::size_t usedBinCount() const noexcept
	{
		std::size_t count = 0;
		for (const BinState& bin : bins_)
			count += bin.used ? 1u : 0u;
		return count;
	}

private:
	/// @brief True when the configured improvements include @p flag.
	/// @param flag Flag to test.
	/// @return True when the flag is on.
	bool improvement(RectPackImprovement flag) const noexcept
	{
		return hasRectPackImprovement(cfg_.improvements, flag);
	}

	/// @brief Finds the best placement a bin can offer, trying its waste map first.
	/// @param bin Bin to ask.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @return The best candidate, invalid when the bin is full.
	Candidate findInBin(const BinState& bin, std::uint32_t w, std::uint32_t h) const
	{
		if (improvement(RectPackImprovement::WasteMap)
			&& (cfg_.family == RectPackFamily::Shelf || cfg_.family == RectPackFamily::Skyline)) {
			const GuillotineFree& waste = cfg_.family == RectPackFamily::Shelf ? bin.shelf.waste : bin.skyline.waste;
			Candidate candidate = waste.find(RectPackHeuristic::BestShortSideFit, w, h, cfg_.rotate);
			if (candidate.valid) {
				candidate.slot2 = WasteSlot;
				return candidate;
			}
		}
		switch (cfg_.family) {
		case RectPackFamily::Shelf: return bin.shelf.find(cfg_.heuristic, w, h, cfg_.rotate);
		case RectPackFamily::Guillotine: return bin.guillotine.find(cfg_.heuristic, w, h, cfg_.rotate);
		case RectPackFamily::MaxRects:
			return bin.maxRects.find(cfg_.heuristic, w, h, cfg_.rotate, binWidth_, binHeight_);
		case RectPackFamily::Skyline: return bin.skyline.find(cfg_.heuristic, w, h, cfg_.rotate, binHeight_);
		default: return Candidate {};
		}
	}

	/// @brief Applies a candidate the finder returned.
	/// @param bin Bin the candidate came from.
	/// @param candidate Placement to apply.
	void commitInBin(BinState& bin, const Candidate& candidate)
	{
		bin.used = true;
		if (candidate.slot2 == WasteSlot) {
			// A waste map always runs the best-short-side-fit guillotine with this split; the
			// survey only tested the strongest guillotine configurations in that role.
			if (cfg_.family == RectPackFamily::Shelf)
				bin.shelf.waste.commit(candidate, RectPackSplitRule::ShorterLeftoverAxis, false);
			else
				bin.skyline.waste.commit(candidate, RectPackSplitRule::ShorterLeftoverAxis, false);
			return;
		}
		switch (cfg_.family) {
		case RectPackFamily::Shelf: bin.shelf.commit(candidate, improvement(RectPackImprovement::WasteMap)); break;
		case RectPackFamily::Guillotine:
			bin.guillotine.commit(candidate, cfg_.split, improvement(RectPackImprovement::RectangleMerge));
			break;
		case RectPackFamily::MaxRects: bin.maxRects.commit(candidate); break;
		case RectPackFamily::Skyline:
			if (improvement(RectPackImprovement::WasteMap))
				bin.skyline.spillHoles(candidate);
			bin.skyline.commit(candidate);
			break;
		default: break;
		}
	}

	/// @brief Appends an empty bin.
	void openBin()
	{
		bins_.emplace_back();
		bins_.back().reset(cfg_.family, binWidth_, binHeight_);
	}

	/// @brief Tries to place a rectangle into a freshly opened bin, dropping the bin on failure.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param binIndex Receives the bin index.
	/// @param out Receives the placement.
	/// @return False when even an empty bin cannot hold the rectangle.
	bool placeInFreshBin(std::uint32_t w, std::uint32_t h, std::size_t& binIndex, Candidate& out)
	{
		openBin();
		const Candidate candidate = findInBin(bins_.back(), w, h);
		if (!candidate.valid) {
			bins_.pop_back();
			return false;
		}
		commitInBin(bins_.back(), candidate);
		binIndex = bins_.size() - 1;
		out = candidate;
		return true;
	}

	/// @brief Configuration shared by every bin.
	RectPackSettings cfg_;
	/// @brief Effective bin width.
	std::uint32_t binWidth_ = 0;
	/// @brief Effective bin height.
	std::uint32_t binHeight_ = 0;
	/// @brief Bins in the order they were opened.
	std::vector<BinState> bins_;
};





/// @brief Records one placed rectangle in request vocabulary.
/// @param index Request index.
/// @param binIndex Bin the rectangle landed in.
/// @param candidate Placement in inflated packing space.
/// @param request Original request size.
/// @param placed Receives the record.
void recordPlacement(std::uint32_t index, std::size_t binIndex, const Candidate& candidate, glm::uvec2 request,
					 std::vector<RectPackPlacement>& placed)
{
	RectPackPlacement record;
	record.index = index;
	record.bin = static_cast<std::uint32_t>(binIndex);
	record.x = candidate.x;
	record.y = candidate.y;
	record.rotated = candidate.rotated;
	record.width = candidate.rotated ? request.y : request.x;
	record.height = candidate.rotated ? request.x : request.y;
	placed.push_back(record);
}

} // namespace

RectPackResult packRectangles(std::span<const glm::uvec2> sizes, const RectPackSettings& settings)
{
	RectPackResult result;
	if (sizes.empty() || settings.binWidth == 0)
		return result;

	const std::uint32_t gap = settings.gap;
	std::vector<glm::uvec2> inflated(sizes.size());
	std::uint64_t stackHeight = 0;
	for (std::size_t i = 0; i < sizes.size(); ++i) {
		inflated[i] = glm::uvec2(sizes[i].x + gap, sizes[i].y + gap);
		// A rotated rectangle can be as tall as its longer inflated side, so the strip limit
		// has to allow for that or a turned rectangle would be rejected by a fake ceiling.
		stackHeight += std::max(inflated[i].x, inflated[i].y);
	}
	const std::uint32_t effectiveWidth = settings.binWidth + gap;
	const std::uint32_t effectiveHeight = settings.binHeight != 0
		? settings.binHeight + gap
		: static_cast<std::uint32_t>(std::min<std::uint64_t>(stackHeight, 0xFFFFFFFFu));

	// The input order is a sort over request indices; the result is put back in request order.
	std::vector<std::uint32_t> order(sizes.size());
	std::iota(order.begin(), order.end(), 0u);
	if (settings.sort != RectPackSortRule::None) {
		const RectPackSortRule rule = settings.sort;
		std::stable_sort(order.begin(), order.end(), [&sizes, rule](std::uint32_t a, std::uint32_t b) {
			return sortBefore(sizes[a], sizes[b], rule);
		});
	}

	Packer packer(settings, effectiveWidth, effectiveHeight);
	std::vector<RectPackPlacement> placed;
	placed.reserve(sizes.size());
	if (!hasRectPackImprovement(settings.improvements, RectPackImprovement::Global)) {
		for (const std::uint32_t index : order) {
			std::size_t binIndex = 0;
			Candidate candidate;
			if (!packer.place(inflated[index].x, inflated[index].y, binIndex, candidate))
				continue;
			recordPlacement(index, binIndex, candidate, sizes[index], placed);
		}
	} else {
		// GLOBAL: order does not matter, every unplaced rectangle competes for every placement.
		std::vector<std::uint32_t> pending = order;
		while (!pending.empty()) {
			std::uint32_t requestIndex = 0;
			std::size_t binIndex = 0;
			Candidate candidate;
			if (!packer.placeGlobal(inflated, pending, requestIndex, binIndex, candidate))
				break;
			recordPlacement(requestIndex, binIndex, candidate, sizes[requestIndex], placed);
			pending.erase(std::find(pending.begin(), pending.end(), requestIndex));
		}
	}

	std::sort(placed.begin(), placed.end(), [](const RectPackPlacement& left, const RectPackPlacement& right) {
		return left.index < right.index;
	});
	for (const RectPackPlacement& placement : placed) {
		result.width = std::max(result.width, placement.x + placement.width);
		result.height = std::max(result.height, placement.y + placement.height);
		result.usedArea += static_cast<std::uint64_t>(placement.width) * placement.height;
	}
	result.binCount = static_cast<std::uint32_t>(packer.usedBinCount());
	result.complete = placed.size() == sizes.size();
	result.placements = std::move(placed);
	return result;
}

const char* rectPackFamilyName(RectPackFamily family) noexcept
{
	return nameAt(FamilyNames, static_cast<std::size_t>(family));
}

std::array<std::int64_t, 2> rectPackPlacementScore(RectPackHeuristic heuristic, std::uint32_t freeWidth,
	std::uint32_t freeHeight, std::uint32_t width, std::uint32_t height, std::uint32_t x,
	std::uint32_t y) noexcept
{
	const Score score = placementScore(heuristic, freeWidth, freeHeight, width, height, x, y);
	return { score.primary, score.secondary };
}

bool rectPackSplitIsHorizontal(std::uint32_t freeWidth, std::uint32_t freeHeight, std::uint32_t placedWidth,
	std::uint32_t placedHeight, RectPackSplitRule rule) noexcept
{
	if (placedWidth > freeWidth || placedHeight > freeHeight)
		return false;
	return splitHorizontally(Box { 0, 0, freeWidth, freeHeight }, placedWidth, placedHeight, rule);
}

const char* rectPackHeuristicName(RectPackHeuristic heuristic) noexcept
{
	return nameAt(HeuristicNames, static_cast<std::size_t>(heuristic));
}

const char* rectPackSplitRuleName(RectPackSplitRule rule) noexcept
{
	return nameAt(SplitNames, static_cast<std::size_t>(rule));
}

const char* rectPackBinRuleName(RectPackBinRule rule) noexcept
{
	return nameAt(BinNames, static_cast<std::size_t>(rule));
}

const char* rectPackSortRuleName(RectPackSortRule rule) noexcept
{
	return nameAt(SortNames, static_cast<std::size_t>(rule));
}

bool parseRectPackFamily(std::string_view name, RectPackFamily& family) noexcept
{
	std::size_t index = 0;
	if (!findName(FamilyNames, withoutDash(name), index))
		return false;
	family = static_cast<RectPackFamily>(index);
	return true;
}

bool parseRectPackHeuristic(std::string_view name, RectPackHeuristic& heuristic) noexcept
{
	std::size_t index = 0;
	if (!findName(HeuristicNames, withoutDash(name), index))
		return false;
	heuristic = static_cast<RectPackHeuristic>(index);
	return true;
}

bool parseRectPackSplitRule(std::string_view name, RectPackSplitRule& rule) noexcept
{
	std::size_t index = 0;
	if (!findName(SplitNames, withoutDash(name), index))
		return false;
	rule = static_cast<RectPackSplitRule>(index);
	return true;
}

bool parseRectPackBinRule(std::string_view name, RectPackBinRule& rule) noexcept
{
	std::size_t index = 0;
	if (!findName(BinNames, withoutDash(name), index))
		return false;
	rule = static_cast<RectPackBinRule>(index);
	return true;
}

bool parseRectPackSortRule(std::string_view name, RectPackSortRule& rule) noexcept
{
	std::size_t index = 0;
	if (!findName(SortNames, withoutDash(name), index))
		return false;
	rule = static_cast<RectPackSortRule>(index);
	return true;
}

RectPackSettings bestOnlineRectPack(std::uint32_t binWidth, std::uint32_t binHeight)
{
	RectPackSettings settings;
	settings.family = RectPackFamily::MaxRects;
	settings.heuristic = RectPackHeuristic::BestShortSideFit;
	settings.bin = RectPackBinRule::NextFit;
	settings.binWidth = binWidth;
	settings.binHeight = binHeight;
	return settings;
}

RectPackSettings bestOfflineRectPack(std::uint32_t binWidth, std::uint32_t binHeight)
{
	RectPackSettings settings = bestOnlineRectPack(binWidth, binHeight);
	settings.bin = RectPackBinRule::BestFit;
	settings.improvements = toRectPackImprovements(RectPackImprovement::Global);
	return settings;
}

RectPackSettings fastestRectPack(std::uint32_t binWidth, std::uint32_t binHeight)
{
	RectPackSettings settings;
	settings.family = RectPackFamily::Skyline;
	settings.heuristic = RectPackHeuristic::BottomLeft;
	settings.bin = RectPackBinRule::NextFit;
	settings.improvements = toRectPackImprovements(RectPackImprovement::WasteMap);
	settings.binWidth = binWidth;
	settings.binHeight = binHeight;
	return settings;
}

} // namespace Procedural
} // namespace Lotte
