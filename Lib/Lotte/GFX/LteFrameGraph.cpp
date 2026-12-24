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
	barriers_.clear();
	culledPasses_.clear();
	aliases_.clear();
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
	barriers_.clear();
	culledPasses_.clear();
	aliases_.clear();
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

	// --- dead-pass culling: keep only passes that can reach an external output or side effect ---
	std::vector<bool> active(passCount, true);
	if (cullDead_) {
		std::vector<std::uint32_t> roots;
		for (std::uint32_t pass = 0; pass < passCount; ++pass) {
			bool root = passes_[pass].sideEffects;
			for (const FrameGraphResourceId id : passes_[pass].writes) {
				if (id != 0 && id <= resourceCount && resources_[id - 1].external) {
					root = true;
				}
			}
			if (root) roots.push_back(pass);
		}
		if (!roots.empty()) {
			std::fill(active.begin(), active.end(), false);
			std::vector<std::uint32_t> work = roots;
			for (const std::uint32_t root : roots) active[root] = true;
			while (!work.empty()) {
				const std::uint32_t pass = work.back();
				work.pop_back();
				// Every read needs *a* producer; include all writers so a later writer can seed
				// the producer edge that compile() will pick.
				for (const FrameGraphResourceId id : passes_[pass].reads) {
					if (id == 0 || id > resourceCount) continue;
					for (std::uint32_t producer = 0; producer < passCount; ++producer) {
						if (active[producer]) continue;
						const auto& writes = passes_[producer].writes;
						if (std::find(writes.begin(), writes.end(), id) != writes.end()) {
							active[producer] = true;
							work.push_back(producer);
						}
					}
				}
			}
			for (std::uint32_t pass = 0; pass < passCount; ++pass) {
				if (!active[pass]) culledPasses_.push_back(pass);
			}
		}
	}

	// --- edges: `edges[from][to]` is "from must run before to" ---
	std::vector<std::vector<std::uint8_t>> edges(passCount, std::vector<std::uint8_t>(passCount, 0));
	std::vector<std::uint32_t> inDegree(passCount, 0);
	const auto addEdge = [&](std::uint32_t from, std::uint32_t to, FrameGraphResourceId resource,
							 FrameGraphDependency kind) {
		// A read-modify-write pass depends on itself; that is normal and needs no order.
		if (from == to || edges[from][to] != 0) return;
		if (!active[from] || !active[to]) return;
		edges[from][to] = 1;
		++inDegree[to];
		hazards_.push_back(FrameGraphHazard { to, from, resource, kind });
	};

	// --- who touches what, once ---
	std::vector<std::vector<std::uint32_t>> writers(std::size_t(resourceCount) + 1);
	std::vector<std::vector<std::uint32_t>> readers(std::size_t(resourceCount) + 1);
	for (std::uint32_t pass = 0; pass < passCount; ++pass) {
		if (!active[pass]) continue;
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
	std::uint32_t activeCount = 0;
	for (std::uint32_t pass = 0; pass < passCount; ++pass) {
		if (!active[pass]) continue;
		++activeCount;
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

	if (executionOrder_.size() != activeCount) {
		// A cycle has no schedule. Reporting a partial order here would produce a frame that
		// looks right until the cycle's passes are the interesting ones.
		errors_.push_back("the passes form a read-write cycle and cannot be scheduled");
		executionOrder_.clear();
		hazards_.clear();
		return false;
	}

	// --- barriers: every hazard is one transition before its later pass ---
	for (const FrameGraphHazard& hazard : hazards_) {
		FrameGraphBarrier barrier;
		barrier.pass = hazard.pass;
		barrier.resource = hazard.resource;
		switch (hazard.dependency) {
			case FrameGraphDependency::ReadAfterWrite:
				barrier.before = FrameGraphAccess::Write;
				barrier.after = FrameGraphAccess::Read;
				break;
			case FrameGraphDependency::WriteAfterRead:
				barrier.before = FrameGraphAccess::Read;
				barrier.after = FrameGraphAccess::Write;
				break;
			case FrameGraphDependency::WriteAfterWrite:
				barrier.before = FrameGraphAccess::Write;
				barrier.after = FrameGraphAccess::Write;
				break;
		}
		const bool duplicate = std::any_of(
			barriers_.begin(), barriers_.end(), [&barrier](const FrameGraphBarrier& existing) {
				return existing.pass == barrier.pass && existing.resource == barrier.resource &&
					   existing.before == barrier.before && existing.after == barrier.after;
			});
		if (!duplicate) barriers_.push_back(barrier);
	}

	// --- transient aliasing: same kind and size may share a slot when lifetimes do not overlap ---
	struct Slot {
		FrameGraphResourceKind kind;
		std::uint32_t bytes;
		std::size_t lastUse;
	};
	std::vector<Slot> slots;
	struct Lifetime {
		FrameGraphResourceId resource;
		std::size_t first;
		std::size_t last;
	};
	std::vector<Lifetime> lifetimes;
	for (FrameGraphResourceId id = 1; id <= resourceCount; ++id) {
		if (resources_[id - 1].bytes == 0 || resources_[id - 1].external) continue;
		std::size_t first = executionOrder_.size();
		std::size_t last = 0;
		bool used = false;
		for (std::size_t position = 0; position < executionOrder_.size(); ++position) {
			const FrameGraphPassDesc& pass = passes_[executionOrder_[position]];
			const auto touches = [id](const std::vector<FrameGraphResourceId>& list) {
				return std::find(list.begin(), list.end(), id) != list.end();
			};
			if (touches(pass.reads) || touches(pass.writes)) {
				first = std::min(first, position);
				last = std::max(last, position);
				used = true;
			}
		}
		if (used) lifetimes.push_back(Lifetime { id, first, last });
	}
	std::sort(lifetimes.begin(), lifetimes.end(),
			  [](const Lifetime& left, const Lifetime& right) {
				  if (left.first != right.first) return left.first < right.first;
				  return left.resource < right.resource;
			  });
	for (const Lifetime& lifetime : lifetimes) {
		const FrameGraphResourceDesc& resource = resources_[lifetime.resource - 1];
		std::uint32_t slot = 0;
		bool assigned = false;
		for (std::uint32_t candidate = 0; candidate < slots.size(); ++candidate) {
			const Slot& existing = slots[candidate];
			if (existing.kind == resource.kind && existing.bytes == resource.bytes &&
				existing.lastUse < lifetime.first) {
				slot = candidate;
				assigned = true;
				break;
			}
		}
		if (!assigned) {
			slot = static_cast<std::uint32_t>(slots.size());
			slots.push_back(Slot { resource.kind, resource.bytes, lifetime.last });
		} else {
			slots[slot].lastUse = lifetime.last;
		}
		aliases_.push_back(FrameGraphAlias { lifetime.resource, slot });
	}
	return true;
}

std::vector<std::uint32_t> LinearFrameGraph::passesOn(FrameGraphQueue queue) const
{
	std::vector<std::uint32_t> result;
	for (const std::uint32_t pass : executionOrder_) {
		if (pass < passes_.size() && passes_[pass].queue == queue) result.push_back(pass);
	}
	return result;
}

} // namespace Gfx
} // namespace Lotte
