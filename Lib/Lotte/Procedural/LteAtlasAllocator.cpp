#include "LteAtlasAllocator.hpp"
#include <algorithm>
#include <array>
#include <limits>

namespace Lotte {
namespace Procedural {

namespace {

/// @brief Names in the order of @ref AtlasAllocatorPolicy.
constexpr std::array<const char*, AtlasAllocatorPolicyCount> PolicyNames = { "guillotine", "guillotine_tree",
	"slab", "bucketed_shelf", "simple_shelf" };

/// @brief A rectangle in atlas pixels.
struct PixelRect {
	std::uint32_t x = 0;
	std::uint32_t y = 0;
	std::uint32_t w = 0;
	std::uint32_t h = 0;
};

/// @brief Rounds @p value up to the next multiple of @p alignment.
/// @param value Value to round.
/// @param alignment Alignment; one and below leave the value alone.
/// @return The rounded value, clamped to the 32-bit range.
std::uint32_t roundUp(std::uint32_t value, std::uint32_t alignment) noexcept
{
	if (alignment <= 1)
		return value;
	const std::uint64_t rounded = (static_cast<std::uint64_t>(value) + alignment - 1) / alignment * alignment;
	return static_cast<std::uint32_t>(std::min<std::uint64_t>(rounded, 0xFFFFFFFFu));
}

/// @brief True when @p value is a power of two.
/// @param value Value to test.
/// @return True for 1, 2, 4, ... .
bool isPowerOfTwo(std::uint32_t value) noexcept
{
	return value != 0 && (value & (value - 1)) == 0;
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

/// @brief A live allocation's bookkeeping.
struct Entry {
	/// @brief Handle handed to the caller.
	std::uint32_t id = 0;
	/// @brief Requested rectangle as handed to the caller.
	PixelRect requested;
	/// @brief Rectangle reserved for it, padding and alignment included.
	PixelRect reserved;
	/// @brief Policy-specific handles used to free it again.
	std::uint32_t slot = 0;
	std::uint32_t slot2 = 0;
};

/// @brief The free-rectangle list policy: a disjoint list plus a quadratic merge.
struct GuillotinePolicy {
	/// @brief Disjoint free rectangles.
	std::vector<PixelRect> freeRects;

	/// @brief Resets the list to the whole sheet.
	/// @param width Sheet width.
	/// @param height Sheet height.
	void reset(std::uint32_t width, std::uint32_t height)
	{
		freeRects.assign(1, PixelRect { 0, 0, width, height });
	}

	/// @brief Finds the best free rectangle for an inflated request.
	/// @param settings Guillotine heuristic and split rule.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param out Receives the placement.
	/// @param slot Receives the free rectangle index.
	/// @return False when nothing fits.
	bool allocate(const AtlasAllocatorSettings& settings, std::uint32_t w, std::uint32_t h, PixelRect& out,
				  std::uint32_t& slot)
	{
		bool found = false;
		Score best;
		std::uint32_t bestIndex = 0;
		PixelRect bestRect;
		for (std::size_t i = 0; i < freeRects.size(); ++i) {
			const PixelRect& f = freeRects[i];
			if (w > f.w || h > f.h)
				continue;
			const std::array<std::int64_t, 2> raw = rectPackPlacementScore(settings.guillotineHeuristic, f.w, f.h, w,
				h, f.x, f.y);
			const Score score { raw[0], raw[1] };
			if (found && !scoreBetter(score, best))
				continue;
			found = true;
			best = score;
			bestIndex = static_cast<std::uint32_t>(i);
			bestRect = PixelRect { f.x, f.y, w, h };
		}
		if (!found)
			return false;
		out = bestRect;
		slot = bestIndex;
		return true;
	}

	/// @brief Applies a placement: splits its free rectangle and keeps the remainders.
	/// @param settings Split rule.
	/// @param rect The placement @ref allocate returned.
	/// @param slot Free rectangle index @ref allocate returned.
	void commit(const AtlasAllocatorSettings& settings, const PixelRect& rect, std::uint32_t slot)
	{
		const PixelRect f = freeRects[slot];
		PixelRect beside;
		PixelRect above;
		if (rectPackSplitIsHorizontal(f.w, f.h, rect.w, rect.h, settings.guillotineSplit)) {
			beside = PixelRect { f.x + rect.w, f.y, f.w - rect.w, rect.h };
			above = PixelRect { f.x, f.y + rect.h, f.w, f.h - rect.h };
		} else {
			beside = PixelRect { f.x + rect.w, f.y, f.w - rect.w, f.h };
			above = PixelRect { f.x, f.y + rect.h, rect.w, f.h - rect.h };
		}
		freeRects.erase(freeRects.begin() + static_cast<std::ptrdiff_t>(slot));
		if (beside.w != 0 && beside.h != 0)
			freeRects.push_back(beside);
		if (above.w != 0 && above.h != 0)
			freeRects.push_back(above);
	}

	/// @brief Returns a reserved rectangle and merges every neighbouring pair.
	/// @param rect Reserved rectangle to release.
	void release(const PixelRect& rect)
	{
		freeRects.push_back(rect);
		mergeFreeRects();
	}

	/// @brief Merges free rectangles whose union is a rectangle until none is left.
	void mergeFreeRects()
	{
		bool merged = true;
		while (merged) {
			merged = false;
			for (std::size_t i = 0; i < freeRects.size() && !merged; ++i) {
				for (std::size_t j = i + 1; j < freeRects.size(); ++j) {
					PixelRect unionRect;
					if (!mergePair(freeRects[i], freeRects[j], unionRect))
						continue;
					freeRects[i] = unionRect;
					freeRects.erase(freeRects.begin() + static_cast<std::ptrdiff_t>(j));
					merged = true;
					break;
				}
			}
		}
	}

	/// @brief Tries to merge two free rectangles into one.
	/// @param a First rectangle.
	/// @param b Second rectangle.
	/// @param merged Receives the union.
	/// @return True when the union is a rectangle.
	static bool mergePair(const PixelRect& a, const PixelRect& b, PixelRect& merged) noexcept
	{
		const std::uint64_t aRight = static_cast<std::uint64_t>(a.x) + a.w;
		const std::uint64_t aBottom = static_cast<std::uint64_t>(a.y) + a.h;
		const std::uint64_t bRight = static_cast<std::uint64_t>(b.x) + b.w;
		const std::uint64_t bBottom = static_cast<std::uint64_t>(b.y) + b.h;
		if (a.x == b.x && a.w == b.w && (aBottom == b.y || bBottom == a.y)) {
			const std::uint32_t top = std::min(a.y, b.y);
			merged = PixelRect { a.x, top, a.w, static_cast<std::uint32_t>(std::max(aBottom, bBottom) - top) };
			return true;
		}
		if (a.y == b.y && a.h == b.h && (aRight == b.x || bRight == a.x)) {
			const std::uint32_t left = std::min(a.x, b.x);
			merged = PixelRect { left, a.y, static_cast<std::uint32_t>(std::max(aRight, bRight) - left), a.h };
			return true;
		}
		return false;
	}

};

/// @brief One node of the split history: either a free or busy leaf, or an internal split.
struct SplitNode {
	/// @brief The rectangle this node covers; for an internal node, the union of its children.
	PixelRect rect;
	/// @brief Child indices; -1 on a leaf.
	int child[2] = { -1, -1 };
	/// @brief Parent index; -1 at the root.
	int parent = -1;
	/// @brief True when the node has no children.
	bool leaf = true;
	/// @brief True when a leaf is free to allocate from.
	bool free = true;
};

/// @brief The guillotine tree policy: the split history kept so merging is constant time.
struct GuillotineTreePolicy {
	/// @brief Every node ever created; dead nodes are marked not-leaf and never visited.
	std::vector<SplitNode> nodes;

	/// @brief Resets the tree to a single free root.
	/// @param width Sheet width.
	/// @param height Sheet height.
	void reset(std::uint32_t width, std::uint32_t height)
	{
		nodes.clear();
		SplitNode root;
		root.rect = PixelRect { 0, 0, width, height };
		nodes.push_back(root);
	}

	/// @brief Appends a leaf over @p rect and returns its index.
	/// @param rect Leaf rectangle.
	/// @return The new node's index.
	int makeLeaf(const PixelRect& rect)
	{
		SplitNode node;
		node.rect = rect;
		nodes.push_back(node);
		return static_cast<int>(nodes.size()) - 1;
	}

	/// @brief Finds the best free leaf and splits it down to the requested rectangle.
	/// @param settings Guillotine heuristic.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param out Receives the placement.
	/// @param leafIndex Receives the busy leaf that now holds the allocation.
	/// @return False when no leaf is large enough.
	bool allocate(const AtlasAllocatorSettings& settings, std::uint32_t w, std::uint32_t h, PixelRect& out,
				  std::uint32_t& leafIndex)
	{
		bool found = false;
		Score best;
		std::size_t bestIndex = 0;
		for (std::size_t i = 0; i < nodes.size(); ++i) {
			const SplitNode& node = nodes[i];
			if (!node.leaf || !node.free)
				continue;
			if (w > node.rect.w || h > node.rect.h)
				continue;
			const std::array<std::int64_t, 2> raw = rectPackPlacementScore(settings.guillotineHeuristic, node.rect.w,
				node.rect.h, w, h, node.rect.x, node.rect.y);
			const Score score { raw[0], raw[1] };
			if (found && !scoreBetter(score, best))
				continue;
			found = true;
			best = score;
			bestIndex = i;
		}
		if (!found)
			return false;

		const int root = static_cast<int>(bestIndex);
		const PixelRect r = nodes[bestIndex].rect;
		out = PixelRect { r.x, r.y, w, h };
		if (w == r.w && h == r.h) {
			// The leaf is exactly the request.
			nodes[bestIndex].free = false;
			leafIndex = bestIndex;
			return true;
		}
		nodes[bestIndex].leaf = false;
		nodes[bestIndex].free = false;
		const auto attach = [this, root](int first, int second) {
			nodes[root].child[0] = first;
			nodes[root].child[1] = second;
			nodes[first].parent = root;
			nodes[second].parent = root;
		};
		if (w == r.w) {
			// Horizontal cut: the allocation and the strip above it.
			const int alloc = makeLeaf(out);
			attach(alloc, makeLeaf(PixelRect { r.x, r.y + h, r.w, r.h - h }));
			nodes[alloc].free = false;
			leafIndex = static_cast<std::uint32_t>(alloc);
		} else if (h == r.h) {
			// Vertical cut: the allocation and the strip beside it.
			const int alloc = makeLeaf(out);
			attach(alloc, makeLeaf(PixelRect { r.x + w, r.y, r.w - w, r.h }));
			nodes[alloc].free = false;
			leafIndex = static_cast<std::uint32_t>(alloc);
		} else {
			// Both remainders: cut vertically, then split the left part horizontally.
			const int left = makeLeaf(PixelRect { r.x, r.y, w, r.h });
			attach(left, makeLeaf(PixelRect { r.x + w, r.y, r.w - w, r.h }));
			nodes[left].leaf = false;
			nodes[left].free = false;
			const int alloc = makeLeaf(out);
			const int top = makeLeaf(PixelRect { r.x, r.y + h, w, r.h - h });
			nodes[left].child[0] = alloc;
			nodes[left].child[1] = top;
			nodes[alloc].parent = left;
			nodes[top].parent = left;
			nodes[alloc].free = false;
			leafIndex = static_cast<std::uint32_t>(alloc);
		}
		return true;
	}

	/// @brief Frees a busy leaf and collapses every parent whose two children are free leaves.
	/// @param leafIndex Leaf that @ref allocate returned.
	void release(std::uint32_t leafIndex)
	{
		nodes[leafIndex].free = true;
		int index = static_cast<int>(leafIndex);
		while (nodes[index].parent >= 0) {
			const int parent = nodes[index].parent;
			const int sibling = nodes[parent].child[0] == index ? nodes[parent].child[1] : nodes[parent].child[0];
			if (sibling < 0 || !nodes[index].leaf || !nodes[sibling].leaf || !nodes[index].free || !nodes[sibling].free)
				break;
			nodes[index].leaf = false;
			nodes[sibling].leaf = false;
			nodes[parent].leaf = true;
			nodes[parent].free = true;
			nodes[parent].child[0] = -1;
			nodes[parent].child[1] = -1;
			index = parent;
		}
	}
};

/// @brief One square region of the slab policy.
struct SlabRegion {
	/// @brief True once a slab size was chosen for the region.
	bool assigned = false;
	/// @brief Slab width and height in pixels.
	std::uint32_t slabW = 0;
	std::uint32_t slabH = 0;
	/// @brief Grid of slabs inside the region.
	std::uint32_t cols = 0;
	std::uint32_t rows = 0;
	/// @brief One flag per slab cell; 1 when live.
	std::vector<std::uint8_t> used;
	/// @brief Number of live cells.
	std::uint32_t liveCount = 0;
};

/// @brief The slab policy: fixed slabs inside square regions, one slab size per region.
struct SlabPolicy {
	/// @brief Region edge length in pixels.
	std::uint32_t regionSize = 512;
	/// @brief Region grid of the atlas.
	std::uint32_t columns = 0;
	std::uint32_t rows = 0;
	/// @brief Regions in row-major order.
	std::vector<SlabRegion> regions;
	/// @brief Candidate slab shapes, smallest area first.
	std::vector<glm::uvec2> slabs;

	/// @brief Resets the region grid and the slab list.
	/// @param settings Region size and custom slab list.
	/// @param width Sheet width.
	/// @param height Sheet height.
	void reset(const AtlasAllocatorSettings& settings, std::uint32_t width, std::uint32_t height)
	{
		regionSize = std::max<std::uint32_t>(1, settings.regionSize);
		columns = std::max<std::uint32_t>(1, (width + regionSize - 1) / regionSize);
		rows = std::max<std::uint32_t>(1, (height + regionSize - 1) / regionSize);
		regions.assign(static_cast<std::size_t>(columns) * rows, SlabRegion {});
		slabs = settings.slabs.empty() ? defaultAtlasSlabs() : settings.slabs;
		// A slab has to tile the region exactly, or the grid arithmetic in allocate() would leave
		// slivers; the list is filtered and ordered smallest area first so "smallest that fits" is
		// a single pass.
		slabs.erase(std::remove_if(slabs.begin(), slabs.end(), [this](const glm::uvec2& slab) {
			return slab.x == 0 || slab.y == 0 || regionSize % slab.x != 0 || regionSize % slab.y != 0;
		}), slabs.end());
		std::stable_sort(slabs.begin(), slabs.end(), [](const glm::uvec2& a, const glm::uvec2& b) {
			return static_cast<std::uint64_t>(a.x) * a.y < static_cast<std::uint64_t>(b.x) * b.y;
		});
	}

	/// @brief Origin of a region.
	/// @param index Region index.
	/// @return The region's top-left corner in pixels.
	PixelRect regionOrigin(std::uint32_t index) const noexcept
	{
		return PixelRect { (index % columns) * regionSize, (index / columns) * regionSize, regionSize, regionSize };
	}

	/// @brief Reserves a slab cell for an inflated request.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param out Receives the cell origin and the request size.
	/// @param regionIndex Receives the region index.
	/// @param cellIndex Receives the cell index inside the region.
	/// @param sheetWidth Sheet width.
	/// @param sheetHeight Sheet height.
	/// @return False when no region of a fitting slab has a free cell.
	bool allocate(std::uint32_t w, std::uint32_t h, PixelRect& out, std::uint32_t& regionIndex,
				  std::uint32_t& cellIndex, std::uint32_t sheetWidth, std::uint32_t sheetHeight)
	{
		bool found = false;
		std::uint64_t bestArea = 0;
		std::uint32_t bestIndex = 0;
		for (std::size_t i = 0; i < regions.size(); ++i) {
			const SlabRegion& region = regions[i];
			if (!region.assigned || region.slabW < w || region.slabH < h)
				continue;
			if (region.liveCount >= region.cols * region.rows)
				continue;
			const std::uint64_t area = static_cast<std::uint64_t>(region.slabW) * region.slabH;
			if (found && area >= bestArea)
				continue;
			found = true;
			bestArea = area;
			bestIndex = static_cast<std::uint32_t>(i);
		}
		if (!found) {
			// Assign the first free region the smallest slab that fits it.
			const glm::uvec2* chosen = nullptr;
			for (const glm::uvec2& slab : slabs) {
				if (slab.x >= w && slab.y >= h) {
					chosen = &slab;
					break;
				}
			}
			if (!chosen)
				return false;
			for (std::size_t i = 0; i < regions.size(); ++i) {
				if (regions[i].assigned)
					continue;
				const PixelRect origin = regionOrigin(static_cast<std::uint32_t>(i));
				SlabRegion& region = regions[i];
				region.assigned = true;
				region.slabW = chosen->x;
				region.slabH = chosen->y;
				const std::uint32_t availableW = std::min(regionSize, sheetWidth - origin.x);
				const std::uint32_t availableH = std::min(regionSize, sheetHeight - origin.y);
				region.cols = availableW / region.slabW;
				region.rows = availableH / region.slabH;
				region.used.assign(static_cast<std::size_t>(region.cols) * region.rows, 0);
				region.liveCount = 0;
				bestIndex = static_cast<std::uint32_t>(i);
				found = region.cols != 0 && region.rows != 0;
				break;
			}
			if (!found)
				return false;
		}
		SlabRegion& region = regions[bestIndex];
		const auto freeCell = std::find(region.used.begin(), region.used.end(), std::uint8_t(0));
		if (freeCell == region.used.end())
			return false;
		const std::uint32_t cell = static_cast<std::uint32_t>(freeCell - region.used.begin());
		*freeCell = 1;
		++region.liveCount;
		const PixelRect origin = regionOrigin(bestIndex);
		out = PixelRect { origin.x + (cell % region.cols) * region.slabW,
			origin.y + (cell / region.cols) * region.slabH, w, h };
		regionIndex = bestIndex;
		cellIndex = cell;
		return true;
	}

	/// @brief Frees one slab cell.
	/// @param regionIndex Region index @ref allocate returned.
	/// @param cellIndex Cell index @ref allocate returned.
	void release(std::uint32_t regionIndex, std::uint32_t cellIndex)
	{
		SlabRegion& region = regions[regionIndex];
		if (cellIndex >= region.used.size() || region.used[cellIndex] == 0)
			return;
		region.used[cellIndex] = 0;
		--region.liveCount;
	}
};

/// @brief One item placed on a simple shelf, in column-local coordinates.
struct ShelfSlot {
	/// @brief Left edge inside the column.
	std::uint32_t x = 0;
	/// @brief Width in pixels.
	std::uint32_t w = 0;
};

/// @brief One shelf of the simple shelf policy; only live shelves are kept.
struct SimpleShelfRow {
	/// @brief Stable handle; row indices shift when a shelf empties, ids do not.
	std::uint32_t id = 0;
	/// @brief Top edge of the shelf.
	std::uint32_t y = 0;
	/// @brief Shelf height in pixels.
	std::uint32_t height = 0;
	/// @brief Items on the shelf, sorted by @ref ShelfSlot::x.
	std::vector<ShelfSlot> items;
};

/// @brief One vertical column of the simple shelf policy.
struct ShelfColumn {
	/// @brief Shelves in this column, sorted by y.
	std::vector<SimpleShelfRow> rows;
};

/// @brief The simple shelf policy: eager per-item allocation, shelves merged anywhere.
struct SimpleShelfPolicy {
	/// @brief Column count.
	std::uint32_t columns = 1;
	/// @brief Column width in pixels.
	std::uint32_t columnWidth = 0;
	/// @brief Shelf run length in pixels.
	std::uint32_t runWidth = 0;
	/// @brief Shelf stack height in pixels.
	std::uint32_t runHeight = 0;
	/// @brief Columns in left-to-right order.
	std::vector<ShelfColumn> columnData;
	/// @brief Next shelf id.
	std::uint32_t nextRowId = 1;

	/// @brief Resets the columns.
	/// @param settings Column count and waste limit.
	/// @param width Run length in pixels.
	/// @param height Stack height in pixels.
	void reset(const AtlasAllocatorSettings& settings, std::uint32_t width, std::uint32_t height)
	{
		runWidth = width;
		runHeight = height;
		columns = std::max<std::uint32_t>(1, settings.columns);
		columnWidth = std::max<std::uint32_t>(1, width / columns);
		columnData.assign(columns, ShelfColumn {});
		nextRowId = 1;
	}

	/// @brief Left edge of a column.
	/// @param column Column index.
	/// @return The column's x in run coordinates.
	std::uint32_t columnX(std::uint32_t column) const noexcept { return column * columnWidth; }

	/// @brief Width of a column; the last one takes the remainder.
	/// @param column Column index.
	/// @return The column width in pixels.
	std::uint32_t columnWidthAt(std::uint32_t column) const noexcept
	{
		return column + 1 == columns ? runWidth - column * columnWidth : columnWidth;
	}

	/// @brief Finds the leftmost free gap of @p w pixels on a shelf.
	/// @param row Shelf to search.
	/// @param width Column width in pixels.
	/// @param w Requested width.
	/// @param x Receives the gap's left edge.
	/// @return True when a gap of at least @p w exists.
	static bool findGap(const SimpleShelfRow& row, std::uint32_t width, std::uint32_t w, std::uint32_t& x) noexcept
	{
		std::uint32_t cursor = 0;
		for (const ShelfSlot& item : row.items) {
			if (item.x >= cursor && item.x - cursor >= w) {
				x = cursor;
				return true;
			}
			cursor = std::max(cursor, item.x + item.w);
		}
		if (width >= cursor && width - cursor >= w) {
			x = cursor;
			return true;
		}
		return false;
	}

	/// @brief Inserts an item into a shelf, keeping the items sorted by x.
	/// @param row Shelf to edit.
	/// @param x Left edge in column-local coordinates.
	/// @param w Width in pixels.
	static void insertItem(SimpleShelfRow& row, std::uint32_t x, std::uint32_t w)
	{
		const ShelfSlot slot { x, w };
		const auto at = std::lower_bound(row.items.begin(), row.items.end(), x,
			[](const ShelfSlot& item, std::uint32_t value) { return item.x < value; });
		row.items.insert(at, slot);
	}

	/// @brief Finds the smallest free vertical gap of a column that is at least @p h tall.
	/// @param column Column to search.
	/// @param h Requested height.
	/// @param y Receives the gap's top edge.
	/// @param length Receives the gap's length.
	/// @return True when a tall enough gap exists.
	bool smallestColumnGap(const ShelfColumn& column, std::uint32_t h, std::uint32_t& y,
						   std::uint32_t& length) const noexcept
	{
		std::uint32_t cursor = 0;
		bool found = false;
		std::uint32_t bestStart = 0;
		std::uint32_t bestLength = 0;
		const auto consider = [&](std::uint32_t start, std::uint32_t gap) {
			if (gap < h)
				return;
			if (found && gap >= bestLength)
				return;
			found = true;
			bestStart = start;
			bestLength = gap;
		};
		for (const SimpleShelfRow& row : column.rows) {
			if (row.y > cursor)
				consider(cursor, row.y - cursor);
			cursor = std::max(cursor, row.y + row.height);
		}
		if (runHeight > cursor)
			consider(cursor, runHeight - cursor);
		if (!found)
			return false;
		y = bestStart;
		length = bestLength;
		return true;
	}

	/// @brief Reserves a rectangle in run coordinates.
	/// @param settings Waste limit and column count.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param out Receives the placement.
	/// @param slotColumn Receives the column index.
	/// @param slotRow Receives the shelf id.
	/// @return False when no shelf or column gap can hold the request.
	bool allocate(const AtlasAllocatorSettings& settings, std::uint32_t w, std::uint32_t h, PixelRect& out,
				  std::uint32_t& slotColumn, std::uint32_t& slotRow)
	{
		bool found = false;
		std::uint32_t bestWaste = 0;
		std::uint32_t bestColumn = 0;
		std::size_t bestRow = 0;
		std::uint32_t bestX = 0;
		for (std::uint32_t column = 0; column < columns; ++column) {
			const ShelfColumn& data = columnData[column];
			const std::uint32_t width = columnWidthAt(column);
			for (std::size_t r = 0; r < data.rows.size(); ++r) {
				const SimpleShelfRow& row = data.rows[r];
				if (row.height < h)
					continue;
				const std::uint32_t waste = row.height - h;
				if (settings.maxShelfWaste != 0 && waste > settings.maxShelfWaste)
					continue;
				if (found && waste >= bestWaste)
					continue;
				std::uint32_t x = 0;
				if (!findGap(row, width, w, x))
					continue;
				found = true;
				bestWaste = waste;
				bestColumn = column;
				bestRow = r;
				bestX = x;
			}
		}
		if (found) {
			SimpleShelfRow& row = columnData[bestColumn].rows[bestRow];
			insertItem(row, bestX, w);
			out = PixelRect { columnX(bestColumn) + bestX, row.y, w, h };
			slotColumn = bestColumn;
			slotRow = row.id;
			return true;
		}
		// No shelf fits: open one in the column with the least used height, so shelves spread
		// across the columns instead of stacking every one of them in the first column.
		bool haveShelf = false;
		std::uint32_t bestBottom = 0;
		std::uint32_t shelfColumn = 0;
		std::uint32_t shelfY = 0;
		for (std::uint32_t column = 0; column < columns; ++column) {
			std::uint32_t y = 0;
			std::uint32_t length = 0;
			if (!smallestColumnGap(columnData[column], h, y, length))
				continue;
			std::uint32_t bottom = 0;
			for (const SimpleShelfRow& row : columnData[column].rows)
				bottom = std::max(bottom, row.y + row.height);
			if (haveShelf && bottom >= bestBottom)
				continue;
			haveShelf = true;
			bestBottom = bottom;
			shelfColumn = column;
			shelfY = y;
		}
		if (!haveShelf)
			return false;
		SimpleShelfRow row;
		row.id = nextRowId++;
		row.y = shelfY;
		row.height = h;
		row.items.push_back(ShelfSlot { 0, w });
		auto& rows = columnData[shelfColumn].rows;
		const auto at = std::lower_bound(rows.begin(), rows.end(), shelfY,
			[](const SimpleShelfRow& existing, std::uint32_t value) { return existing.y < value; });
		const std::uint32_t shelfId = row.id;
		rows.insert(at, std::move(row));
		out = PixelRect { columnX(shelfColumn), shelfY, w, h };
		slotColumn = shelfColumn;
		slotRow = shelfId;
		return true;
	}

	/// @brief Frees the item at @p x on a shelf and drops an emptied shelf.
	/// @param columnIndex Column that holds the shelf.
	/// @param rowId Shelf id that @ref allocate returned.
	/// @param x Left edge of the item in run coordinates.
	void release(std::uint32_t columnIndex, std::uint32_t rowId, std::uint32_t x)
	{
		if (columnIndex >= columnData.size())
			return;
		auto& rows = columnData[columnIndex].rows;
		for (auto it = rows.begin(); it != rows.end(); ++it) {
			if (it->id != rowId)
				continue;
			const std::uint32_t localX = x - columnX(columnIndex);
			const auto item = std::find_if(it->items.begin(), it->items.end(),
				[localX](const ShelfSlot& slot) { return slot.x == localX; });
			if (item != it->items.end())
				it->items.erase(item);
			if (it->items.empty())
				rows.erase(it);
			return;
		}
	}

};

/// @brief One bucket of the bucketed shelf policy: a bump allocator that frees as a whole.
struct Bucket {
	/// @brief Left edge of the bucket in run coordinates.
	std::uint32_t startX = 0;
	/// @brief Next free left edge; equal to @ref startX when the bucket is empty.
	std::uint32_t cursorX = 0;
	/// @brief Number of live items; the bucket resets when it reaches zero.
	std::uint32_t liveCount = 0;
};

/// @brief One shelf of the bucketed shelf policy.
struct BucketShelf {
	/// @brief Top edge of the shelf.
	std::uint32_t y = 0;
	/// @brief Shelf height in pixels; zero on a squashed shelf.
	std::uint32_t height = 0;
	/// @brief True when the shelf was removed or squashed into an earlier one.
	bool dead = false;
	/// @brief Column the next bucket is created in.
	std::uint32_t nextColumn = 0;
	/// @brief Buckets of the shelf, in creation order.
	std::vector<Bucket> buckets;

	/// @brief True when no bucket holds a live item.
	bool empty() const noexcept
	{
		for (const Bucket& bucket : buckets) {
			if (bucket.liveCount != 0)
				return false;
		}
		return true;
	}
};

/// @brief The bucketed shelf policy: shelves of bump-allocated buckets, freed per bucket.
struct BucketedShelfPolicy {
	/// @brief Shelf run length in pixels.
	std::uint32_t runWidth = 0;
	/// @brief Shelf stack height in pixels.
	std::uint32_t runHeight = 0;
	/// @brief Bucket width in pixels.
	std::uint32_t bucketWidth = 0;
	/// @brief Shelves in creation order; dead shelves stay so indices remain stable.
	std::vector<BucketShelf> shelves;

	/// @brief Resets the shelf list and the bucket width.
	/// @param settings Column count and explicit bucket width.
	/// @param width Run length in pixels.
	/// @param height Stack height in pixels.
	void reset(const AtlasAllocatorSettings& settings, std::uint32_t width, std::uint32_t height)
	{
		runWidth = width;
		runHeight = height;
		const std::uint32_t columns = std::max<std::uint32_t>(1, settings.columns);
		bucketWidth = settings.bucketWidth != 0 ? settings.bucketWidth : std::max<std::uint32_t>(1, width / columns);
		shelves.clear();
	}

	/// @brief Bottom edge of the lowest free space above every live shelf.
	/// @return The y a new shelf would start at.
	std::uint32_t bottom() const noexcept
	{
		std::uint32_t y = 0;
		for (const BucketShelf& shelf : shelves) {
			if (!shelf.dead)
				y = std::max(y, shelf.y + shelf.height);
		}
		return y;
	}

	/// @brief Places an item if an existing shelf or a fresh one can hold it.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param out Receives the placement.
	/// @param shelfIndex Receives the shelf index.
	/// @param bucketIndex Receives the bucket index.
	/// @return False when neither an existing shelf nor a new one has room.
	bool tryPlace(std::uint32_t w, std::uint32_t h, PixelRect& out, std::uint32_t& shelfIndex,
				  std::uint32_t& bucketIndex)
	{
		bool found = false;
		std::uint32_t bestWaste = 0;
		std::uint32_t bestShelf = 0;
		std::uint32_t bestBucket = 0;
		bool bestNewBucket = false;
		for (std::size_t i = 0; i < shelves.size(); ++i) {
			const BucketShelf& shelf = shelves[i];
			if (shelf.dead || shelf.height < h)
				continue;
			const std::uint32_t waste = shelf.height - h;
			if (found && waste >= bestWaste)
				continue;
			std::int32_t bucket = -1;
			for (std::size_t b = 0; b < shelf.buckets.size(); ++b) {
				const Bucket& candidate = shelf.buckets[b];
				if (candidate.cursorX - candidate.startX + w <= bucketWidth) {
					bucket = static_cast<std::int32_t>(b);
					break;
				}
			}
			bool newBucket = false;
			if (bucket < 0) {
				if (static_cast<std::uint64_t>(shelf.nextColumn) * bucketWidth + w > runWidth)
					continue;
				newBucket = true;
			}
			found = true;
			bestWaste = waste;
			bestShelf = static_cast<std::uint32_t>(i);
			bestBucket = bucket < 0 ? 0 : static_cast<std::uint32_t>(bucket);
			bestNewBucket = newBucket;
		}
		if (!found)
			return false;
		BucketShelf& shelf = shelves[bestShelf];
		if (bestNewBucket) {
			Bucket bucket;
			bucket.startX = shelf.nextColumn * bucketWidth;
			bucket.cursorX = bucket.startX + w;
			bucket.liveCount = 1;
			shelf.buckets.push_back(bucket);
			++shelf.nextColumn;
			out = PixelRect { bucket.startX, shelf.y, w, h };
			shelfIndex = bestShelf;
			bucketIndex = static_cast<std::uint32_t>(shelf.buckets.size() - 1);
			return true;
		}
		Bucket& bucket = shelf.buckets[bestBucket];
		out = PixelRect { bucket.cursorX, shelf.y, w, h };
		bucket.cursorX += w;
		++bucket.liveCount;
		shelfIndex = bestShelf;
		bucketIndex = bestBucket;
		return true;
	}

	/// @brief Merges a run of empty shelves into one tall enough for a request.
	/// @param h Height the merged shelf has to hold.
	/// @return True when a run was merged.
	bool mergeEmptyShelves(std::uint32_t h)
	{
		for (std::size_t i = 0; i < shelves.size(); ++i) {
			if (shelves[i].dead || !shelves[i].empty())
				continue;
			std::size_t end = i;
			std::uint32_t top = shelves[i].y + shelves[i].height;
			std::uint32_t span = shelves[i].height;
			while (end + 1 < shelves.size() && !shelves[end + 1].dead && shelves[end + 1].empty()
				&& shelves[end + 1].y == top) {
				++end;
				top = shelves[end].y + shelves[end].height;
				span = top - shelves[i].y;
			}
			if (span < h)
				continue;
			shelves[i].height = span;
			shelves[i].buckets.clear();
			shelves[i].nextColumn = 0;
			for (std::size_t k = i + 1; k <= end; ++k) {
				shelves[k].dead = true;
				shelves[k].height = 0;
				shelves[k].buckets.clear();
				shelves[k].nextColumn = 0;
			}
			return true;
		}
		return false;
	}

	/// @brief Opens a fresh shelf for an item no existing shelf can hold.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param out Receives the placement.
	/// @param shelfIndex Receives the shelf index.
	/// @param bucketIndex Receives the bucket index.
	/// @return False when the sheet has no room for another shelf of that height.
	bool openShelf(std::uint32_t w, std::uint32_t h, PixelRect& out, std::uint32_t& shelfIndex,
				   std::uint32_t& bucketIndex)
	{
		const std::uint32_t y = bottom();
		if (w > bucketWidth || static_cast<std::uint64_t>(y) + h > runHeight)
			return false;
		BucketShelf shelf;
		shelf.y = y;
		shelf.height = h;
		shelf.nextColumn = 1;
		Bucket bucket;
		bucket.startX = 0;
		bucket.cursorX = w;
		bucket.liveCount = 1;
		shelf.buckets.push_back(bucket);
		shelves.push_back(std::move(shelf));
		out = PixelRect { 0, y, w, h };
		shelfIndex = static_cast<std::uint32_t>(shelves.size() - 1);
		bucketIndex = 0;
		return true;
	}

	/// @brief Reserves space: an existing shelf first, then a merged run of empty shelves, then
	///        a fresh shelf.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param out Receives the placement.
	/// @param shelfIndex Receives the shelf index.
	/// @param bucketIndex Receives the bucket index.
	/// @return False when the shelf cannot hold the request.
	bool allocate(std::uint32_t w, std::uint32_t h, PixelRect& out, std::uint32_t& shelfIndex,
				  std::uint32_t& bucketIndex)
	{
		if (tryPlace(w, h, out, shelfIndex, bucketIndex))
			return true;
		if (mergeEmptyShelves(h) && tryPlace(w, h, out, shelfIndex, bucketIndex))
			return true;
		return openShelf(w, h, out, shelfIndex, bucketIndex);
	}

	/// @brief Frees one item; the bucket resets when its last item leaves, and an emptied top
	///        shelf is dropped.
	/// @param shelfIndex Shelf index @ref allocate returned.
	/// @param bucketIndex Bucket index @ref allocate returned.
	void release(std::uint32_t shelfIndex, std::uint32_t bucketIndex)
	{
		if (shelfIndex >= shelves.size())
			return;
		BucketShelf& shelf = shelves[shelfIndex];
		if (bucketIndex < shelf.buckets.size()) {
			Bucket& bucket = shelf.buckets[bucketIndex];
			if (bucket.liveCount > 0) {
				--bucket.liveCount;
				if (bucket.liveCount == 0)
					bucket.cursorX = bucket.startX;
			}
		}
		if (!shelf.empty())
			return;
		// Only the top-most live shelf leaves: an empty shelf in the middle is merged, not removed.
		std::size_t topMost = shelves.size();
		for (std::size_t i = shelves.size(); i-- > 0;) {
			if (!shelves[i].dead) {
				topMost = i;
				break;
			}
		}
		if (topMost == shelfIndex) {
			shelf.dead = true;
			shelf.height = 0;
			shelf.buckets.clear();
			shelf.nextColumn = 0;
		}
	}
};

} // namespace

/// @brief The allocator's state: one struct per policy plus the live-allocation table.
struct AtlasAllocator::Impl {
	/// @brief Configuration the allocator was built with.
	AtlasAllocatorSettings cfg;
	/// @brief Free-rectangle list policy.
	GuillotinePolicy guillotine;
	/// @brief Split-history tree policy.
	GuillotineTreePolicy tree;
	/// @brief Region slab policy.
	SlabPolicy slab;
	/// @brief Bucketed shelf policy.
	BucketedShelfPolicy bucketed;
	/// @brief Simple shelf policy.
	SimpleShelfPolicy simple;
	/// @brief Live allocations, in creation order.
	std::vector<Entry> entries;
	/// @brief Next handle; zero is reserved for "not allocated".
	std::uint32_t nextId = 1;
	/// @brief True when the shelf policies run their axes swapped (`verticalShelves`).
	bool transposed = false;

