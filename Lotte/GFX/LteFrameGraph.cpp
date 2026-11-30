/**
 * @file LteFrameGraph.cpp
 * @brief The linear frame graph: dependency derivation, hazards and a topological sort.
 *
 * The implementation is a classic Kahn sort over the pass graph, with two decisions worth
 * naming:
 *
 * - **The hazard list is the graph's output, not a side effect.** A later barrier compiler
 *   consumes exactly these edges, so they are recorded with their kind instead of being
 *   collapsed into "some dependency".
 * - **Ties keep insertion order.** A `std::priority_queue` over the ready set that orders by
 *   pass index gives a stable plan frame after frame, which makes a rendering difference
 *   between two runs a bug rather than a scheduling accident.
 */
#include "LteFrameGraph.hpp"
#include <algorithm>
#include <functional>
#include <queue>
#include <sstream>

namespace Lotte {
namespace Gfx {

FrameGraph::~FrameGraph() = default;

void LinearFrameGraph::reset()
{
	resources_.clear();
	passes_.clear();
	executionOrder_.clear();
	hazards_.clear();
	errors_.clear();
}

FrameGraphResourceId LinearFrameGraph::declareResource(const FrameGraphResourceDesc& desc)
{
	resources_.push_back(desc);
	// Handles start at one so that zero can mean "none".
	return static_cast<FrameGraphResourceId>(resources_.size());
}

std::uint32_t LinearFrameGraph::addPass(FrameGraphPassDesc desc)
{
	passes_.push_back(std::move(desc));
	return static_cast<std::uint32_t>(passes_.size() - 1);
}

bool LinearFrameGraph::compile()
{
	executionOrder_.clear();
	hazards_.clear();
	errors_.clear();

	const std::size_t passCount = passes_.size();
	const FrameGraphResourceId resourceCount = static_cast<FrameGraphResourceId>(resources_.size());

	// --- validation: an undeclared handle is a programming error, not a scheduling one ---
	for (std::size_t pass = 0; pass < passCount; ++pass) {
		const auto check = [&](FrameGraphResourceId id, const char* access) {
			if (id == 0 || id > resourceCount) {
				errors_.push_back("pass '" + passes_[pass].name + "' " + access +
								  " undeclared resource " + std::to_string(id));
			}
		};
		for (const FrameGraphResourceId id : passes_[pass].reads) check(id, "reads");
		for (const FrameGraphResourceId id : passes_[pass].writes) check(id, "writes");
	}
	if (!errors_.empty()) return false;

	// --- edges: `edges[from][to]` is "from must run before to" ---
	std::vector<std::vector<std::uint8_t>> edges(passCount, std::vector<std::uint8_t>(passCount, 0));
	std::vector<std::uint32_t> inDegree(passCount, 0);
	const auto addEdge = [&](std::uint32_t from, std::uint32_t to, FrameGraphResourceId resource,
							 FrameGraphDependency kind) {
		// A read-modify-write pass depends on itself; that is normal and needs no order.
		if (from == to || edges[from][to] != 0) return;
		edges[from][to] = 1;
		++inDegree[to];
		hazards_.push_back(FrameGraphHazard { to, from, resource, kind });
	};

	// --- who touches what, once ---
	std::vector<std::vector<std::uint32_t>> writers(std::size_t(resourceCount) + 1);
	std::vector<std::vector<std::uint32_t>> readers(std::size_t(resourceCount) + 1);
	for (std::uint32_t pass = 0; pass < passCount; ++pass) {
		for (const FrameGraphResourceId id : passes_[pass].writes) writers[id].push_back(pass);
		for (const FrameGraphResourceId id : passes_[pass].reads) readers[id].push_back(pass);
	}

	// --- derive the constraints, resource by resource ---
	//
	// A reader binds to the writer that produces the data it wants. Usually that is the most
	// recent write *before* the reader, but a graph is normally built by walking a scene, so
	// the producer is often declared after the consumer; in that case the reader binds to the
	// first write *after* it. Binding to the producer rather than to "the previous pass" is
	// what lets the pass list be written in any order - which is the whole point of a graph.
	for (FrameGraphResourceId id = 1; id <= resourceCount; ++id) {
		for (const std::uint32_t reader : readers[id]) {
			std::int32_t bound = -1;
			for (const std::uint32_t writer : writers[id]) {
				if (writer < reader) bound = static_cast<std::int32_t>(writer);
			}
			if (bound < 0 && !writers[id].empty()) {
				bound = static_cast<std::int32_t>(writers[id].front());
			}
			if (bound >= 0) {
				addEdge(static_cast<std::uint32_t>(bound), reader, id,
						FrameGraphDependency::ReadAfterWrite);
			}
			// Write-after-read: a writer that comes later must not clobber the data this reader
			// consumed. The reader's own producer is excluded - it has to run *before* the
			// reader, not after it.
			for (const std::uint32_t writer : writers[id]) {
				if (writer > reader && static_cast<std::int32_t>(writer) != bound) {
					addEdge(reader, writer, id, FrameGraphDependency::WriteAfterRead);
				}
			}
		}
		for (std::size_t index = 1; index < writers[id].size(); ++index) {
			addEdge(writers[id][index - 1], writers[id][index], id,
					FrameGraphDependency::WriteAfterWrite);
		}
	}

	// --- Kahn, with the lowest ready pass first so the plan is stable ---
	std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> ready;
	for (std::uint32_t pass = 0; pass < passCount; ++pass) {
		if (inDegree[pass] == 0) ready.push(pass);
	}
	while (!ready.empty()) {
		const std::uint32_t pass = ready.top();
		ready.pop();
		executionOrder_.push_back(pass);
		for (std::uint32_t next = 0; next < passCount; ++next) {
			if (edges[pass][next] == 0) continue;
			if (--inDegree[next] == 0) ready.push(next);
		}
	}

	if (executionOrder_.size() != passCount) {
		// A cycle has no schedule. Reporting a partial order here would produce a frame that
		// looks right until the cycle's passes are the interesting ones.
		errors_.push_back("the passes form a read-write cycle and cannot be scheduled");
		executionOrder_.clear();
		hazards_.clear();
		return false;
	}
	return true;
}

} // namespace Gfx
} // namespace Lotte
