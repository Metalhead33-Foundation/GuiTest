#ifndef LTEOCCLUSION_HPP
#define LTEOCCLUSION_HPP
/**
 * @file LteOcclusion.hpp
 * @brief Occlusion culling behind one seam: a conservative depth pyramid and the query gate.
 *
 * Occlusion culling answers a harder question than frustum culling: not "is this on screen"
 * but "is it already hidden". The engine has two ways to know, and they have nothing in
 * common except the answer:
 *
 * | Source | How it knows | Cost | Latency |
 * |---|---|---|---|
 * | A depth prepass plus occlusion queries | the GPU rasterises the candidate's bounds and counts samples that pass | one query per candidate, one draw of a bounding proxy | one or more frames (results arrive late) |
 * | A hierarchical depth buffer | a previous frame's depth, reduced to conservative mip levels, is tested against the candidate's projected bounds on the CPU | a few texel reads per candidate | one frame (last frame's depth) |
 *
 * `OcclusionGate` is that shared answer. A renderer culls against the gate and never asks
 * where the "hidden" verdict came from, which is what lets the two implementations be
 * swapped per frame - the hierarchy in the first frames of a level, the query pool once the
 * depth is warm - without touching the culling loop.
 *
 * @section lte_occlusion_conservative Why the pyramid takes a maximum
 *
 * A mip level of the depth pyramid stores the **farthest** depth of its four children (the
 * nearest, for reverse-Z). Averaging them - the usual mipmap reduction - would store a depth
 * that no pixel actually had, and a candidate that came out "behind the average" could still
 * be visible in part of the tile: a hole in the picture.
 *
 * With a maximum, a tile's stored depth is a real depth of the far geometry in it, so
 * "candidate is behind the tile in *every* covered tile" is a proof of occlusion, and
 * everything else is `Visible`. The hierarchy only ever errs towards drawing.
 *
 * @section lte_occlusion_nearest The nearest channel
 *
 * Every texel also stores the **nearest** depth of its footprint, from the same 2x2 pass. The
 * two channels answer mirror-image questions: the occlusion test asks "is the candidate behind
 * everything in this tile" (farthest, `HierarchicalDepthBuffer::conservativeDepth`), while a
 * screen-space ray march asks "can the whole tile be skipped because the ray passes in front of
 * every surface in it" (nearest, `HierarchicalDepthBuffer::nearestDepth`). A ray in front of a
 * tile's *farthest* surface could still hit a nearer one inside it, which is why the march needs
 * the other reduction; one build fills both, so neither caller pays twice.
 *
 * @section lte_occlusion_contract The image contract
 *
 * A `HierarchicalDepthBuffer` is fed a window-space depth image: `[0, 1]`, one float per
 * pixel, **row 0 at NDC `y = +1`**. A readback whose first row is the bottom of the screen
 * must be flipped before it is fed in, or the pyramid is vertically mirrored and the culler
 * starts hiding things that are visible. That is the one thing this class cannot detect for
 * the caller.
 *
 * @note Nothing here touches a device. The pyramid is a CPU data structure with a CPU test,
 *       which is why the culling logic is covered by `UnitTests '[lotte][occlusion]'` even
 *       though no backend is wired to it yet.
 * `QueryOcclusionGate` carries the result table and the Kaldi query-recording helpers;
 * a renderer still owns candidate bracketing and readback scheduling, and an unresolved
 * candidate reports `Unknown` (draw it).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>
#include <functional>

namespace Lotte {
namespace Gfx {

/** @brief Which end of a window-space depth image is the near plane. */
enum class DepthPolarity : std::uint8_t {
	ZeroIsNear, ///< Conventional depth: smaller is nearer, larger is farther.
	ZeroIsFar   ///< Reverse-Z: larger is nearer, smaller is farther.
};