	/// @brief Builds the policy state for @p settings and drops every live allocation.
	/// @param settings Configuration to copy.
	void build(const AtlasAllocatorSettings& settings)
	{
		cfg = settings;
		transposed = cfg.verticalShelves
			&& (cfg.policy == AtlasAllocatorPolicy::SimpleShelf || cfg.policy == AtlasAllocatorPolicy::BucketedShelf);
		const std::uint32_t runWidth = transposed ? cfg.height : cfg.width;
		const std::uint32_t runHeight = transposed ? cfg.width : cfg.height;
		switch (cfg.policy) {
		case AtlasAllocatorPolicy::Guillotine: guillotine.reset(cfg.width, cfg.height); break;
		case AtlasAllocatorPolicy::GuillotineTree: tree.reset(cfg.width, cfg.height); break;
		case AtlasAllocatorPolicy::Slab: slab.reset(cfg, cfg.width, cfg.height); break;
		case AtlasAllocatorPolicy::BucketedShelf: bucketed.reset(cfg, runWidth, runHeight); break;
		case AtlasAllocatorPolicy::SimpleShelf: simple.reset(cfg, runWidth, runHeight); break;
		default: break;
		}
		entries.clear();
		nextId = 1;
	}

	/// @brief Reserves an inflated rectangle with the configured policy.
	/// @param w Inflated width.
	/// @param h Inflated height.
	/// @param out Receives the placement in atlas pixels.
	/// @param slot Receives the policy's first handle.
	/// @param slot2 Receives the policy's second handle.
	/// @return False when the atlas has no room left.
	bool reserve(std::uint32_t w, std::uint32_t h, PixelRect& out, std::uint32_t& slot, std::uint32_t& slot2)
	{
		const std::uint32_t runW = transposed ? h : w;
		const std::uint32_t runH = transposed ? w : h;
		PixelRect placed;
		switch (cfg.policy) {
		case AtlasAllocatorPolicy::Guillotine: {
			if (!guillotine.allocate(cfg, w, h, placed, slot))
				return false;
			guillotine.commit(cfg, placed, slot);
			slot = 0;
			break;
		}
		case AtlasAllocatorPolicy::GuillotineTree: return tree.allocate(cfg, w, h, out, slot);
		case AtlasAllocatorPolicy::Slab: return slab.allocate(w, h, out, slot, slot2, cfg.width, cfg.height);
		case AtlasAllocatorPolicy::BucketedShelf: {
			if (!bucketed.allocate(runW, runH, placed, slot, slot2))
				return false;
			break;
		}
		case AtlasAllocatorPolicy::SimpleShelf: {
			if (!simple.allocate(cfg, runW, runH, placed, slot, slot2))
				return false;
			break;
		}
		default: return false;
		}
		if (transposed)
			out = PixelRect { placed.y, placed.x, placed.h, placed.w };
		else
			out = placed;
		return true;
	}

