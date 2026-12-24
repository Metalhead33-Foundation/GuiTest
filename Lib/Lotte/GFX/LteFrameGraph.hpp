#ifndef LTEFRAMEGRAPH_HPP
#define LTEFRAMEGRAPH_HPP
/**
 * @file LteFrameGraph.hpp
 * @brief The frame-graph seam: an abstract interface, and a linear scheduler that proves the concept.
 *
 * A frame graph (a "render graph" in most engines) is the answer to a question a renderer asks
 * every frame and a scene graph cannot answer: **in what order do the passes run, and which
 * resources are alive between them?** A scene graph describes *what exists*; a frame graph
 * describes *what happens*, as a list of passes that read and write named resources. From that
 * list a graph can work out the execution order, where a barrier is needed, which textures are
 * transient, and which passes are dead because nobody reads what they write.
 *
 * This header deliberately stops at the part that can be verified without a device:
 *
 * - **What exists.** `FrameGraph` is the interface: reset, declare a resource, add a pass,
 *   compile, read the order. It says nothing about Kaldi handles, because a graph that knew
 *   about handles could not be tested without a GPU.
 * - **What a stub proves.** `LinearFrameGraph` implements dependency ordering, hazard
 *   reporting and cycle detection over resources and passes. That is the whole contract a
 *   renderer needs to start recording passes in the right order, and it is covered by
 *   `UnitTests '[lotte][framegraph]'`.
 * - **What is deferred.** Transient resource aliasing, barrier emission, async-compute queue
 *   assignment, culling of dead passes and the translation to `Kld::GfxOp` all need a
 *   backend and a memory allocator; `docs/graphics/FRAME_GRAPH.md` records them as the next
 *   steps rather than pretending they exist.
 *
 * The model is the common one, and the names are the ones every article uses:
 *
 * | Term | In this file |
 * |---|---|
 * | resource | `FrameGraphResourceDesc` - a named buffer, texture or render target |
 * | pass | `FrameGraphPassDesc` - a name plus the resources it reads and writes |
 * | dependency | `FrameGraphHazard` - one pass must run after another because they touch a resource |
 * | schedule | `executionOrder()` - a topological order of the passes |
 *
 * @note A pass identifier is its index in insertion order and stays valid until `reset`.
 *       That is enough for a scheduler and avoids an indirection a handle table would add.
 */
#include <Lotte/LotteLib.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Gfx {

/// @brief Handle to a declared graph resource; zero means "none".
using FrameGraphResourceId = std::uint32_t;

/** @brief What a declared resource is, for validation and diagnostics. */
enum class FrameGraphResourceKind : std::uint8_t {
	Buffer,      ///< A vertex, index, uniform or storage buffer.
	Texture,     ///< A sampled or storage texture.
	RenderTarget ///< A texture that a pass renders into (colour or depth).
};

/** @brief Which queue a pass belongs to; a plan may schedule the two independently. */
enum class FrameGraphQueue : std::uint8_t {
	Graphics, ///< Raster, transfer and presentation work.
	Compute   ///< Async-compute work that can overlap graphics when hazards allow.
};

/** @brief One side of a barrier: what the previous use did to the resource. */
enum class FrameGraphAccess : std::uint8_t {
	Read,  ///< The resource was sampled or read.
	Write  ///< The resource was written or rendered into.
};

/** @brief One declared resource: a name and a kind, nothing device-specific. */
struct FrameGraphResourceDesc {
	/// @brief Name used in the diagnostics and the generated plan.
	std::string name;
	/// @brief What the resource is.
	FrameGraphResourceKind kind = FrameGraphResourceKind::Buffer;
	/// @brief Size in bytes when known; zero opts out of the aliasing plan.
	std::uint32_t bytes = 0;
	/// @brief True when the resource is an output of the frame, so its producer is a cull root.
	bool external = false;
};

/** @brief Why one pass must run after another. */
enum class FrameGraphDependency : std::uint8_t {
	ReadAfterWrite,  ///< The reader needs the data the writer produced.
	WriteAfterRead,  ///< The writer must not clobber data the reader is still reading.
	WriteAfterWrite  ///< Two writers to one resource need a defined winner.
};

