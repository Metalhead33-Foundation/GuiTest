#ifndef LTEFRAMEGRAPHEXECUTOR_HPP
#define LTEFRAMEGRAPHEXECUTOR_HPP
/**
 * @file LteFrameGraphExecutor.hpp
 * @brief Executes compiled @ref Lotte::Gfx::LinearFrameGraph plans into `Kld::GfxOp` command streams.
 *
 * Bridges the CPU-only scheduler in `LteFrameGraph.hpp` to `ResourceFactory`, `RenderTarget`,
 * `StorageTarget` and `Lotte::Buffer`:
 *
 * - **Physical transient aliasing.** Resources assigned the same `FrameGraphAlias::slot` whose
 *   physical descriptors match share a single pooled `RenderTarget`, `StorageTarget` or `Buffer`.
 *   Incompatible descriptors that happen to have identical byte sizes safely receive distinct
 *   physical slots. Pooled allocations stay alive across frames until @ref Lotte::Gfx::FrameGraphExecutor::releaseTransientPool.
 * - **Derived barrier emission.** Every `FrameGraphBarrier` becomes `OpImageBarrier` (including
 *   MRT extra colour attachments and depth when present) or `OpBufferBarrier` immediately before
 *   its consumer pass, deriving Kaldi stages and access masks from `(before, after)` and queue.
 * - **Pass recording.** Invokes each active pass's callback in `executionOrder()`, optionally
 *   bracketed by `DebugLabelBegin`/`DebugLabelEnd` markers whose strings are retained on the
 *   factory until submission. Culled passes are skipped.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteFrameGraph.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Physical descriptor for a transient resource owned by @ref FrameGraphExecutor. */
struct FrameGraphTransientSpec {
	/** @brief Resource category matching the graph declaration. */
	FrameGraphResourceKind kind = FrameGraphResourceKind::RenderTarget;
	/** @brief Render-target description when @ref kind is `RenderTarget`. */
	RenderTargetDescription renderTarget {};
	/** @brief Storage-target description when @ref kind is `Texture`. */
	StorageTargetDescription storageTarget {};
	/** @brief Byte size when @ref kind is `Buffer`. */
	std::uint32_t bufferBytes = 0;
	/** @brief `Kld::BufferUsage` bitmask when @ref kind is `Buffer`. */
	std::uint32_t bufferPolicy = 0;
};

/** @brief Resolved physical binding exposed to pass callbacks during execution. */
struct FrameGraphBoundResource {
	/** @brief Resource kind. */
	FrameGraphResourceKind kind = FrameGraphResourceKind::Buffer;
	/** @brief Primary colour image handle, storage image handle, or buffer handle. */
	Kld::HandleId handle = 0;
	/** @brief Optional depth image handle for `RenderTarget` bindings. */
	Kld::HandleId depthHandle = 0;
	/** @brief Non-owning render-target pointer when backed by a `RenderTarget`. */
	RenderTarget* renderTarget = nullptr;
	/** @brief Non-owning storage-target pointer when backed by a `StorageTarget`. */
	StorageTarget* storageTarget = nullptr;
	/** @brief Buffer byte size when @ref kind is `Buffer`. */
	std::uint32_t bufferSize = 0;
	/** @brief True when this resource shared its physical allocation with another transient. */
	bool aliased = false;
	/** @brief Graph alias slot index assigned by `LinearFrameGraph::aliases()`. */
	std::uint32_t aliasSlot = 0;
};

/** @brief Summary metrics reported by @ref FrameGraphExecutor::execute(). */
struct FrameGraphExecutionStats {
	/** @brief Active passes executed. */
	std::uint32_t passesExecuted = 0;
	/** @brief Dead passes skipped because `LinearFrameGraph` culled them. */
	std::uint32_t passesCulled = 0;
	/** @brief `OpImageBarrier` commands emitted. */
	std::uint32_t imageBarriersEmitted = 0;
	/** @brief `OpBufferBarrier` commands emitted. */
	std::uint32_t bufferBarriersEmitted = 0;
	/** @brief Distinct physical transient pool slots used in this frame. */
	std::uint32_t transientSlotsAllocated = 0;
	/** @brief Transient resources that reused an already-allocated physical slot this frame. */
	std::uint32_t transientResourcesAliased = 0;
};