/** @brief What an occlusion source can say about one candidate. */
enum class OcclusionVerdict : std::uint8_t {
	Visible,  ///< Not proven hidden; draw it.
	Occluded, ///< Proven hidden by geometry the source already knows about.
	Unknown   ///< The source has no answer (empty, stale or not wired); draw it.
};

/**
 * @brief A conservative depth pyramid: level 0 is the image, every level above it is a
 *        farthest-depth and a nearest-depth reduction of its four children.
 *
 * The class owns its pixels. @ref build copies the image once and produces the whole chain, so
 * a frame's test is read-only and can run on several threads. The farthest channel
 * (@ref conservativeDepth) serves occlusion tests, the nearest channel (@ref nearestDepth) a
 * Hi-Z screen-space ray march; see @ref lte_occlusion_nearest.
 */
class MH_LOTTE_API HierarchicalDepthBuffer
{
public:
	/// @brief Constructs an empty buffer; @ref isValid is false.
	HierarchicalDepthBuffer() = default;

	/**
	 * @brief Allocates an empty pyramid for an image size.
	 * @param width Image width in pixels; zero leaves the buffer empty.
	 * @param height Image height in pixels; zero leaves the buffer empty.
	 * @param polarity Which end of the depth range is the near plane.
	 * @param clipDepth Depth range the projection that produced the image uses.
	 */
	HierarchicalDepthBuffer(std::uint32_t width, std::uint32_t height, DepthPolarity polarity,
							Elv::Util::ClipDepthRange clipDepth = Elv::Util::ClipDepthRange::ZeroToOne);

	/**
	 * @brief Re-allocates the pyramid for a new size.
	 * @param width Image width in pixels.
	 * @param height Image height in pixels.
	 * @param polarity Which end of the depth range is the near plane.
	 * @param clipDepth Depth range the projection that produced the image uses.
	 */
	void reset(std::uint32_t width, std::uint32_t height, DepthPolarity polarity,
			   Elv::Util::ClipDepthRange clipDepth = Elv::Util::ClipDepthRange::ZeroToOne);

	/**
	 * @brief Reports whether the pyramid has a level 0 of non-zero size.
	 * @return True after a successful @ref reset.
	 */
	[[nodiscard]] bool isValid() const noexcept { return !levels_.empty(); }

	/**
	 * @brief Copies a depth image and builds the conservative mip chain.
	 * @param depth Window-space depth, `width * height` floats, row 0 at NDC `y = +1`.
	 * @return False when the image does not match the allocated size (the old chain is kept).
	 */
	[[nodiscard]] bool build(std::span<const float> depth);

	/**
	 * @brief Reports whether a depth image has been reduced into the chain.
	 * @return False after @ref reset and before the first successful @ref build.
	 *
	 * An allocated-but-unbuilt chain is full of the reduction's neutral value, which would make
	 * every candidate look "behind" it. The test therefore refuses to answer until a real image
	 * has been reduced, and reports `Unknown` (draw it) instead.
	 */
	[[nodiscard]] bool isBuilt() const noexcept { return built_; }

	/**
	 * @brief Number of mip levels, including level 0.
	 * @return Zero for an empty buffer.
	 */
	[[nodiscard]] std::uint32_t levelCount() const noexcept
	{
		return static_cast<std::uint32_t>(levels_.size());
	}

	/**
	 * @brief Width of one level in texels.
	 * @param level Mip level; out of range returns zero.
	 * @return The width, or zero.
	 */
	[[nodiscard]] std::uint32_t width(std::uint32_t level = 0) const noexcept;

	/**
	 * @brief Height of one level in texels.
	 * @param level Mip level; out of range returns zero.
	 * @return The height, or zero.
	 */
	[[nodiscard]] std::uint32_t height(std::uint32_t level = 0) const noexcept;

	/**
	 * @brief The polarity the chain was built with.
	 * @return The depth polarity.
	 */
	[[nodiscard]] DepthPolarity polarity() const noexcept { return polarity_; }

