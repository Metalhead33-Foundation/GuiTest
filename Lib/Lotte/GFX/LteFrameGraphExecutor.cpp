#include <Lotte/GFX/LteFrameGraphExecutor.hpp>
#include <algorithm>
#include <unordered_set>

namespace Lotte {
namespace Gfx {

namespace {

struct BarrierParams {
	Kld::ResourceState oldState = Kld::ResourceState::Undefined;
	Kld::ResourceState newState = Kld::ResourceState::Undefined;
	std::uint32_t srcStages = Kld::PIPELINE_STAGE_TOP_OF_PIPE;
	std::uint32_t dstStages = Kld::PIPELINE_STAGE_BOTTOM_OF_PIPE;
	std::uint32_t srcAccess = Kld::ACCESS_NONE;
	std::uint32_t dstAccess = Kld::ACCESS_NONE;
};

BarrierParams barrierParamsFor(const FrameGraphBarrier& barrier,
							   FrameGraphResourceKind kind,
							   FrameGraphQueue consumerQueue) noexcept
{
	BarrierParams p;
	const bool consumerCompute = (consumerQueue == FrameGraphQueue::Compute);
	const std::uint32_t readStages = consumerCompute
		? Kld::PIPELINE_STAGE_COMPUTE_SHADER
		: (Kld::PIPELINE_STAGE_VERTEX_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER);
	const std::uint32_t writeStages = (kind == FrameGraphResourceKind::RenderTarget)
		? Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT
		: (consumerCompute ? Kld::PIPELINE_STAGE_COMPUTE_SHADER
						   : Kld::PIPELINE_STAGE_FRAGMENT_SHADER);
	const std::uint32_t writeAccess = (kind == FrameGraphResourceKind::RenderTarget)
		? Kld::ACCESS_COLOR_ATTACHMENT_WRITE
		: Kld::ACCESS_SHADER_WRITE;
	const Kld::ResourceState writeState = (kind == FrameGraphResourceKind::RenderTarget)
		? Kld::ResourceState::ColorAttachment
		: Kld::ResourceState::ShaderWrite;

	if (barrier.before == FrameGraphAccess::Write && barrier.after == FrameGraphAccess::Read) {
		p.oldState = writeState;
		p.newState = Kld::ResourceState::ShaderRead;
		p.srcStages = (kind == FrameGraphResourceKind::RenderTarget)
			? Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT
			: (Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER);
		p.dstStages = readStages;
		p.srcAccess = writeAccess;
		p.dstAccess = Kld::ACCESS_SHADER_READ;
	} else if (barrier.before == FrameGraphAccess::Read && barrier.after == FrameGraphAccess::Write) {
		p.oldState = Kld::ResourceState::ShaderRead;
		p.newState = writeState;
		p.srcStages = Kld::PIPELINE_STAGE_VERTEX_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER
			| Kld::PIPELINE_STAGE_COMPUTE_SHADER;
		p.dstStages = writeStages;
		p.srcAccess = Kld::ACCESS_SHADER_READ;
		p.dstAccess = writeAccess;
	} else {
		p.oldState = writeState;
		p.newState = writeState;
		p.srcStages = (kind == FrameGraphResourceKind::RenderTarget)
			? Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT
			: (Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER);
		p.dstStages = writeStages;
		p.srcAccess = writeAccess;
		p.dstAccess = writeAccess;
	}
	return p;
}

} // namespace

const FrameGraphBoundResource* FrameGraphExecutionContext::resource(
	FrameGraphResourceId id) const noexcept
{
	if (bindings_ == nullptr) {
		return nullptr;
	}
	const auto it = bindings_->find(id);
	return it == bindings_->end() ? nullptr : &it->second;
}

Kld::HandleId FrameGraphExecutionContext::handleOf(FrameGraphResourceId id) const noexcept
{
	const FrameGraphBoundResource* bound = resource(id);
	return bound != nullptr ? bound->handle : 0;
}

RenderTarget* FrameGraphExecutionContext::renderTargetOf(FrameGraphResourceId id) const noexcept
{
	const FrameGraphBoundResource* bound = resource(id);
	return bound != nullptr ? bound->renderTarget : nullptr;
}

StorageTarget* FrameGraphExecutionContext::storageTargetOf(FrameGraphResourceId id) const noexcept
{
	const FrameGraphBoundResource* bound = resource(id);
	return bound != nullptr ? bound->storageTarget : nullptr;
}

FrameGraphExecutor::FrameGraphExecutor(ResourceFactory& factory)
	: factory_(&factory)
{
}

FrameGraphExecutor::~FrameGraphExecutor() = default;

void FrameGraphExecutor::bindExternal(FrameGraphResourceId id, FrameGraphBoundResource binding)
{
	externalBindings_[id] = binding;
}

void FrameGraphExecutor::registerTransient(FrameGraphResourceId id,
										   const FrameGraphTransientSpec& spec)
{
	transientSpecs_[id] = spec;
}

void FrameGraphExecutor::setPassCallback(std::uint32_t passId, PassCallback callback)
{
	passCallbacks_[passId] = std::move(callback);
}

void FrameGraphExecutor::clearFrameBindings()
{
	externalBindings_.clear();
	transientSpecs_.clear();
	passCallbacks_.clear();
}

void FrameGraphExecutor::releaseTransientPool()
{
	renderTargetPool_.clear();
	storageTargetPool_.clear();
	bufferPool_.clear();
}

bool FrameGraphExecutor::compatibleRenderTarget(const RenderTargetDescription& a,
												const RenderTargetDescription& b) noexcept
{
	return a.width == b.width && a.height == b.height
		&& a.colorFormat == b.colorFormat
		&& a.extraColorFormats == b.extraColorFormats
		&& a.mipLevels == b.mipLevels
		&& a.sampleable == b.sampleable
		&& a.samples == b.samples
		&& a.storage == b.storage
		&& a.depth == b.depth
		&& a.externalDepth == b.externalDepth
		&& a.depthFormat == b.depthFormat;
}

bool FrameGraphExecutor::compatibleStorageTarget(const StorageTargetDescription& a,
												 const StorageTargetDescription& b) noexcept
{
	return a.width == b.width && a.height == b.height
		&& a.format == b.format
		&& a.mipLevels == b.mipLevels;
}

FrameGraphExecutionStats FrameGraphExecutor::execute(const LinearFrameGraph& graph)
{
	FrameGraphExecutionStats stats;
	const std::span<const std::uint32_t> order = graph.executionOrder();
	stats.passesCulled = static_cast<std::uint32_t>(graph.culledPasses().size());
	if (order.empty()) {
		return stats;
	}

	const std::span<const FrameGraphPassDesc> passes = graph.passes();
	std::unordered_set<FrameGraphResourceId> activeResources;
	for (const std::uint32_t passId : order) {
		if (passId >= passes.size()) {
			continue;
		}
		for (const FrameGraphResourceId id : passes[passId].reads) {
			activeResources.insert(id);
		}
		for (const FrameGraphResourceId id : passes[passId].writes) {
			activeResources.insert(id);
		}
	}

	std::unordered_map<FrameGraphResourceId, std::uint32_t> aliasSlotOf;
	for (const FrameGraphAlias& alias : graph.aliases()) {
		aliasSlotOf[alias.resource] = alias.slot;
	}

	for (auto& entry : renderTargetPool_) {
		entry.usedThisFrame = false;
		entry.hasAliasSlot = false;
	}
	for (auto& entry : storageTargetPool_) {
		entry.usedThisFrame = false;
		entry.hasAliasSlot = false;
	}
	for (auto& entry : bufferPool_) {
		entry.usedThisFrame = false;
		entry.hasAliasSlot = false;
	}

	std::unordered_map<FrameGraphResourceId, FrameGraphBoundResource> bindings = externalBindings_;

	// Deterministic resource order so aliasing assignment is reproducible frame to frame.
	std::vector<FrameGraphResourceId> transientIds;
	transientIds.reserve(transientSpecs_.size());
	for (const auto& [id, spec] : transientSpecs_) {
		if (bindings.find(id) != bindings.end()) {
			continue;
		}
		if (activeResources.find(id) == activeResources.end()) {
			continue;
		}
		transientIds.push_back(id);
	}
	std::sort(transientIds.begin(), transientIds.end());

	for (const FrameGraphResourceId id : transientIds) {
		const FrameGraphTransientSpec& spec = transientSpecs_.at(id);
		const auto aliasIt = aliasSlotOf.find(id);
		const bool hasAlias = (aliasIt != aliasSlotOf.end());
		const std::uint32_t slot = hasAlias ? aliasIt->second : 0u;

		FrameGraphBoundResource bound;
		bound.kind = spec.kind;
		bound.aliasSlot = slot;

		if (spec.kind == FrameGraphResourceKind::RenderTarget) {
			PooledRenderTarget* chosen = nullptr;
			if (hasAlias) {
				for (auto& entry : renderTargetPool_) {
					if (entry.usedThisFrame && entry.hasAliasSlot
						&& entry.assignedAliasSlot == slot
						&& compatibleRenderTarget(entry.desc, spec.renderTarget)) {
						chosen = &entry;
						bound.aliased = true;
						++stats.transientResourcesAliased;
						break;
					}
				}
			}
			if (chosen == nullptr) {
				for (auto& entry : renderTargetPool_) {
					if (!entry.usedThisFrame
						&& compatibleRenderTarget(entry.desc, spec.renderTarget)) {
						chosen = &entry;
						break;
					}
				}
			}
			if (chosen == nullptr) {
				PooledRenderTarget created;
				created.desc = spec.renderTarget;
				created.target = RenderTarget::create(*factory_, spec.renderTarget);
				renderTargetPool_.push_back(std::move(created));
				chosen = &renderTargetPool_.back();
			}
			if (!chosen->usedThisFrame) {
				++stats.transientSlotsAllocated;
			}
			chosen->usedThisFrame = true;
			if (hasAlias) {
				chosen->hasAliasSlot = true;
				chosen->assignedAliasSlot = slot;
			}
			bound.renderTarget = &chosen->target;
			bound.handle = chosen->target.colorImage().id();
			bound.depthHandle = chosen->target.depthImage().id();
		} else if (spec.kind == FrameGraphResourceKind::Texture) {
			PooledStorageTarget* chosen = nullptr;
			if (hasAlias) {
				for (auto& entry : storageTargetPool_) {
					if (entry.usedThisFrame && entry.hasAliasSlot
						&& entry.assignedAliasSlot == slot
						&& compatibleStorageTarget(entry.desc, spec.storageTarget)) {
						chosen = &entry;
						bound.aliased = true;
						++stats.transientResourcesAliased;
						break;
					}
				}
			}
			if (chosen == nullptr) {
				for (auto& entry : storageTargetPool_) {
					if (!entry.usedThisFrame
						&& compatibleStorageTarget(entry.desc, spec.storageTarget)) {
						chosen = &entry;
						break;
					}
				}
			}
			if (chosen == nullptr) {
				PooledStorageTarget created;
				created.desc = spec.storageTarget;
				created.target = StorageTarget::create(*factory_, spec.storageTarget);
				storageTargetPool_.push_back(std::move(created));
				chosen = &storageTargetPool_.back();
			}
			if (!chosen->usedThisFrame) {
				++stats.transientSlotsAllocated;
			}
			chosen->usedThisFrame = true;
			if (hasAlias) {
				chosen->hasAliasSlot = true;
				chosen->assignedAliasSlot = slot;
			}
			bound.storageTarget = &chosen->target;
			bound.handle = chosen->target.imageHandle();
		} else {
			PooledBuffer* chosen = nullptr;
			if (hasAlias) {
				for (auto& entry : bufferPool_) {
					if (entry.usedThisFrame && entry.hasAliasSlot
						&& entry.assignedAliasSlot == slot
						&& entry.policy == spec.bufferPolicy
						&& entry.bytes >= spec.bufferBytes) {
						chosen = &entry;
						bound.aliased = true;
						++stats.transientResourcesAliased;
						break;
					}
				}
			}
			if (chosen == nullptr) {
				for (auto& entry : bufferPool_) {
					if (!entry.usedThisFrame && entry.policy == spec.bufferPolicy
						&& entry.bytes >= spec.bufferBytes) {
						chosen = &entry;
						break;
					}
				}
			}
			if (chosen == nullptr) {
				PooledBuffer created;
				created.bytes = std::max<std::uint32_t>(1u, spec.bufferBytes);
				created.policy = spec.bufferPolicy;
				created.buffer = factory_->createBuffer(created.bytes, created.policy);
				bufferPool_.push_back(std::move(created));
				chosen = &bufferPool_.back();
			}
			if (!chosen->usedThisFrame) {
				++stats.transientSlotsAllocated;
			}
			chosen->usedThisFrame = true;
			if (hasAlias) {
				chosen->hasAliasSlot = true;
				chosen->assignedAliasSlot = slot;
			}
			bound.handle = chosen->buffer.id();
			bound.bufferSize = chosen->bytes;
		}

		bindings[id] = bound;
	}

	CommandBuffer& commands = factory_->commands();
	const std::span<const FrameGraphBarrier> barriers = graph.barriers();
	for (const std::uint32_t passId : order) {
		if (passId >= passes.size()) {
			continue;
		}
		const FrameGraphPassDesc& pass = passes[passId];
		for (const FrameGraphBarrier& barrier : barriers) {
			if (barrier.pass != passId) {
				continue;
			}
			const auto found = bindings.find(barrier.resource);
			if (found == bindings.end() || found->second.handle == 0) {
				continue;
			}
			const FrameGraphBoundResource& res = found->second;
			const BarrierParams params = barrierParamsFor(barrier, res.kind, pass.queue);
			if (res.kind == FrameGraphResourceKind::Buffer) {
				commands.push({ Kld::Opcode::BufferBarrier,
					{ .opBufferBarrier = {
						res.handle, 0u, res.bufferSize,
						params.srcStages, params.dstStages,
						params.srcAccess, params.dstAccess
					} } });
				++stats.bufferBarriersEmitted;
			} else {
				recordImageBarrier(commands, res.handle, params.oldState, params.newState,
					params.srcStages, params.dstStages, params.srcAccess, params.dstAccess);
				++stats.imageBarriersEmitted;
				if (res.renderTarget != nullptr) {
					const std::size_t count = res.renderTarget->colorAttachmentCount();
					for (std::size_t idx = 1; idx < count; ++idx) {
						const Kld::HandleId extra = res.renderTarget->colorImage(idx).id();
						if (extra != 0) {
							recordImageBarrier(commands, extra, params.oldState, params.newState,
								params.srcStages, params.dstStages, params.srcAccess, params.dstAccess);
							++stats.imageBarriersEmitted;
						}
					}
					if (res.depthHandle != 0) {
						const Kld::ResourceState depthOld = (barrier.before == FrameGraphAccess::Write)
							? Kld::ResourceState::DepthStencilAttachment
							: Kld::ResourceState::ShaderRead;
						const Kld::ResourceState depthNew = (barrier.after == FrameGraphAccess::Read)
							? Kld::ResourceState::ShaderRead
							: Kld::ResourceState::DepthStencilAttachment;
						const std::uint32_t depthSrcStage = (barrier.before == FrameGraphAccess::Write)
							? Kld::PIPELINE_STAGE_LATE_FRAGMENT_TESTS
							: params.srcStages;
						const std::uint32_t depthSrcAccess = (barrier.before == FrameGraphAccess::Write)
							? Kld::ACCESS_DEPTH_STENCIL_WRITE
							: params.srcAccess;
						const std::uint32_t depthDstStage = (barrier.after == FrameGraphAccess::Read)
							? params.dstStages
							: Kld::PIPELINE_STAGE_EARLY_FRAGMENT_TESTS;
						const std::uint32_t depthDstAccess = (barrier.after == FrameGraphAccess::Read)
							? Kld::ACCESS_SHADER_READ
							: Kld::ACCESS_DEPTH_STENCIL_WRITE;
						recordImageBarrier(commands, res.depthHandle, depthOld, depthNew,
							depthSrcStage, depthDstStage, depthSrcAccess, depthDstAccess);
						++stats.imageBarriersEmitted;
					}
				}
			}
		}

		if (emitDebugLabels_) {
			auto label = std::make_shared<std::string>(pass.name);
			const char* text = label->c_str();
			factory_->retain(std::move(label));
			Kld::OpDebugLabelBegin begin {};
			begin.name = text;
			begin.color[0] = 0.25f;
			begin.color[1] = 0.55f;
			begin.color[2] = 0.85f;
			begin.color[3] = 1.0f;
			commands.push({ Kld::Opcode::DebugLabelBegin, { .opDebugLabelBegin = begin } });
		}

		if (const auto cb = passCallbacks_.find(passId); cb != passCallbacks_.end() && cb->second) {
			FrameGraphExecutionContext ctx;
			ctx.bindings_ = &bindings;
			ctx.passIndex_ = passId;
			ctx.passName_ = pass.name;
			cb->second(commands, ctx);
		}

		if (emitDebugLabels_) {
			commands.push({ Kld::Opcode::DebugLabelEnd, { .opDebugLabelEnd = { 0 } } });
		}
		++stats.passesExecuted;
	}

	return stats;
}

} // namespace Gfx
} // namespace Lotte