/** @brief Per-pass execution view passed to @ref FrameGraphExecutor::PassCallback. */
class MH_LOTTE_API FrameGraphExecutionContext {
public:
	/** @brief Returns the physical binding for @p id, or null when unbound. */
	[[nodiscard]] const FrameGraphBoundResource* resource(FrameGraphResourceId id) const noexcept;
	/** @brief Returns the primary Kaldi handle for @p id, or `0`. */
	[[nodiscard]] Kld::HandleId handleOf(FrameGraphResourceId id) const noexcept;
	/** @brief Returns the `RenderTarget` bound to @p id, or null. */
	[[nodiscard]] RenderTarget* renderTargetOf(FrameGraphResourceId id) const noexcept;
	/** @brief Returns the `StorageTarget` bound to @p id, or null. */
	[[nodiscard]] StorageTarget* storageTargetOf(FrameGraphResourceId id) const noexcept;
	/** @brief Index of the pass currently executing. */
	[[nodiscard]] std::uint32_t passIndex() const noexcept { return passIndex_; }
	/** @brief Name of the pass currently executing. */
	[[nodiscard]] std::string_view passName() const noexcept { return passName_; }

private:
	friend class FrameGraphExecutor;
	const std::unordered_map<FrameGraphResourceId, FrameGraphBoundResource>* bindings_ = nullptr;
	std::uint32_t passIndex_ = 0;
	std::string_view passName_;
};

/** @brief Translates compiled @ref LinearFrameGraph plans into recorded Kaldi commands. */
class MH_LOTTE_API FrameGraphExecutor {
public:
	/** @brief Pass recording callback invoked in compiled execution order. */
	using PassCallback = std::function<void(CommandBuffer&, const FrameGraphExecutionContext&)>;

	/** @brief Constructs an executor borrowing @p factory (must outlive the executor). */
	explicit FrameGraphExecutor(ResourceFactory& factory);
	~FrameGraphExecutor();

	FrameGraphExecutor(const FrameGraphExecutor&) = delete;
	FrameGraphExecutor& operator=(const FrameGraphExecutor&) = delete;
	FrameGraphExecutor(FrameGraphExecutor&&) = delete;
	FrameGraphExecutor& operator=(FrameGraphExecutor&&) = delete;

	/** @brief Binds an externally owned resource handle/target to @p id. */
	void bindExternal(FrameGraphResourceId id, FrameGraphBoundResource binding);
	/** @brief Registers the physical descriptor for a transient graph resource. */
	void registerTransient(FrameGraphResourceId id, const FrameGraphTransientSpec& spec);
	/** @brief Registers or replaces the recording callback for @p passId. */
	void setPassCallback(std::uint32_t passId, PassCallback callback);

	/** @brief Enables or disables `DebugLabelBegin`/`DebugLabelEnd` markers per pass. */
	void setEmitDebugLabels(bool enabled) noexcept { emitDebugLabels_ = enabled; }
	/** @brief Whether pass debug labels are emitted. */
	[[nodiscard]] bool emitDebugLabels() const noexcept { return emitDebugLabels_; }

	/**
	 * @brief Clears per-frame external bindings, transient descriptors and callbacks.
	 *
	 * Keeps the physical transient pool alive so matching targets are reused next frame.
	 */
	void clearFrameBindings();

	/** @brief Releases all pooled physical transient resources owned by this executor. */
	void releaseTransientPool();

	/**
	 * @brief Allocates/aliases transients, emits derived barriers and invokes active passes.
	 * @param graph Successfully compiled @ref LinearFrameGraph.
	 * @return Execution and aliasing metrics for this invocation.
	 */
	FrameGraphExecutionStats execute(const LinearFrameGraph& graph);

private:
	struct PooledRenderTarget {
		RenderTargetDescription desc;
		RenderTarget target;
		std::uint32_t assignedAliasSlot = 0;
		bool hasAliasSlot = false;
		bool usedThisFrame = false;
	};
	struct PooledStorageTarget {
		StorageTargetDescription desc;
		StorageTarget target;
		std::uint32_t assignedAliasSlot = 0;
		bool hasAliasSlot = false;
		bool usedThisFrame = false;
	};
	struct PooledBuffer {
		std::uint32_t bytes = 0;
		std::uint32_t policy = 0;
		Lotte::Buffer buffer;
		std::uint32_t assignedAliasSlot = 0;
		bool hasAliasSlot = false;
		bool usedThisFrame = false;
	};

	static bool compatibleRenderTarget(const RenderTargetDescription& a,
									   const RenderTargetDescription& b) noexcept;
	static bool compatibleStorageTarget(const StorageTargetDescription& a,
										const StorageTargetDescription& b) noexcept;

	ResourceFactory* factory_ = nullptr;
	bool emitDebugLabels_ = true;

	std::unordered_map<FrameGraphResourceId, FrameGraphBoundResource> externalBindings_;
	std::unordered_map<FrameGraphResourceId, FrameGraphTransientSpec> transientSpecs_;
	std::unordered_map<std::uint32_t, PassCallback> passCallbacks_;

	std::vector<PooledRenderTarget> renderTargetPool_;
	std::vector<PooledStorageTarget> storageTargetPool_;
	std::vector<PooledBuffer> bufferPool_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEFRAMEGRAPHEXECUTOR_HPP