	/**
	 * @brief The clip-space depth range the image's projection uses.
	 * @return The depth range.
	 */
	[[nodiscard]] Elv::Util::ClipDepthRange clipDepthRange() const noexcept { return clipDepth_; }

	/**
	 * @brief The conservative depth of one texel.
	 * @param level Mip level; out of range returns zero.
	 * @param x Texel column.
	 * @param y Texel row.
	 * @return The farthest depth of that level's texel, or zero when out of range.
	 */
	[[nodiscard]] float conservativeDepth(std::uint32_t level, std::uint32_t x,
										  std::uint32_t y) const noexcept;

	/**
	 * @brief The nearest depth of one texel: the counterpart @ref conservativeDepth does not answer.
	 * @param level Mip level; out of range returns zero.
	 * @param x Texel column.
	 * @param y Texel row.
	 * @return The nearest depth of that level's texel, or zero when out of range.
	 *
	 * A screen-space ray march reads this channel: when the ray is in front of this value at the
	 * tile's far boundary it passes in front of every surface in the tile, so the whole tile is
	 * skipped. Level 0's value is the depth image itself.
	 */
	[[nodiscard]] float nearestDepth(std::uint32_t level, std::uint32_t x,
									 std::uint32_t y) const noexcept;

	/**
	 * @brief Tests a world-space box against the pyramid.
	 * @param bounds Box in world space.
	 * @param viewProjection The projection that produced the depth image.
	 * @return `Occluded` only when the box is behind every tile it covers; `Visible` when any
	 *         part of it may be in front (or the box is off-screen or crosses the eye plane);
	 *         `Unknown` when the pyramid is empty.
	 *
	 * The box's eight corners are projected; the test is conservative on both axes, so a
	 * bounding box that is larger than the object is never wrongly hidden.
	 */
	[[nodiscard]] OcclusionVerdict test(const Elv::Util::Aabb& bounds,
										const glm::mat4& viewProjection) const noexcept;

private:
	/// @brief One mip level: size plus the two row-major reductions.
	struct Level {
		std::uint32_t width = 0;    ///< Level width in texels.
		std::uint32_t height = 0;   ///< Level height in texels.
		std::vector<float> farthest; ///< Row-major conservative (farthest) depths.
		std::vector<float> nearest;  ///< Row-major nearest depths.
	};

	std::vector<Level> levels_; ///< The mip chain.
	bool built_ = false;        ///< True once a depth image has been reduced into the chain.
	DepthPolarity polarity_ = DepthPolarity::ZeroIsNear; ///< Depth direction.
	Elv::Util::ClipDepthRange clipDepth_ = Elv::Util::ClipDepthRange::ZeroToOne; ///< Clip range.
};

/**
 * @brief The seam between "how do we know it is hidden" and "what do we draw".
 *
 * A renderer holds one of these, culls against it, and does not care whether the answer came
 * from a depth pyramid or from a query pool. `Unknown` is not an error: it means "no answer
 * yet", and the only safe response is to draw.
 */
class MH_LOTTE_API OcclusionGate
{
public:
	/// @brief Virtual destructor for the polymorphic gate.
	virtual ~OcclusionGate();

	/// @brief Gates own a device-side resource; copying one would alias it.
	OcclusionGate(const OcclusionGate&) = delete;
	/// @brief Gates own a device-side resource; copying one would alias it.
	OcclusionGate& operator=(const OcclusionGate&) = delete;

	/**
	 * @brief Reports whether the gate has an answer for this frame.
	 * @return False for an empty pyramid, a stale query pool or an unwired source.
	 */
	[[nodiscard]] virtual bool isReady() const noexcept = 0;

	/**
	 * @brief Tests one candidate.
	 * @param bounds World-space bounds of the candidate.
	 * @return `Occluded` only when it is proven hidden; `Visible` and `Unknown` both mean
	 *         "draw it".
	 */
	[[nodiscard]] virtual OcclusionVerdict test(const Elv::Util::Aabb& bounds) const = 0;

protected:
	/// @brief Constructs a gate; only derived classes may create one.
	OcclusionGate() = default;
};