	/// @brief Releases the policy state of an entry.
	/// @param entry Entry to free.
	void release(const Entry& entry)
	{
		switch (cfg.policy) {
		case AtlasAllocatorPolicy::Guillotine: guillotine.release(entry.reserved); break;
		case AtlasAllocatorPolicy::GuillotineTree: tree.release(entry.slot); break;
		case AtlasAllocatorPolicy::Slab: slab.release(entry.slot, entry.slot2); break;
		case AtlasAllocatorPolicy::BucketedShelf: bucketed.release(entry.slot, entry.slot2); break;
		case AtlasAllocatorPolicy::SimpleShelf:
			simple.release(entry.slot, entry.slot2, transposed ? entry.reserved.y : entry.reserved.x);
			break;
		default: break;
		}
	}
};


AtlasAllocator::AtlasAllocator() : AtlasAllocator(AtlasAllocatorSettings {})
{
}

AtlasAllocator::AtlasAllocator(const AtlasAllocatorSettings& settings) : impl_(std::make_unique<Impl>())
{
	impl_->build(settings);
}

AtlasAllocator::~AtlasAllocator() = default;

AtlasAllocator::AtlasAllocator(AtlasAllocator&&) noexcept = default;

AtlasAllocator& AtlasAllocator::operator=(AtlasAllocator&&) noexcept = default;

const AtlasAllocatorSettings& AtlasAllocator::settings() const noexcept
{
	return impl_->cfg;
}

AtlasAllocation AtlasAllocator::allocate(std::uint32_t width, std::uint32_t height)
{
	AtlasAllocation allocation;
	if (width == 0 || height == 0 || impl_->cfg.width == 0 || impl_->cfg.height == 0)
		return allocation;
	std::uint32_t alignX = std::max<std::uint32_t>(1, impl_->cfg.alignX);
	std::uint32_t alignY = std::max<std::uint32_t>(1, impl_->cfg.alignY);
	if (impl_->cfg.powerOfTwoGrid) {
		const glm::uvec2 pot = atlasPowerOfTwoAlignment(width, height);
		alignX = std::max(alignX, pot.x);
		alignY = std::max(alignY, pot.y);
	}
	const std::uint64_t paddedW = static_cast<std::uint64_t>(width) + impl_->cfg.padding;
	const std::uint64_t paddedH = static_cast<std::uint64_t>(height) + impl_->cfg.padding;
	if (paddedW > 0xFFFFFFFFu || paddedH > 0xFFFFFFFFu)
		return allocation;
	const std::uint32_t reservedW = roundUp(static_cast<std::uint32_t>(paddedW), alignX);
	const std::uint32_t reservedH = roundUp(static_cast<std::uint32_t>(paddedH), alignY);
	PixelRect reserved;
	std::uint32_t slot = 0;
	std::uint32_t slot2 = 0;
	if (!impl_->reserve(reservedW, reservedH, reserved, slot, slot2))
		return allocation;
	Entry entry;
	entry.id = impl_->nextId++;
	entry.requested = PixelRect { reserved.x, reserved.y, width, height };
	entry.reserved = reserved;
	entry.slot = slot;
	entry.slot2 = slot2;
	impl_->entries.push_back(entry);
	allocation.id = entry.id;
	allocation.x = reserved.x;
	allocation.y = reserved.y;
	allocation.width = width;
	allocation.height = height;
	return allocation;
}

bool AtlasAllocator::deallocate(std::uint32_t id) noexcept
{
	if (id == 0 || !impl_)
		return false;
	const auto at = std::find_if(impl_->entries.begin(), impl_->entries.end(),
		[id](const Entry& entry) { return entry.id == id; });
	if (at == impl_->entries.end())
		return false;
	impl_->release(*at);
	impl_->entries.erase(at);
	return true;
}

void AtlasAllocator::reset()
{
	impl_->build(impl_->cfg);
}

std::uint32_t AtlasAllocator::allocationCount() const noexcept
{
	return static_cast<std::uint32_t>(impl_->entries.size());
}

std::uint64_t AtlasAllocator::allocatedArea() const noexcept
{
	std::uint64_t area = 0;
	for (const Entry& entry : impl_->entries)
		area += static_cast<std::uint64_t>(entry.requested.w) * entry.requested.h;
	return area;
}

std::vector<AtlasAllocation> AtlasAllocator::liveAllocations() const
{
	std::vector<AtlasAllocation> live;
	live.reserve(impl_->entries.size());
	for (const Entry& entry : impl_->entries) {
		AtlasAllocation allocation;
		allocation.id = entry.id;
		allocation.x = entry.requested.x;
		allocation.y = entry.requested.y;
		allocation.width = entry.requested.w;
		allocation.height = entry.requested.h;
		live.push_back(allocation);
	}
	return live;
}


const char* atlasAllocatorPolicyName(AtlasAllocatorPolicy policy) noexcept
{
	const std::size_t index = static_cast<std::size_t>(policy);
	return index < PolicyNames.size() ? PolicyNames[index] : "";
}

bool parseAtlasAllocatorPolicy(std::string_view name, AtlasAllocatorPolicy& policy) noexcept
{
	const std::string_view trimmed = !name.empty() && name.front() == '-' ? name.substr(1) : name;
	for (std::size_t index = 0; index < PolicyNames.size(); ++index) {
		if (trimmed == PolicyNames[index]) {
			policy = static_cast<AtlasAllocatorPolicy>(index);
			return true;
		}
	}
	return false;
}

std::vector<glm::uvec2> defaultAtlasSlabs()
{
	return { glm::uvec2(1, 1), glm::uvec2(2, 2), glm::uvec2(4, 4), glm::uvec2(8, 8), glm::uvec2(16, 16),
		glm::uvec2(32, 32), glm::uvec2(64, 64), glm::uvec2(128, 128), glm::uvec2(256, 256), glm::uvec2(512, 512),
		glm::uvec2(8, 16), glm::uvec2(16, 32) };
}

glm::fvec4 atlasUvRect(const AtlasAllocation& region, std::uint32_t atlasWidth, std::uint32_t atlasHeight,
					   bool insetHalfTexel)
{
	if (atlasWidth == 0 || atlasHeight == 0)
		return glm::fvec4(0.0f);
	const float inverseW = 1.0f / static_cast<float>(atlasWidth);
	const float inverseH = 1.0f / static_cast<float>(atlasHeight);
	const float u0 = static_cast<float>(region.x) * inverseW;
	const float v0 = static_cast<float>(region.y) * inverseH;
	const float u1 = static_cast<float>(region.x + region.width) * inverseW;
	const float v1 = static_cast<float>(region.y + region.height) * inverseH;
	if (!insetHalfTexel)
		return glm::fvec4(u0, v0, u1, v1);
	// A texel centre sits half a texel inside its texel, so the sampling range is half a texel
	// narrower at each end: that range visits every texel exactly once and no neighbour.
	const float halfU = 0.5f * inverseW;
	const float halfV = 0.5f * inverseH;
	return glm::fvec4(u0 + halfU, v0 + halfV, u1 - halfU, v1 - halfV);
}

glm::fvec2 atlasRemapUv(glm::fvec2 subUv, const AtlasAllocation& region, std::uint32_t atlasWidth,
						std::uint32_t atlasHeight, bool insetHalfTexel)
{
	const glm::fvec4 uv = atlasUvRect(region, atlasWidth, atlasHeight, insetHalfTexel);
	const float u = std::clamp(subUv.x, 0.0f, 1.0f);
	const float v = std::clamp(subUv.y, 0.0f, 1.0f);
	return glm::fvec2(uv.x + (uv.z - uv.x) * u, uv.y + (uv.w - uv.y) * v);
}

std::uint32_t atlasMipLevels(std::uint32_t atlasWidth, std::uint32_t atlasHeight,
							 std::uint32_t largestSubTexture)
{
	if (atlasWidth == 0 || atlasHeight == 0 || largestSubTexture == 0)
		return 0;
	const std::uint32_t atlasEdge = std::max(atlasWidth, atlasHeight);
	std::uint32_t atlasChain = 0;
	for (std::uint32_t edge = atlasEdge; edge > 0; edge >>= 1)
		++atlasChain;
	std::uint32_t subChain = 0;
	for (std::uint32_t edge = largestSubTexture; edge > 0; edge >>= 1)
		++subChain;
	std::uint32_t levels = std::min(atlasChain, subChain);
	// A sub-texture smaller than the atlas reduces to a single texel before the atlas does; that
	// last 1x1 level carries no information and is not stored.
	if (largestSubTexture < atlasEdge && levels > 1)
		--levels;
	return levels;
}

glm::uvec2 atlasPowerOfTwoAlignment(std::uint32_t width, std::uint32_t height)
{
	return glm::uvec2(isPowerOfTwo(width) ? width : 1, isPowerOfTwo(height) ? height : 1);
}

bool atlasCrossesPowerOfTwoLines(std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height)
{
	const glm::uvec2 alignment = atlasPowerOfTwoAlignment(width, height);
	return (alignment.x > 1 && x % alignment.x != 0) || (alignment.y > 1 && y % alignment.y != 0);
}

} // namespace Procedural
} // namespace Lotte