/** @brief One ordering constraint between two passes. */
struct FrameGraphHazard {
	/// @brief Pass that must run later.
	std::uint32_t pass = 0;
	/// @brief Pass it must run after.
	std::uint32_t dependsOn = 0;
	/// @brief Resource that creates the constraint.
	FrameGraphResourceId resource = 0;
	/// @brief Why the constraint exists.
	FrameGraphDependency dependency = FrameGraphDependency::ReadAfterWrite;
};

/** @brief One pass: a name plus the resources it reads and writes. */
struct FrameGraphPassDesc {
	/// @brief Name used in the diagnostics and the generated plan.
	std::string name;
	/// @brief Resources the pass samples or reads.
	std::vector<FrameGraphResourceId> reads;
	/// @brief Resources the pass writes.
	std::vector<FrameGraphResourceId> writes;
	/// @brief Queue the pass prefers; a graphics pass may still wait on a compute producer.
	FrameGraphQueue queue = FrameGraphQueue::Graphics;
	/// @brief True when the pass has an effect outside the declared resources and must not be culled.
	bool sideEffects = false;
};

/** @brief One barrier a backend must insert before @ref pass. */
struct FrameGraphBarrier {
	/// @brief Pass the barrier precedes.
	std::uint32_t pass = 0;
	/// @brief Resource being transitioned.
	FrameGraphResourceId resource = 0;
	/// @brief Use on the producer side of the dependency.
	FrameGraphAccess before = FrameGraphAccess::Write;
	/// @brief Use on the consumer side.
	FrameGraphAccess after = FrameGraphAccess::Read;
};

/** @brief One transient resource's assigned memory slot. */
struct FrameGraphAlias {
	/// @brief Resource placed in the slot.
	FrameGraphResourceId resource = 0;
	/// @brief Slot index; resources with the same slot have disjoint live ranges.
	std::uint32_t slot = 0;
};

/**
 * @brief The frame-graph interface a renderer programs against.
 *
 * Deliberately small: a graph's job is ordering and liveness, not recording. A concrete graph
 * may add resource descriptions (formats, sizes, usage flags), transient allocation and
 * barrier emission without changing this seam.
 */
class MH_LOTTE_API FrameGraph
{
public:
	/// @brief Virtual destructor for the polymorphic graph.
	virtual ~FrameGraph();

	/// @brief A graph owns a schedule; copying one would duplicate the state.
	FrameGraph(const FrameGraph&) = delete;
	/// @brief A graph owns a schedule; copying one would duplicate the state.
	FrameGraph& operator=(const FrameGraph&) = delete;

	/// @brief Drops every resource, pass and result, returning the graph to its initial state.
	virtual void reset() = 0;

	/**
	 * @brief Declares a resource.
	 * @param desc Name and kind of the resource.
	 * @return A handle for the passes that read or write it.
	 */
	virtual FrameGraphResourceId declareResource(const FrameGraphResourceDesc& desc) = 0;

	/**
	 * @brief Appends a pass.
	 * @param desc Name plus the resources the pass reads and writes.
	 * @return The pass identifier, equal to its insertion index.
	 */
	virtual std::uint32_t addPass(FrameGraphPassDesc desc) = 0;

	/**
	 * @brief Computes the execution order and the hazard list.
	 * @return False when the passes form a cycle or name an undeclared resource.
	 */
	virtual bool compile() = 0;

	/**
	 * @brief The compiled execution order.
	 * @return Pass identifiers in the order they must run; empty before a successful compile.
	 */
	virtual std::span<const std::uint32_t> executionOrder() const noexcept = 0;

	/**
	 * @brief The ordering constraints the compile derived.
	 * @return One entry per dependency; empty before a successful compile.
	 */
	virtual std::span<const FrameGraphHazard> hazards() const noexcept = 0;

protected:
	/// @brief Constructs a graph; only derived classes may create one.
	FrameGraph() = default;
};

/**
 * @brief A single-threaded, allocate-on-demand graph: the reference implementation.
 *
 * It does the two things a frame graph must do before anything else:
 *
 * 1. **Ordering.** A reader binds to the pass that *produces* the resource - the most recent
 *    earlier write, or the first later write when the producer has not been declared yet,
 *    which is the normal case for a graph built by walking a scene. That binding is a
 *    `ReadAfterWrite` dependency; a second writer of the same resource adds a
 *    `WriteAfterWrite` (a defined winner) and a later writer that clobbers a consumed value
 *    adds a `WriteAfterRead`. The transitive closure is a topological sort; ties keep
 *    insertion order so the plan is stable from frame to frame.
 * 2. **Cycle detection.** A read-write cycle (`p0` reads `R1` and writes `R2`, `p1` reads
 *    `R2` and writes `R1`) is not schedulable, and silently dropping an edge would produce a
 *    frame that looks correct most of the time. @ref compile refuses instead.
 */