/**
 * @brief The hierarchy as a gate: last frame's depth, tested on the CPU.
 *
 * This is the "more sophisticated than a depth prepass" source from the culling note: a
 * conservative min/max chain over a depth image, sampled on the CPU, needs no query pool, no
 * extra draw and no frame of latency beyond the one the image already has.
 */
class MH_LOTTE_API HierarchicalOcclusionGate final : public OcclusionGate
{
public:
	/**
	 * @brief Binds a pyramid and the matrix that produced it.
	 * @param buffer Pyramid to test against; may be null, which reads as `Unknown`.
	 * @param viewProjection The projection that filled @p buffer; may be null.
	 * @warning Both pointers must outlive the gate; the gate copies neither.
	 */
	HierarchicalOcclusionGate(const HierarchicalDepthBuffer* buffer,
							  const glm::mat4* viewProjection) noexcept;

	/**
	 * @brief Reports whether both the pyramid and the matrix are present.
	 * @return True when @ref test can answer.
	 */
	[[nodiscard]] bool isReady() const noexcept override;

	/**
	 * @brief Tests one candidate against the pyramid.
	 * @param bounds World-space bounds of the candidate.
	 * @return The pyramid's verdict, or `Unknown` when the gate is not ready.
	 */
	[[nodiscard]] OcclusionVerdict test(const Elv::Util::Aabb& bounds) const override;

private:
	const HierarchicalDepthBuffer* buffer_ = nullptr; ///< Borrowed pyramid.
	const glm::mat4* viewProjection_ = nullptr;       ///< Borrowed projection.
};

/**
 * @brief Combines multiple occlusion gates behind one @ref OcclusionGate seam.
 *
 * Returns `Unknown` when no child gate is ready, `Occluded` as soon as any ready child gate
 * proves the box hidden, and `Visible` otherwise. Non-owning: callers retain every child gate.
 */
class MH_LOTTE_API CompositeOcclusionGate final : public OcclusionGate
{
public:
	/// @brief Constructs an empty composite gate.
	CompositeOcclusionGate() = default;

	/**
	 * @brief Appends a non-owning child gate (null pointers are ignored).
	 * @param gate Child gate to consult; must outlive this composite gate.
	 */
	void addGate(const OcclusionGate* gate);
	/// @brief Removes all registered child gates.
	void clear() noexcept;
	/// @brief Number of registered child gates.
	[[nodiscard]] std::size_t gateCount() const noexcept { return gates_.size(); }

	/**
	 * @brief Reports whether at least one registered child gate is ready.
	 * @return True when @ref test can produce a verdict.
	 */
	[[nodiscard]] bool isReady() const noexcept override;
	/**
	 * @brief Tests a box against every ready child gate.
	 * @param bounds World-space bounds of the candidate.
	 * @return `Occluded` if any ready child occludes @p bounds, `Visible` if all ready children
	 *         keep it, or `Unknown` when no child is ready.
	 */
	[[nodiscard]] OcclusionVerdict test(const Elv::Util::Aabb& bounds) const override;

private:
	std::vector<const OcclusionGate*> gates_; ///< Non-owning child gates.
};

/**
 * @brief The query-pool gate: Kaldi occlusion query recording, resolution and multi-frame ring.
 *
 * Supports both single-frame manual recording (`createPool`, `resetRange`, `begin`, `end`,
 * `readResults`) and a multi-frame in-flight ring (`createPool(commands, queryCount, frames)`
 * followed by `beginFrame`, `beginForFrame`, `endForFrame`, `endFrame`), which isolates each
 * in-flight frame's query slots and reads back the oldest slot before resetting it for reuse.
 *
 * @note `test(const Elv::Util::Aabb&)` returns `Unknown` because an `Aabb` carries no query slot
 *       id; query resolved slot verdicts with @ref testQuery.
 */
