/**
 * @file FrameGraphTests.cpp
 * @brief Checks the frame-graph seam: ordering, hazards, cycles and resource validation.
 *
 * The stub's job is not to render; it is to prove that a list of passes can be turned into a
 * schedule that respects every read and write, and to refuse the graphs that have no schedule.
 * These checks are that proof.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteFrameGraph.hpp>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using Lotte::Gfx::FrameGraphDependency;
using Lotte::Gfx::FrameGraphHazard;
using Lotte::Gfx::FrameGraphPassDesc;
using Lotte::Gfx::FrameGraphQueue;
using Lotte::Gfx::FrameGraphResourceDesc;
using Lotte::Gfx::FrameGraphResourceId;
using Lotte::Gfx::FrameGraphResourceKind;
using Lotte::Gfx::LinearFrameGraph;

/// @brief Declares one resource and returns its handle.
FrameGraphResourceId declare(LinearFrameGraph& graph, const char* name,
							 FrameGraphResourceKind kind = FrameGraphResourceKind::RenderTarget)
{
	return graph.declareResource(FrameGraphResourceDesc { name, kind });
}

/// @brief True when the plan contains a hazard of the given kind on the given resource.
bool hasHazard(std::span<const FrameGraphHazard> hazards, FrameGraphDependency kind,
			   FrameGraphResourceId resource)
{
	return std::any_of(hazards.begin(), hazards.end(), [&](const FrameGraphHazard& hazard) {
		return hazard.dependency == kind && hazard.resource == resource;
	});
}

} // namespace

TEST_CASE("frame graph: a chain is ordered by its dependencies, not by insertion", "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	const FrameGraphResourceId scene = declare(graph, "scene");
	const FrameGraphResourceId lit = declare(graph, "lit");
	const FrameGraphResourceId image = declare(graph, "image", FrameGraphResourceKind::Texture);

	// Added in the reverse of the order they must run in.
	const std::uint32_t present = graph.addPass(FrameGraphPassDesc { "present", { image }, {} });
	const std::uint32_t tonemap = graph.addPass(FrameGraphPassDesc { "tonemap", { lit }, { image } });
	const std::uint32_t light = graph.addPass(FrameGraphPassDesc { "light", { scene }, { lit } });
	const std::uint32_t geometry = graph.addPass(FrameGraphPassDesc { "geometry", {}, { scene } });

	REQUIRE(graph.compile());
	const std::vector<std::uint32_t> expected { geometry, light, tonemap, present };
	REQUIRE(std::vector<std::uint32_t>(graph.executionOrder().begin(),
									  graph.executionOrder().end()) == expected);
	REQUIRE(hasHazard(graph.hazards(), FrameGraphDependency::ReadAfterWrite, scene));
	REQUIRE(hasHazard(graph.hazards(), FrameGraphDependency::ReadAfterWrite, lit));
	REQUIRE(hasHazard(graph.hazards(), FrameGraphDependency::ReadAfterWrite, image));
	REQUIRE(graph.errors().empty());

	// Each hazard becomes one transition before its later pass.
	REQUIRE(graph.barriers().size() == 3u);
	const auto barrier = [&graph](FrameGraphResourceId resource) {
		const auto found = std::find_if(graph.barriers().begin(), graph.barriers().end(),
			[resource](const Lotte::Gfx::FrameGraphBarrier& entry) {
				return entry.resource == resource;
			});
		return found == graph.barriers().end() ? Lotte::Gfx::FrameGraphBarrier {} : *found;
	};
	CHECK(barrier(scene).before == Lotte::Gfx::FrameGraphAccess::Write);
	CHECK(barrier(scene).after == Lotte::Gfx::FrameGraphAccess::Read);
	CHECK(barrier(scene).pass == light);
}

TEST_CASE("frame graph: independent passes keep their insertion order", "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	const FrameGraphResourceId first = declare(graph, "first");
	const FrameGraphResourceId second = declare(graph, "second");
	graph.addPass(FrameGraphPassDesc { "a", {}, { first } });
	graph.addPass(FrameGraphPassDesc { "b", {}, { second } });
	graph.addPass(FrameGraphPassDesc { "c", {}, {} });
	REQUIRE(graph.compile());
	REQUIRE(graph.executionOrder().size() == 3u);
	REQUIRE(graph.executionOrder()[0] == 0u);
	REQUIRE(graph.executionOrder()[1] == 1u);
	REQUIRE(graph.executionOrder()[2] == 2u);
	// No shared resource, so no ordering constraint at all.
	REQUIRE(graph.hazards().empty());
}

TEST_CASE("frame graph: write-after-read and write-after-write are both recorded", "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	const FrameGraphResourceId target = declare(graph, "target");
	const FrameGraphResourceId spare = declare(graph, "spare");
	graph.addPass(FrameGraphPassDesc { "produce", {}, { target } });
	graph.addPass(FrameGraphPassDesc { "consume", { target }, { spare } });
	graph.addPass(FrameGraphPassDesc { "produce-again", {}, { target } });
	REQUIRE(graph.compile());
	REQUIRE(hasHazard(graph.hazards(), FrameGraphDependency::ReadAfterWrite, target));
	REQUIRE(hasHazard(graph.hazards(), FrameGraphDependency::WriteAfterRead, target));
	REQUIRE(hasHazard(graph.hazards(), FrameGraphDependency::WriteAfterWrite, target));
	// The second producer must run after both the first and the consumer.
	const auto position = [&](std::uint32_t pass) {
		const auto begin = graph.executionOrder().begin();
		return std::find(begin, graph.executionOrder().end(), pass) - begin;
	};
	REQUIRE(position(2) > position(0));
	REQUIRE(position(2) > position(1));
}

TEST_CASE("frame graph: a read-write cycle has no schedule", "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	const FrameGraphResourceId first = declare(graph, "first");
	const FrameGraphResourceId second = declare(graph, "second");
	// p0 reads R1 and writes R2; p1 reads R2 and writes R1: each waits for the other.
	graph.addPass(FrameGraphPassDesc { "forward", { first }, { second } });
	graph.addPass(FrameGraphPassDesc { "backward", { second }, { first } });
	REQUIRE_FALSE(graph.compile());
	REQUIRE(graph.executionOrder().empty());
	REQUIRE(graph.hazards().empty());
	REQUIRE_FALSE(graph.errors().empty());
}

TEST_CASE("frame graph: an undeclared resource is refused before any sorting", "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	graph.addPass(FrameGraphPassDesc { "rogue", { 7u }, {} });
	REQUIRE_FALSE(graph.compile());
	REQUIRE_FALSE(graph.errors().empty());
	REQUIRE(graph.errors()[0].find("rogue") != std::string::npos);
	REQUIRE(graph.errors()[0].find("7") != std::string::npos);
}

TEST_CASE("frame graph: reset returns the graph to its initial state", "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	const FrameGraphResourceId resource = declare(graph, "resource");
	graph.addPass(FrameGraphPassDesc { "write", {}, { resource } });
	REQUIRE(graph.compile());
	REQUIRE(graph.resources().size() == 1u);
	REQUIRE(graph.passes().size() == 1u);

	graph.reset();
	REQUIRE(graph.resources().empty());
	REQUIRE(graph.passes().empty());
	REQUIRE(graph.executionOrder().empty());
	REQUIRE(graph.hazards().empty());
	REQUIRE(graph.errors().empty());
	// A fresh graph with no passes compiles to an empty plan.
	REQUIRE(graph.compile());
	REQUIRE(graph.executionOrder().empty());
}


TEST_CASE("frame graph: dead passes are culled when an external output defines the roots",
		  "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	graph.setCullDeadPasses(true);
	const FrameGraphResourceId temp = declare(graph, "temp");
	const FrameGraphResourceId final = graph.declareResource(
		FrameGraphResourceDesc { "final", FrameGraphResourceKind::Texture, 0, true });
	const FrameGraphResourceId unused = declare(graph, "unused", FrameGraphResourceKind::Texture);

	const std::uint32_t dead = graph.addPass(FrameGraphPassDesc { "dead", {}, { unused } });
	const std::uint32_t produce = graph.addPass(FrameGraphPassDesc { "produce", {}, { temp } });
	const std::uint32_t present =
		graph.addPass(FrameGraphPassDesc { "present", { temp }, { final } });
	REQUIRE(graph.compile());
	CHECK(std::vector<std::uint32_t>(graph.culledPasses().begin(), graph.culledPasses().end()) ==
		  std::vector<std::uint32_t> { dead });
	const std::vector<std::uint32_t> expected { produce, present };
	CHECK(std::vector<std::uint32_t>(graph.executionOrder().begin(),
									 graph.executionOrder().end()) == expected);
	// The culled pass contributes no hazard or barrier.
	CHECK(graph.barriers().size() == 1u);
	CHECK(graph.barriers()[0].pass == present);
}

TEST_CASE("frame graph: transient resources alias when their live ranges do not overlap",
		  "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	const FrameGraphResourceId first =
		graph.declareResource(FrameGraphResourceDesc { "first", FrameGraphResourceKind::Texture, 64 });
	const FrameGraphResourceId second =
		graph.declareResource(FrameGraphResourceDesc { "second", FrameGraphResourceKind::Texture, 64 });
	const FrameGraphResourceId third =
		graph.declareResource(FrameGraphResourceDesc { "third", FrameGraphResourceKind::Texture, 64 });
	graph.addPass(FrameGraphPassDesc { "write-first", {}, { first } });
	graph.addPass(FrameGraphPassDesc { "write-second", {}, { second } });
	graph.addPass(FrameGraphPassDesc { "write-third", {}, { third } });
	REQUIRE(graph.compile());
	REQUIRE(graph.aliases().size() == 3u);
	// Each pass's resource is dead before the next starts, so all three share slot 0.
	for (const Lotte::Gfx::FrameGraphAlias& alias : graph.aliases()) {
		CHECK(alias.slot == 0u);
	}
}

TEST_CASE("frame graph: a pass can be assigned to the async-compute queue",
		  "[lotte][framegraph]")
{
	LinearFrameGraph graph;
	const FrameGraphResourceId data = declare(graph, "data");
	FrameGraphPassDesc compute { "compute", {}, { data } };
	compute.queue = FrameGraphQueue::Compute;
	FrameGraphPassDesc present { "present", { data }, {} };
	present.queue = FrameGraphQueue::Graphics;
	const std::uint32_t computePass = graph.addPass(compute);
	const std::uint32_t presentPass = graph.addPass(present);
	REQUIRE(graph.compile());
	CHECK(graph.passesOn(FrameGraphQueue::Compute) == std::vector<std::uint32_t> { computePass });
	CHECK(graph.passesOn(FrameGraphQueue::Graphics) == std::vector<std::uint32_t> { presentPass });
}