class MH_LOTTE_API LinearFrameGraph final : public FrameGraph
{
public:
	/// @brief Constructs an empty graph.
	LinearFrameGraph() = default;

	/// @brief Drops every resource, pass and result.
	void reset() override;

	/**
	 * @brief Declares a resource.
	 * @param desc Name and kind of the resource.
	 * @return A handle for the passes that read or write it.
	 */
	FrameGraphResourceId declareResource(const FrameGraphResourceDesc& desc) override;

	/**
	 * @brief Appends a pass.
	 * @param desc Name plus the resources the pass reads and writes.
	 * @return The pass identifier, equal to its insertion index.
	 */
	std::uint32_t addPass(FrameGraphPassDesc desc) override;

	/**
	 * @brief Computes the execution order and the hazard list.
	 * @return False on a cycle or an undeclared resource; @ref errors explains why.
	 */
	bool compile() override;

	/**
	 * @brief The compiled execution order.
	 * @return Pass identifiers in the order they must run.
	 */
	std::span<const std::uint32_t> executionOrder() const noexcept override
	{
		return executionOrder_;
	}

	/**
	 * @brief The ordering constraints the compile derived.
	 * @return One entry per dependency.
	 */
	std::span<const FrameGraphHazard> hazards() const noexcept override { return hazards_; }

	/**
	 * @brief The passes, in insertion order.
	 * @return One entry per added pass.
	 */
	[[nodiscard]] std::span<const FrameGraphPassDesc> passes() const noexcept { return passes_; }

	/**
	 * @brief The declared resources, in declaration order.
	 * @return One entry per declared resource; index `id - 1` is the resource with that handle.
	 */
	[[nodiscard]] std::span<const FrameGraphResourceDesc> resources() const noexcept
	{
		return resources_;
	}

	/**
	 * @brief The reasons the last @ref compile failed.
	 * @return Human-readable messages; empty after a successful compile.
	 */
	[[nodiscard]] std::span<const std::string> errors() const noexcept { return errors_; }

	/** @brief Selects whether @ref compile drops passes that cannot reach an external output. */
	void setCullDeadPasses(bool enabled) noexcept { cullDead_ = enabled; }
	/** @brief True when dead-pass culling is enabled. */
	[[nodiscard]] bool cullDeadPasses() const noexcept { return cullDead_; }

	/**
	 * @brief The barriers the last compile derived, one per hazard.
	 * @return Barriers in hazard order; empty before a successful compile.
	 */
	[[nodiscard]] std::span<const FrameGraphBarrier> barriers() const noexcept { return barriers_; }

	/** @brief Passes the last compile dropped as unreachable. */
	[[nodiscard]] std::span<const std::uint32_t> culledPasses() const noexcept
	{
		return culledPasses_;
	}

	/** @brief The transient aliasing plan for resources with a known size. */
	[[nodiscard]] std::span<const FrameGraphAlias> aliases() const noexcept { return aliases_; }

	/**
	 * @brief The compiled passes assigned to @p queue, in execution order.
	 * @param queue Queue to filter.
	 * @return Pass identifiers; empty before a successful compile.
	 */
	[[nodiscard]] std::vector<std::uint32_t> passesOn(FrameGraphQueue queue) const;

private:
	std::vector<FrameGraphResourceDesc> resources_; ///< Declared resources; handle = index + 1.
	std::vector<FrameGraphPassDesc> passes_;        ///< Passes in insertion order.
	std::vector<std::uint32_t> executionOrder_;     ///< Result of the last successful compile.
	std::vector<FrameGraphHazard> hazards_;         ///< Result of the last successful compile.
	std::vector<FrameGraphBarrier> barriers_;       ///< Barrier plan derived from the hazards.
	std::vector<std::uint32_t> culledPasses_;       ///< Dead passes dropped by the last compile.
	std::vector<FrameGraphAlias> aliases_;          ///< Transient lifetime aliasing plan.
	std::vector<std::string> errors_;               ///< Reasons the last compile failed.
	bool cullDead_ = false;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEFRAMEGRAPH_HPP