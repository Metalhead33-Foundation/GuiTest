/**
 * @file AtlasPackingTests.cpp
 * @brief Checks the rectangle packer's algorithm vocabulary and the runtime atlas allocator.
 *
 * The packer is the piece that turns a list of element sizes into a sheet layout, and the
 * allocator is the piece that maintains one while items come and go. Both are checked as
 * contracts: every family and heuristic places the whole request without overlaps, the
 * gap/padding and alignment rules measurably hold, the guillotine policies give their space
 * back, and the uv/mip helpers agree with the sampling arithmetic they document.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Procedural/LteAtlasAllocator.hpp>
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <Lotte/Procedural/LteRectPacking.hpp>
#include <Lotte/Procedural/LteShelfPack.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Procedural;
using Catch::Approx;

/// @brief A mixed request set whose widths and heights differ enough to exercise every rule.
std::vector<glm::uvec2> sampleSizes()
{
	return { glm::uvec2(64, 32), glm::uvec2(32, 32), glm::uvec2(48, 16), glm::uvec2(16, 48), glm::uvec2(24, 24),
		glm::uvec2(8, 40), glm::uvec2(40, 8), glm::uvec2(12, 12), glm::uvec2(20, 36), glm::uvec2(30, 10) };
}

/// @brief Verifies a packing: complete, in bounds, no overlaps (padding included).
void requireValidPacking(const RectPackResult& result, const std::vector<glm::uvec2>& sizes, std::uint32_t binWidth,
						 std::uint32_t binHeight, std::uint32_t gap)
{
	REQUIRE(result.complete);
	REQUIRE(result.placements.size() == sizes.size());
	for (const RectPackPlacement& placement : result.placements) {
		REQUIRE(placement.index < sizes.size());
		const glm::uvec2 request = sizes[placement.index];
		REQUIRE(placement.width == (placement.rotated ? request.y : request.x));
		REQUIRE(placement.height == (placement.rotated ? request.x : request.y));
		REQUIRE(placement.x + placement.width <= binWidth);
		if (binHeight != 0)
			REQUIRE(placement.y + placement.height <= binHeight);
	}
	for (std::size_t i = 0; i < result.placements.size(); ++i) {
		for (std::size_t j = i + 1; j < result.placements.size(); ++j) {
			const RectPackPlacement& a = result.placements[i];
			const RectPackPlacement& b = result.placements[j];
			if (a.bin != b.bin)
				continue;
			const bool overlap = a.x < b.x + b.width + gap && b.x < a.x + a.width + gap
				&& a.y < b.y + b.height + gap && b.y < a.y + a.height + gap;
			REQUIRE_FALSE(overlap);
		}
	}
}

/// @brief Verifies live allocations: inside the sheet and mutually disjoint.
void requireValidAllocations(const std::vector<AtlasAllocation>& live, std::uint32_t width, std::uint32_t height)
{
	for (std::size_t i = 0; i < live.size(); ++i) {
		REQUIRE(live[i].isValid());
		REQUIRE(live[i].x + live[i].width <= width);
		REQUIRE(live[i].y + live[i].height <= height);
		for (std::size_t j = i + 1; j < live.size(); ++j) {
			const AtlasAllocation& a = live[i];
			const AtlasAllocation& b = live[j];
			const bool overlap = a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height
				&& b.y < a.y + a.height;
			REQUIRE_FALSE(overlap);
		}
	}
}

TEST_CASE("Rect pack: names and parsers round-trip for every enumerator", "[procedural][rectpack]")
{
	for (std::uint8_t raw = 0; raw < RectPackFamilyCount; ++raw) {
		const RectPackFamily value = static_cast<RectPackFamily>(raw);
		RectPackFamily parsed = RectPackFamily::Count;
		REQUIRE(std::string(rectPackFamilyName(value)).size() > 0);
		REQUIRE(parseRectPackFamily(rectPackFamilyName(value), parsed));
		REQUIRE(parsed == value);
	}
	for (std::uint8_t raw = 0; raw < RectPackHeuristicCount; ++raw) {
		const RectPackHeuristic value = static_cast<RectPackHeuristic>(raw);
		RectPackHeuristic parsed = RectPackHeuristic::Count;
		REQUIRE(parseRectPackHeuristic(rectPackHeuristicName(value), parsed));
		REQUIRE(parsed == value);
	}
	for (std::uint8_t raw = 0; raw < RectPackSplitRuleCount; ++raw) {
		const RectPackSplitRule value = static_cast<RectPackSplitRule>(raw);
		RectPackSplitRule parsed = RectPackSplitRule::Count;
		REQUIRE(parseRectPackSplitRule(rectPackSplitRuleName(value), parsed));
		REQUIRE(parsed == value);
		// The survey's own `-SAS` spelling parses the same way.
		REQUIRE(parseRectPackSplitRule(std::string("-") + rectPackSplitRuleName(value), parsed));
		REQUIRE(parsed == value);
	}
	for (std::uint8_t raw = 0; raw < RectPackBinRuleCount; ++raw) {
		const RectPackBinRule value = static_cast<RectPackBinRule>(raw);
		RectPackBinRule parsed = RectPackBinRule::Count;
		REQUIRE(parseRectPackBinRule(rectPackBinRuleName(value), parsed));
		REQUIRE(parsed == value);
		REQUIRE(parseRectPackBinRule(std::string("-") + rectPackBinRuleName(value), parsed));
		REQUIRE(parsed == value);
	}
	for (std::uint8_t raw = 0; raw < RectPackSortRuleCount; ++raw) {
		const RectPackSortRule value = static_cast<RectPackSortRule>(raw);
		RectPackSortRule parsed = RectPackSortRule::Count;
		REQUIRE(parseRectPackSortRule(rectPackSortRuleName(value), parsed));
		REQUIRE(parsed == value);
	}
	RectPackFamily family = RectPackFamily::Shelf;
	REQUIRE_FALSE(parseRectPackFamily("no_such_family", family));
	REQUIRE(family == RectPackFamily::Shelf);
	RectPackSplitRule split = RectPackSplitRule::ShorterAxis;
	REQUIRE_FALSE(parseRectPackSplitRule("sas_extra", split));
	REQUIRE(std::string(rectPackFamilyName(static_cast<RectPackFamily>(99))).empty());
	AtlasAllocatorPolicy policy = AtlasAllocatorPolicy::Guillotine;
	REQUIRE(parseAtlasAllocatorPolicy(atlasAllocatorPolicyName(AtlasAllocatorPolicy::BucketedShelf), policy));
	REQUIRE(policy == AtlasAllocatorPolicy::BucketedShelf);
	REQUIRE_FALSE(parseAtlasAllocatorPolicy("bogus", policy));
}

TEST_CASE("Rect pack: every family and heuristic places the whole request", "[procedural][rectpack]")
{
	const std::vector<glm::uvec2> sizes = sampleSizes();
	struct Variant {
		RectPackFamily family;
		std::vector<RectPackHeuristic> heuristics;
	};
	const std::vector<Variant> variants = {
		{ RectPackFamily::Shelf,
			{ RectPackHeuristic::NextFit, RectPackHeuristic::FirstFit, RectPackHeuristic::BestWidthFit,
				RectPackHeuristic::BestHeightFit, RectPackHeuristic::BestAreaFit, RectPackHeuristic::WorstWidthFit,
				RectPackHeuristic::WorstAreaFit, RectPackHeuristic::BottomLeft, RectPackHeuristic::FloorCeiling } },
		{ RectPackFamily::Guillotine,
			{ RectPackHeuristic::BestAreaFit, RectPackHeuristic::BestShortSideFit, RectPackHeuristic::BestLongSideFit,
				RectPackHeuristic::WorstAreaFit, RectPackHeuristic::WorstShortSideFit,
				RectPackHeuristic::WorstLongSideFit, RectPackHeuristic::BottomLeft } },
		{ RectPackFamily::MaxRects,
			{ RectPackHeuristic::BestAreaFit, RectPackHeuristic::BestShortSideFit, RectPackHeuristic::BestLongSideFit,
				RectPackHeuristic::BottomLeft, RectPackHeuristic::ContactPoint } },
		{ RectPackFamily::Skyline, { RectPackHeuristic::BottomLeft, RectPackHeuristic::MinWaste } },
	};
	for (const Variant& variant : variants) {
		for (const RectPackHeuristic heuristic : variant.heuristics) {
			for (const std::uint32_t gap : { 0u, 2u }) {
				RectPackSettings settings;
				settings.family = variant.family;
				settings.heuristic = heuristic;
				settings.gap = gap;
				settings.binWidth = 128;
				const RectPackResult result = packRectangles(sizes, settings);
				requireValidPacking(result, sizes, settings.binWidth, 0, gap);
				REQUIRE(result.binCount == 1);
				REQUIRE(result.usedArea == 6988u);
			}
		}
	}
}

TEST_CASE("Rect pack: every guillotine split rule and improvement combination completes", "[procedural][rectpack]")
{
	const std::vector<glm::uvec2> sizes = sampleSizes();
	for (std::uint8_t raw = 0; raw < RectPackSplitRuleCount; ++raw) {
		for (const RectPackImprovements improvements : { RectPackImprovements(0),
				 RectPackImprovement::RectangleMerge | RectPackImprovement::Global }) {
			RectPackSettings settings;
			settings.family = RectPackFamily::Guillotine;
			settings.heuristic = RectPackHeuristic::BestShortSideFit;
			settings.split = static_cast<RectPackSplitRule>(raw);
			settings.improvements = improvements;
			settings.binWidth = 128;
			requireValidPacking(packRectangles(sizes, settings), sizes, 128, 0, 0);
		}
	}
	for (const RectPackFamily family :
		{ RectPackFamily::Shelf, RectPackFamily::Guillotine, RectPackFamily::MaxRects, RectPackFamily::Skyline }) {
		RectPackSettings settings;
		settings.family = family;
		settings.heuristic = family == RectPackFamily::Shelf ? RectPackHeuristic::FirstFit
			: (family == RectPackFamily::Skyline ? RectPackHeuristic::BottomLeft : RectPackHeuristic::BestShortSideFit);
		settings.improvements = toRectPackImprovements(RectPackImprovement::WasteMap);
		settings.binWidth = 128;
		requireValidPacking(packRectangles(sizes, settings), sizes, 128, 0, 0);
	}
}

TEST_CASE("Rect pack: the input order changes the placement order", "[procedural][rectpack]")
{
	const std::vector<glm::uvec2> sizes = { glm::uvec2(20, 10), glm::uvec2(40, 20) };
	RectPackSettings settings;
	settings.family = RectPackFamily::Shelf;
	settings.heuristic = RectPackHeuristic::NextFit;
	settings.binWidth = 100;
	settings.sort = RectPackSortRule::DescArea;
	const RectPackResult descending = packRectangles(sizes, settings);
	REQUIRE(descending.placements[1].x == 0);
	REQUIRE(descending.placements[0].x == 40);
	settings.sort = RectPackSortRule::AscArea;
	const RectPackResult ascending = packRectangles(sizes, settings);
	REQUIRE(ascending.placements[0].x == 0);
	REQUIRE(ascending.placements[1].x == 20);
	// Every sort rule is deterministic and keeps the request order in the result.
	for (std::uint8_t raw = 0; raw < RectPackSortRuleCount; ++raw) {
		settings.sort = static_cast<RectPackSortRule>(raw);
		const RectPackResult first = packRectangles(sizes, settings);
		const RectPackResult second = packRectangles(sizes, settings);
		REQUIRE(first.complete);
		REQUIRE(first.placements.size() == 2);
		REQUIRE(first.placements[0].index == 0);
		REQUIRE(first.placements[1].index == 1);
		REQUIRE(first.height == second.height);
		REQUIRE(first.placements[0].x == second.placements[0].x);
	}
}

TEST_CASE("Rect pack: a bounded bin splits the request across bins", "[procedural][rectpack]")
{
	const std::vector<glm::uvec2> sizes(6, glm::uvec2(8, 8));
	struct Case {
		RectPackFamily family;
		RectPackHeuristic heuristic;
	};
	const std::vector<Case> cases = { { RectPackFamily::Shelf, RectPackHeuristic::FirstFit },
		{ RectPackFamily::Guillotine, RectPackHeuristic::BestAreaFit },
		{ RectPackFamily::MaxRects, RectPackHeuristic::BestShortSideFit },
		{ RectPackFamily::Skyline, RectPackHeuristic::BottomLeft } };
	for (const Case& testCase : cases) {
		for (const RectPackBinRule binRule :
			{ RectPackBinRule::NextFit, RectPackBinRule::FirstFit, RectPackBinRule::BestFit }) {
			RectPackSettings settings;
			settings.family = testCase.family;
			settings.heuristic = testCase.heuristic;
			settings.bin = binRule;
			settings.binWidth = 16;
			settings.binHeight = 16;
			const RectPackResult result = packRectangles(sizes, settings);
			requireValidPacking(result, sizes, 16, 16, 0);
			REQUIRE(result.binCount == 2);
		}
	}
}

} // namespace
TEST_CASE("Rect pack: gap, rotation and the shelf orientation rules hold", "[procedural][rectpack]")
{
	SECTION("Padding sits after every rectangle, not inside the sheet extent")
	{
		const std::vector<glm::uvec2> sizes = { glm::uvec2(10, 10), glm::uvec2(10, 10) };
		RectPackSettings settings;
		settings.family = RectPackFamily::Shelf;
		settings.heuristic = RectPackHeuristic::NextFit;
		settings.gap = 2;
		settings.binWidth = 22;
		const RectPackResult result = packRectangles(sizes, settings);
		REQUIRE(result.complete);
		REQUIRE(result.placements[0].x == 0);
		REQUIRE(result.placements[1].x == 12);
		REQUIRE(result.height == 10);
		REQUIRE(result.width == 22);
	}
	SECTION("A tall rectangle only fits when rotation is allowed")
	{
		const std::vector<glm::uvec2> sizes = { glm::uvec2(20, 5) };
		RectPackSettings settings;
		settings.family = RectPackFamily::MaxRects;
		settings.heuristic = RectPackHeuristic::BestAreaFit;
		settings.binWidth = 8;
		REQUIRE_FALSE(packRectangles(sizes, settings).complete);
		settings.rotate = true;
		const RectPackResult result = packRectangles(sizes, settings);
		REQUIRE(result.complete);
		REQUIRE(result.placements[0].rotated);
		REQUIRE(result.placements[0].width == 5);
		REQUIRE(result.placements[0].height == 20);
	}
	SECTION("A new shelf takes the rectangle sideways")
	{
		const std::vector<glm::uvec2> sizes = { glm::uvec2(4, 10) };
		RectPackSettings settings;
		settings.family = RectPackFamily::Shelf;
		settings.heuristic = RectPackHeuristic::NextFit;
		settings.rotate = true;
		settings.binWidth = 100;
		const RectPackResult result = packRectangles(sizes, settings);
		REQUIRE(result.complete);
		REQUIRE(result.placements[0].width == 10);
		REQUIRE(result.placements[0].height == 4);
		REQUIRE(result.height == 4);
	}
}

TEST_CASE("Rect pack: the survey presets name the ranked configurations", "[procedural][rectpack]")
{
	const RectPackSettings online = bestOnlineRectPack(256, 0);
	REQUIRE(online.family == RectPackFamily::MaxRects);
	REQUIRE(online.heuristic == RectPackHeuristic::BestShortSideFit);
	REQUIRE(online.bin == RectPackBinRule::NextFit);
	const RectPackSettings offline = bestOfflineRectPack(256, 256);
	REQUIRE(offline.bin == RectPackBinRule::BestFit);
	REQUIRE(hasRectPackImprovement(offline.improvements, RectPackImprovement::Global));
	const RectPackSettings fastest = fastestRectPack(256, 0);
	REQUIRE(fastest.family == RectPackFamily::Skyline);
	REQUIRE(fastest.heuristic == RectPackHeuristic::BottomLeft);
	REQUIRE(hasRectPackImprovement(fastest.improvements, RectPackImprovement::WasteMap));
	// Both preset configurations place the whole sample set; the survey's ranking is a
	// statistical result, so this only pins that each one works on real input.
	const std::vector<glm::uvec2> sizes = sampleSizes();
	const RectPackResult a = packRectangles(sizes, bestOnlineRectPack(128, 0));
	const RectPackResult b = packRectangles(sizes, bestOfflineRectPack(128, 0));
	requireValidPacking(a, sizes, 128, 0, 0);
	requireValidPacking(b, sizes, 128, 0, 0);
	REQUIRE(a.usedArea == b.usedArea);
}

TEST_CASE("Rect pack: shelfPack() is the next-fit shelf configuration", "[procedural][rectpack]")
{
	const std::vector<glm::uvec2> sizes = { glm::uvec2(30, 20), glm::uvec2(40, 10), glm::uvec2(20, 30),
		glm::uvec2(60, 12), glm::uvec2(10, 10) };
	const ShelfPack pack = shelfPack(sizes, 64, 4);
	RectPackSettings settings;
	settings.family = RectPackFamily::Shelf;
	settings.heuristic = RectPackHeuristic::NextFit;
	settings.gap = 4;
	settings.binWidth = 64;
	settings.binHeight = 0;
	const RectPackResult result = packRectangles(sizes, settings);
	REQUIRE(pack.isValid());
	REQUIRE(pack.placements.size() == result.placements.size());
	REQUIRE(pack.height == result.height);
	for (std::size_t i = 0; i < sizes.size(); ++i) {
		REQUIRE(pack.placements[i].x == result.placements[i].x);
		REQUIRE(pack.placements[i].y == result.placements[i].y);
		REQUIRE(pack.placements[i].width == sizes[i].x);
		REQUIRE(pack.placements[i].height == sizes[i].y);
	}
	// A rectangle wider than the sheet widens the sheet instead of being clipped.
	const std::vector<glm::uvec2> wideSizes = { glm::uvec2(200, 10) };
	const ShelfPack wide = shelfPack(wideSizes, 64, 0);
	REQUIRE(wide.width == 200);
	REQUIRE(wide.height == 10);
	REQUIRE_FALSE(shelfPack(sizes, 0, 4).isValid());
	REQUIRE_FALSE(shelfPack(std::vector<glm::uvec2> {}, 64, 4).isValid());
}

TEST_CASE("Atlas allocator: every policy allocates, frees and reuses", "[procedural][atlasalloc]")
{
	const std::vector<glm::uvec2> requests = { glm::uvec2(64, 32), glm::uvec2(32, 32), glm::uvec2(48, 16),
		glm::uvec2(16, 16), glm::uvec2(20, 20), glm::uvec2(8, 8) };
	for (std::uint8_t raw = 0; raw < AtlasAllocatorPolicyCount; ++raw) {
		AtlasAllocatorSettings settings;
		settings.policy = static_cast<AtlasAllocatorPolicy>(raw);
		settings.width = 512;
		settings.height = 512;
		// Four 256-square regions, so the slab policy has a free region for the final check.
		settings.regionSize = 256;
		AtlasAllocator allocator(settings);
		std::vector<std::uint32_t> ids;
		for (const glm::uvec2& request : requests) {
			const AtlasAllocation allocation = allocator.allocate(request.x, request.y);
			REQUIRE(allocation.isValid());
			REQUIRE(allocation.width == request.x);
			REQUIRE(allocation.height == request.y);
			ids.push_back(allocation.id);
		}
		requireValidAllocations(allocator.liveAllocations(), 512, 512);
		REQUIRE(allocator.allocationCount() == requests.size());
		for (const std::uint32_t id : ids)
			REQUIRE(allocator.deallocate(id));
		REQUIRE(allocator.allocationCount() == 0);
		// With everything freed the sheet is one piece again. A slab region keeps the slab size
		// it was given, so that policy lands its full-size request in a fresh region instead of
		// at the origin.
		const AtlasAllocation full = allocator.allocate(256, 256);
		REQUIRE(full.isValid());
		if (settings.policy != AtlasAllocatorPolicy::Slab) {
			REQUIRE(full.x == 0);
			REQUIRE(full.y == 0);
		}
		REQUIRE_FALSE(allocator.deallocate(9999));
		REQUIRE_FALSE(allocator.allocate(0, 10).isValid());
		allocator.reset();
		REQUIRE(allocator.allocationCount() == 0);
		REQUIRE_FALSE(allocator.deallocate(full.id));
	}
}

TEST_CASE("Atlas allocator: the guillotine policies give freed space back", "[procedural][atlasalloc]")
{
	for (const AtlasAllocatorPolicy policy : { AtlasAllocatorPolicy::Guillotine, AtlasAllocatorPolicy::GuillotineTree }) {
		AtlasAllocatorSettings settings;
		settings.policy = policy;
		settings.width = 256;
		settings.height = 256;
		AtlasAllocator allocator(settings);
		std::vector<std::uint32_t> ids;
		for (int i = 0; i < 4; ++i) {
			const AtlasAllocation quarter = allocator.allocate(128, 128);
			REQUIRE(quarter.isValid());
			ids.push_back(quarter.id);
		}
		requireValidAllocations(allocator.liveAllocations(), 256, 256);
		REQUIRE_FALSE(allocator.allocate(256, 256).isValid());
		for (const std::uint32_t id : ids)
			REQUIRE(allocator.deallocate(id));
		const AtlasAllocation full = allocator.allocate(256, 256);
		REQUIRE(full.isValid());
		REQUIRE(full.x == 0);
		REQUIRE(full.y == 0);
	}
}

TEST_CASE("Atlas allocator: the slab policy quantises to slabs and reuses cells", "[procedural][atlasalloc]")
{
	AtlasAllocatorSettings settings;
	settings.policy = AtlasAllocatorPolicy::Slab;
	settings.width = 512;
	settings.height = 512;
	settings.regionSize = 256;
	AtlasAllocator allocator(settings);
	// An 8x10 request is taller than 8x8, so it takes the 8x16 slab the glyph cache carries.
	const AtlasAllocation first = allocator.allocate(8, 10);
	REQUIRE(first.isValid());
	REQUIRE(first.x == 0);
	REQUIRE(first.y == 0);
	REQUIRE(first.width == 8);
	REQUIRE(first.height == 10);
	const AtlasAllocation second = allocator.allocate(8, 10);
	REQUIRE(second.isValid());
	REQUIRE(second.x == 8);
	REQUIRE(second.y == 0);
	REQUIRE_FALSE(atlasCrossesPowerOfTwoLines(second.x, second.y, second.width, second.height));
	// A request the region's slab cannot hold opens the next region instead of failing.
	const AtlasAllocation large = allocator.allocate(64, 64);
	REQUIRE(large.isValid());
	REQUIRE((large.x >= 256 || large.y >= 256));
	REQUIRE(allocator.deallocate(first.id));
	REQUIRE(allocator.deallocate(second.id));
	const AtlasAllocation reused = allocator.allocate(8, 10);
	REQUIRE(reused.isValid());
	REQUIRE(reused.x == 0);
	REQUIRE(reused.y == 0);
	requireValidAllocations(allocator.liveAllocations(), 512, 512);
}

TEST_CASE("Atlas allocator: alignment, padding and the power-of-two grid hold", "[procedural][atlasalloc]")
{
	AtlasAllocatorSettings aligned;
	aligned.policy = AtlasAllocatorPolicy::SimpleShelf;
	aligned.width = 256;
	aligned.height = 256;
	aligned.alignX = 16;
	AtlasAllocator alignedAllocator(aligned);
	const AtlasAllocation a = alignedAllocator.allocate(10, 10);
	const AtlasAllocation b = alignedAllocator.allocate(10, 10);
	const AtlasAllocation c = alignedAllocator.allocate(10, 10);
	REQUIRE(a.x == 0);
	REQUIRE(b.x == 16);
	REQUIRE(c.x == 32);
	REQUIRE(a.width == 10);

	AtlasAllocatorSettings padded;
	padded.policy = AtlasAllocatorPolicy::SimpleShelf;
	padded.width = 256;
	padded.height = 256;
	padded.padding = 4;
	AtlasAllocator paddedAllocator(padded);
	const AtlasAllocation p0 = paddedAllocator.allocate(10, 10);
	const AtlasAllocation p1 = paddedAllocator.allocate(10, 10);
	REQUIRE(p0.x == 0);
	REQUIRE(p1.x == 14);

	AtlasAllocatorSettings powerOfTwo;
	powerOfTwo.policy = AtlasAllocatorPolicy::SimpleShelf;
	powerOfTwo.width = 256;
	powerOfTwo.height = 256;
	powerOfTwo.powerOfTwoGrid = true;
	AtlasAllocator gridAllocator(powerOfTwo);
	for (int i = 0; i < 4; ++i) {
		const AtlasAllocation allocation = gridAllocator.allocate(16, 16);
		REQUIRE(allocation.isValid());
		REQUIRE_FALSE(atlasCrossesPowerOfTwoLines(allocation.x, allocation.y, allocation.width, allocation.height));
	}
	requireValidAllocations(gridAllocator.liveAllocations(), 256, 256);
}

TEST_CASE("Atlas allocator: the slab policy keeps power-of-two sub-textures off the PoT lines",
		  "[procedural][atlasalloc]")
{
	// The slab policy tiles the atlas with power-of-two slabs, so a sub-texture never straddles
	// a line of its own size - which is what the white paper's mip rule asks for.
	AtlasAllocatorSettings settings;
	settings.policy = AtlasAllocatorPolicy::Slab;
	settings.width = 512;
	settings.height = 512;
	settings.regionSize = 256;
	AtlasAllocator allocator(settings);
	for (const glm::uvec2& request : { glm::uvec2(16, 16), glm::uvec2(8, 8), glm::uvec2(8, 16), glm::uvec2(16, 32),
			 glm::uvec2(32, 32), glm::uvec2(4, 4), glm::uvec2(8, 8), glm::uvec2(64, 64) }) {
		const AtlasAllocation allocation = allocator.allocate(request.x, request.y);
		REQUIRE(allocation.isValid());
		REQUIRE_FALSE(atlasCrossesPowerOfTwoLines(allocation.x, allocation.y, allocation.width, allocation.height));
	}
	requireValidAllocations(allocator.liveAllocations(), 512, 512);
}

TEST_CASE("Atlas allocator: shelf policies respect columns, vertical shelves and merging",
		  "[procedural][atlasalloc]")
{
	SECTION("A fixed column count confines a shelf to its column")
	{
		AtlasAllocatorSettings settings;
		settings.policy = AtlasAllocatorPolicy::SimpleShelf;
		settings.width = 256;
		settings.height = 256;
		settings.columns = 2;
		AtlasAllocator allocator(settings);
		const AtlasAllocation first = allocator.allocate(100, 10);
		const AtlasAllocation second = allocator.allocate(100, 10);
		REQUIRE(first.isValid());
		REQUIRE(second.isValid());
		REQUIRE(first.x == 0);
		REQUIRE(second.x == 128);
	}
	SECTION("A freed shelf is reused in place")
	{
		AtlasAllocatorSettings settings;
		settings.policy = AtlasAllocatorPolicy::SimpleShelf;
		settings.width = 256;
		settings.height = 256;
		AtlasAllocator allocator(settings);
		const AtlasAllocation first = allocator.allocate(100, 50);
		REQUIRE(first.x == 0);
		REQUIRE(allocator.deallocate(first.id));
		const AtlasAllocation again = allocator.allocate(100, 50);
		REQUIRE(again.x == 0);
		REQUIRE(again.y == 0);
	}
	SECTION("Vertical shelves swap the axes of the allocation")
	{
		AtlasAllocatorSettings settings;
		settings.policy = AtlasAllocatorPolicy::SimpleShelf;
		settings.width = 256;
		settings.height = 64;
		settings.verticalShelves = true;
		AtlasAllocator allocator(settings);
		const AtlasAllocation first = allocator.allocate(200, 30);
		const AtlasAllocation second = allocator.allocate(200, 30);
		REQUIRE(first.isValid());
		REQUIRE(second.isValid());
		REQUIRE(first.x == 0);
		REQUIRE(first.y == 0);
		REQUIRE(second.x == 0);
		REQUIRE(second.y == 30);
	}
	SECTION("A bucket frees as a whole and its cursor resets")
	{
		AtlasAllocatorSettings settings;
		settings.policy = AtlasAllocatorPolicy::BucketedShelf;
		settings.width = 256;
		settings.height = 256;
		settings.columns = 2;
		AtlasAllocator allocator(settings);
		const AtlasAllocation a = allocator.allocate(40, 20);
		const AtlasAllocation b = allocator.allocate(40, 20);
		const AtlasAllocation c = allocator.allocate(100, 20);
		REQUIRE(a.isValid());
		REQUIRE(b.isValid());
		REQUIRE(c.isValid());
		REQUIRE(a.x == 0);
		REQUIRE(b.x == 40);
		REQUIRE(c.x == 128);
		REQUIRE(allocator.deallocate(a.id));
		REQUIRE(allocator.deallocate(b.id));
		const AtlasAllocation reused = allocator.allocate(40, 20);
		REQUIRE(reused.isValid());
		REQUIRE(reused.x == 0);
		requireValidAllocations(allocator.liveAllocations(), 256, 256);
	}
	SECTION("Two empty shelves merge into one when a tall request arrives")
	{
		AtlasAllocatorSettings settings;
		settings.policy = AtlasAllocatorPolicy::BucketedShelf;
		settings.width = 256;
		settings.height = 256;
		AtlasAllocator allocator(settings);
		const AtlasAllocation a = allocator.allocate(40, 20);
		const AtlasAllocation b = allocator.allocate(40, 24);
		const AtlasAllocation c = allocator.allocate(40, 30);
		REQUIRE(a.isValid());
		REQUIRE(b.isValid());
		REQUIRE(c.isValid());
		// The top shelf is still live, so the two empty shelves below it stay in place.
		REQUIRE(allocator.deallocate(a.id));
		REQUIRE(allocator.deallocate(b.id));
		const AtlasAllocation tall = allocator.allocate(40, 40);
		REQUIRE(tall.isValid());
		REQUIRE(tall.x == 0);
		REQUIRE(tall.y == 0);
		requireValidAllocations(allocator.liveAllocations(), 256, 256);
	}
}

TEST_CASE("Atlas helpers: uv mapping, half-texel inset, mip levels and the power-of-two rule",
		  "[procedural][atlasalloc]")
{
	AtlasAllocation region;
	region.id = 1;
	region.x = 64;
	region.y = 32;
	region.width = 64;
	region.height = 32;
	const glm::fvec4 uv = atlasUvRect(region, 256, 128, false);
	REQUIRE(uv.x == Approx(0.25f));
	REQUIRE(uv.y == Approx(0.25f));
	REQUIRE(uv.z == Approx(0.5f));
	REQUIRE(uv.w == Approx(0.5f));
	const glm::fvec4 inset = atlasUvRect(region, 256, 128, true);
	REQUIRE(inset.x == Approx(0.25f + 0.5f / 256.0f));
	REQUIRE(inset.z == Approx(0.5f - 0.5f / 256.0f));
	REQUIRE(inset.y == Approx(0.25f + 0.5f / 128.0f));
	REQUIRE(inset.w == Approx(0.5f - 0.5f / 128.0f));
	const glm::fvec2 mid = atlasRemapUv(glm::fvec2(0.5f, 0.5f), region, 256, 128, false);
	REQUIRE(mid.x == Approx(0.375f));
	REQUIRE(mid.y == Approx(0.375f));
	const glm::fvec2 corner = atlasRemapUv(glm::fvec2(2.0f, -1.0f), region, 256, 128, false);
	REQUIRE(corner.x == Approx(0.5f));
	REQUIRE(corner.y == Approx(0.25f));
	REQUIRE(atlasUvRect(region, 0, 0, false) == glm::fvec4(0.0f));
	// The white paper's count: a 1k atlas of 256-square sub-textures stores 8 levels, not 11.
	REQUIRE(atlasMipLevels(1024, 1024, 256) == 8);
	REQUIRE(atlasMipLevels(1024, 1024, 1024) == 11);
	REQUIRE(atlasMipLevels(256, 256, 64) == 6);
	REQUIRE(atlasMipLevels(0, 0, 64) == 0);
	REQUIRE(atlasPowerOfTwoAlignment(16, 20) == glm::uvec2(16, 1));
	REQUIRE(atlasPowerOfTwoAlignment(12, 8) == glm::uvec2(1, 8));
	REQUIRE(atlasCrossesPowerOfTwoLines(8, 0, 16, 4));
	REQUIRE_FALSE(atlasCrossesPowerOfTwoLines(16, 0, 16, 4));
	REQUIRE_FALSE(atlasCrossesPowerOfTwoLines(3, 3, 12, 12));
	REQUIRE(defaultAtlasSlabs().size() >= 10);
}

TEST_CASE("Procedural atlas: a different packer still produces a valid sheet", "[procedural][rectpack]")
{
	GuiAtlasSettings shelfSettings;
	shelfSettings.seed = 11;
	const GuiAtlas shelfAtlas = buildGuiAtlas(shelfSettings);
	GuiAtlasSettings rectSettings = shelfSettings;
	rectSettings.packFamily = RectPackFamily::MaxRects;
	rectSettings.packHeuristic = RectPackHeuristic::BestShortSideFit;
	const GuiAtlas rectAtlas = buildGuiAtlas(rectSettings);
	REQUIRE(validateGuiAtlas(shelfAtlas).empty());
	REQUIRE(validateGuiAtlas(rectAtlas).empty());
	REQUIRE(shelfAtlas.parts.size() == rectAtlas.parts.size());
	REQUIRE(rectAtlas.image.getDimensions().height > 0);
	// Same elements, so the same pixels: only the layout differs.
	REQUIRE(rectAtlas.image.getDimensions().width == shelfAtlas.image.getDimensions().width);
	// The maximal-rectangles family packs at least as tight as the shelf rule.
	REQUIRE(rectAtlas.image.getDimensions().height <= shelfAtlas.image.getDimensions().height);
}