class MH_LOTTE_API QueryOcclusionGate final : public OcclusionGate
{
public:
	/// @brief Constructs a gate with no query results.
	QueryOcclusionGate() = default;
	/// @brief Destroys the gate.
	~QueryOcclusionGate() override = default;
	/// @brief Moves a gate and rebinds ring readback tags to this instance.
	QueryOcclusionGate(QueryOcclusionGate&& other) noexcept;
	/// @brief Move-assigns a gate and rebinds ring readback tags to this instance.
	QueryOcclusionGate& operator=(QueryOcclusionGate&& other) noexcept;

	/// @brief Resets the result table for @p queryCount query slots.
	void reset(std::size_t queryCount);
	/// @brief Stores the GPU result of @p query (`true` = visible).
	void setQueryResult(std::uint32_t query, bool visible);
	/// @brief Drops every recorded result (start of a new frame).
	void clearResults() noexcept;
	/// @brief Number of queries with a resolved result.
	[[nodiscard]] std::size_t resolvedCount() const noexcept { return resolved; }
	/// @brief True once at least one query result is available.
	[[nodiscard]] bool isReady() const noexcept override { return resolved > 0; }

	/**
	 * @brief Creates the occlusion query pool and result table.
	 * @param commands Command buffer that owns the pool handle.
	 * @param queryCount Number of query slots per frame.
	 * @param framesInFlight Number of ring slots in the pool (clamped to at least 1).
	 * @return True when the pool was created.
	 */
	bool createPool(CommandBuffer& commands, std::size_t queryCount,
			std::uint32_t framesInFlight = 1u);
	/// @brief Number of in-flight frame slots allocated in the ring.
	[[nodiscard]] std::uint32_t frameRingSize() const noexcept { return frameRingSize_; }
	/// @brief Number of local query slots allocated per frame.
	[[nodiscard]] std::size_t slotsPerFrame() const noexcept { return slotsPerFrame_; }
	/// @brief Index of the active ring slot (`0 .. frameRingSize() - 1`).
	[[nodiscard]] std::uint32_t currentFrameSlot() const noexcept { return frameCursor_; }
	/**
	 * @brief First pool query index belonging to @p frameSlot.
	 * @param frameSlot Ring slot index (wrapped modulo @ref frameRingSize).
	 * @return Base query index in the underlying query pool.
	 */
	[[nodiscard]] std::uint32_t frameQueryOffset(std::uint32_t frameSlot) const noexcept;
	/**
	 * @brief Reads back the oldest completed frame in the active ring slot (when warm) and resets
	 *        the slot for this frame's queries.
	 * @param commands Command buffer receiving `ReadQueryResults` and `ResetQueryPool`.
	 */
	void beginFrame(CommandBuffer& commands);
	/**
	 * @brief Records the beginning of local query @p localQuery inside the active frame slot.
	 * @param commands Command buffer owning the pool.
	 * @param localQuery Local slot in `0 .. slotsPerFrame() - 1`.
	 */
	void beginForFrame(CommandBuffer& commands, std::uint32_t localQuery) const;
	/**
	 * @brief Records the end of local query @p localQuery inside the active frame slot.
	 * @param commands Command buffer owning the pool.
	 * @param localQuery Local slot in `0 .. slotsPerFrame() - 1`.
	 */
	void endForFrame(CommandBuffer& commands, std::uint32_t localQuery) const;
	/**
	 * @brief Advances the ring cursor to the next in-flight frame slot.
	 * @param commands Command buffer for the frame (unused for deferred ring readback).
	 */
	void endFrame(CommandBuffer& commands);
	/** @brief Records a reset of @p queryCount queries starting at @p firstQuery. */
	void resetRange(CommandBuffer& commands, std::uint32_t firstQuery = 0,
			std::uint32_t queryCount = 0) const;
	/** @brief Records the beginning of the occlusion interval for @p query. */
	void begin(CommandBuffer& commands, std::uint32_t query) const;
	/** @brief Records the end of the occlusion interval for @p query. */
	void end(CommandBuffer& commands, std::uint32_t query) const;
	/**
	 * @brief Requests results for an earlier frame's query range.
	 * @param commands Command buffer receiving `ReadQueryResults`.
	 * @param firstQuery First query slot to resolve.
	 * @param queryCount Number of slots; `0` resolves the whole table.
	 */
	void readResults(CommandBuffer& commands, std::uint32_t firstQuery = 0,
			 std::uint32_t queryCount = 0) const;
	/** @brief Applies callback values to the result table. */
	void applyQueryResults(const std::uint64_t* values, std::uint32_t count);
	/** @brief The query pool handle, or `0` when no pool was created. */
	[[nodiscard]] Kld::HandleId queryPool() const noexcept { return pool_.id(); }

	/**
	 * @brief Tests one candidate; bounds carry no query id, so this stays `Unknown`.
	 * @param bounds World-space bounds of the candidate.
	 * @return Always `Unknown`; use @ref testQuery for the query-pool answer.
	 */
	[[nodiscard]] OcclusionVerdict test(const Elv::Util::Aabb& bounds) const override;
	/**
	 * @brief Tests query @p query against its resolved result.
	 * @param query Query index to look up.
	 * @return `Visible` for true, `Occluded` for false, `Unknown` when pending/out of range.
	 */
	[[nodiscard]] OcclusionVerdict testQuery(std::uint32_t query) const noexcept;
private:
	struct ReadbackTag {
		QueryOcclusionGate* gate = nullptr;
		std::uint32_t firstQuery = 0u;
		bool ringMode = false;
	};
	void rebindRingTags() noexcept;
	static void queryReadback(const std::uint64_t* values, std::uint32_t count, void* userData);
	static void ringReadback(const std::uint64_t* values, std::uint32_t count, void* userData);
	Lotte::QueryPool pool_;            ///< Owns the backend query pool once created.
	std::vector<std::int8_t> results; ///< -1 pending, 0 occluded, 1 visible.
	std::size_t resolved = 0;
	std::size_t slotsPerFrame_ = 0;
	std::uint32_t frameRingSize_ = 1u;
	std::uint32_t frameCursor_ = 0u;
	std::uint64_t framesRecorded_ = 0u;
	std::vector<std::unique_ptr<ReadbackTag>> ringTags_;
	mutable std::uint32_t lastFirstQuery = 0;  ///< First slot used by the last readResults call.
};

/** @brief One world-space triangle of the low-poly occluder set. */
struct OccluderTriangle {
	glm::vec3 a { 0.0f };
	glm::vec3 b { 0.0f };
	glm::vec3 c { 0.0f };
};

/**
 * @brief Rasterises a low-poly occluder set into the documented window-space depth image.
 * @param triangles World-space occluder triangles.
 * @param width Image width in pixels.
 * @param height Image height in pixels.
 * @param viewProjection Camera view-projection that produces the occluder image.
 * @param polarity Depth direction of the image; defaults to conventional `[0, 1]` depth.
 * @param clipDepth Clip-space depth range of @p viewProjection.
 * @return Row-major depths, row 0 at NDC `y = +1`, initialised to the far plane.
 *
 * This is the bounded software rasteriser §5.11 allows instead of a GPU depth pass. It clips
 * triangles against the near plane, fills pixel centres with linearly interpolated window depth
 * and writes the far-plane value where nothing was drawn, so undrawn pixels occlude nothing.
 * The output can be fed straight into @ref HierarchicalDepthBuffer::build.
 */
[[nodiscard]] MH_LOTTE_API std::vector<float> rasterizeOccluderDepth(
		std::span<const OccluderTriangle> triangles, std::uint32_t width, std::uint32_t height,
		const glm::mat4& viewProjection,
		DepthPolarity polarity = DepthPolarity::ZeroIsNear,
		Elv::Util::ClipDepthRange clipDepth = Elv::Util::ClipDepthRange::ZeroToOne);

/**
 * @brief Culls a list of boxes: frustum first, then the occlusion gate.
 * @param frustum Frustum to reject against.
 * @param gate Optional occlusion gate; null means "frustum only".
 * @param boxes Candidate boxes, in the caller's storage order.
 * @param visible Destination for the surviving indices; its length caps the result.
 * @return The number of indices written.
 *
 * The order matters and is the reason this helper exists: the frustum test is six
 * comparisons and the occlusion test is a projection plus a few texel reads, so the cheaper
 * rejection runs first. A gate that is not ready is skipped entirely rather than asked for
 * `Unknown` per candidate.
 */
MH_LOTTE_API std::size_t cullBoxes(const Elv::Util::Frustum& frustum, const OcclusionGate* gate,
								   std::span<const Elv::Util::Aabb> boxes,
								   std::span<std::uint32_t> visible) noexcept;

/**
 * @brief Culls a list of boxes against a per-candidate verdict array.
 * @param frustum Frustum to reject against; it still runs before the verdicts.
 * @param verdicts One entry per candidate, in @p boxes order; non-zero means the candidate is
 *        known occluded (the Hi-Z trace readback's form). Missing entries have no verdict and
 *        the candidate is kept.
 * @param boxes Candidate boxes, in the caller's storage order.
 * @param visible Destination for the surviving indices; its length caps the result.
 * @return The number of indices written.
 *
 * This is the pull side of `HiZOcclusionConsumer`: a renderer records the Hi-Z trace for its
 * candidate list, receives the verdict readback, and calls this overload with the verdict bytes
 * so occluded candidates are dropped before the draws are recorded. The frustum test runs first
 * for the same reason as the gate overload: it is six comparisons, while a stored verdict is one
 * lookup.
 */
MH_LOTTE_API std::size_t cullBoxes(const Elv::Util::Frustum& frustum,
								   std::span<const std::uint8_t> verdicts,
								   std::span<const Elv::Util::Aabb> boxes,
								   std::span<std::uint32_t> visible) noexcept;

/** @brief Window-depth image and Hi-Z pyramid produced by the occluder depth pass. */
struct OccluderDepthImage {
	std::vector<float> depth;       ///< Row-major window depth, row 0 at NDC +1.
	HierarchicalDepthBuffer hierarchy; ///< Conservative Hi-Z chain over @ref depth.
};

/// @brief CPU reference of the GPU occluder depth pass: rasterise triangles, then build Hi-Z.
[[nodiscard]] MH_LOTTE_API OccluderDepthImage buildOccluderDepthImage(
		std::span<const OccluderTriangle> triangles, std::uint32_t width, std::uint32_t height,
		const glm::mat4& viewProjection,
		DepthPolarity polarity = DepthPolarity::ZeroIsNear,
		Elv::Util::ClipDepthRange clipDepth = Elv::Util::ClipDepthRange::ZeroToOne);

/** @brief Callback that fills @p depth (row-major, width * height) from a GPU readback. */
using OccluderDepthReadback = std::function<bool(std::span<float> depth)>;

/// @brief Runs a GPU depth readback and builds the pyramid; empty depth on readback failure.
[[nodiscard]] MH_LOTTE_API OccluderDepthImage readbackOccluderDepthImage(
		std::uint32_t width, std::uint32_t height, const OccluderDepthReadback& readback,
		DepthPolarity polarity = DepthPolarity::ZeroIsNear,
		Elv::Util::ClipDepthRange clipDepth = Elv::Util::ClipDepthRange::ZeroToOne);

} // namespace Gfx
} // namespace Lotte

#endif // LTEOCCLUSION_HPP