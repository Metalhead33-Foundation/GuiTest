/**
 * @file VkExecutorResources.cpp
 * @brief Buffer, texture, image, sampler and framebuffer handlers for the Vulkan executor.
 *
 * @section kaldivk_resources_layout Image layout
 *
 * Every image the executor owns lives in `VK_IMAGE_LAYOUT_GENERAL` for its whole
 * life. `GENERAL` is the only layout that is simultaneously valid as a colour or
 * depth/stencil attachment, as a sampled image, as a storage image and as a copy
 * source/destination, so a single transition per image after creation removes an
 * entire class of per-command layout bookkeeping. The cost is some loss of
 * optimal-layout tiling on some drivers; a production backend should track the
 * portable `Kld::ResourceState` per subresource instead.
 *
 * @section kaldivk_resources_upload Uploads
 *
 * Uploads go through a temporary `HOST_VISIBLE` staging buffer recorded into the
 * same command buffer. The buffer is retired through the executor's deferred list,
 * so it is destroyed only after the queue is idle.
 */
#include "VkCommandExecutor.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

namespace Vk {

namespace {

// Vulkan 1.2 render-pass-2 / depth-stencil-resolve ABI. glad's bundled Vulkan 1.0 header
// predates these types, but their layouts are stable and the device extension is enabled
// dynamically by VkContext when the device advertises it. Keeping the local declarations here
// avoids requiring a Vulkan 1.2 header for the Vulkan 1.0 baseline build.
struct ResolveAttachmentDescription2 {
	VkStructureType sType;
	const void* pNext;
	std::uint32_t flags;
	VkFormat format;
	VkSampleCountFlagBits samples;
	VkAttachmentLoadOp loadOp;
	VkAttachmentStoreOp storeOp;
	VkAttachmentLoadOp stencilLoadOp;
	VkAttachmentStoreOp stencilStoreOp;
	VkImageLayout initialLayout;
	VkImageLayout finalLayout;
};

struct ResolveSubpassDescription2 {
	VkStructureType sType;
	const void* pNext;
	std::uint32_t flags;
	VkPipelineBindPoint pipelineBindPoint;
	std::uint32_t viewMask;
	std::uint32_t inputAttachmentCount;
	const VkAttachmentReference2* pInputAttachments;
	std::uint32_t colorAttachmentCount;
	const VkAttachmentReference2* pColorAttachments;
	const VkAttachmentReference2* pResolveAttachments;
	const VkAttachmentReference2* pDepthStencilAttachment;
	std::uint32_t preserveAttachmentCount;
	const std::uint32_t* pPreserveAttachments;
};

struct ResolveSubpassDependency2 {
	VkStructureType sType;
	const void* pNext;
	std::uint32_t srcSubpass;
	std::uint32_t dstSubpass;
	VkPipelineStageFlags srcStageMask;
	VkPipelineStageFlags dstStageMask;
	VkAccessFlags srcAccessMask;
	VkAccessFlags dstAccessMask;
	VkDependencyFlags dependencyFlags;
	std::int32_t viewOffset;
};

struct ResolveRenderPassCreateInfo2 {
	VkStructureType sType;
	const void* pNext;
	std::uint32_t flags;
	std::uint32_t attachmentCount;
	const ResolveAttachmentDescription2* pAttachments;
	std::uint32_t subpassCount;
	const ResolveSubpassDescription2* pSubpasses;
	std::uint32_t dependencyCount;
	const ResolveSubpassDependency2* pDependencies;
	std::uint32_t correlatedViewMaskCount;
	const std::uint32_t* pCorrelatedViewMasks;
};

struct ResolveDepthStencilResolve {
	VkStructureType sType;
	const void* pNext;
	std::uint32_t depthResolveMode;
	std::uint32_t stencilResolveMode;
	const VkAttachmentReference2* pDepthStencilResolveAttachment;
};

using PFN_vkCreateRenderPass2KHR = VkResult(VKAPI_PTR*)(VkDevice,
	const ResolveRenderPassCreateInfo2*, const VkAllocationCallbacks*, VkRenderPass*);

constexpr VkStructureType kAttachmentDescription2Type = static_cast<VkStructureType>(1000109000);
constexpr VkStructureType kAttachmentReference2Type = static_cast<VkStructureType>(1000109001);
constexpr VkStructureType kSubpassDescription2Type = static_cast<VkStructureType>(1000109002);
constexpr VkStructureType kRenderPassCreateInfo2Type = static_cast<VkStructureType>(1000109004);
constexpr VkStructureType kDepthStencilResolveType = static_cast<VkStructureType>(1000199001);
constexpr std::uint32_t kResolveModeSampleZero = 1u;


/** @brief Size of mip level @p level on an axis of @p size texels. */
std::uint32_t mipExtent(std::uint32_t size, unsigned level) noexcept
{
	const std::uint32_t shifted = level >= 32 ? 0u : size >> level;
	return shifted == 0 ? 1u : shifted;
}

/** @brief Number of mip levels a full chain of @p size texels has. */
std::uint32_t fullMipCount(std::uint32_t size) noexcept
{
	std::uint32_t levels = 1;
	while (size > 1) {
		size >>= 1;
		++levels;
	}
	return levels;
}

/** @brief Bytes of one block of a block-compressed format, or @c 0. */
std::uint32_t blockByteSize(Kld::TextureFormat format) noexcept
{
	// The block geometry lives in Euphemy's format table, so the DDS/PKM/ASTC readers, the three
	// backends and the tests cannot disagree about how big a block is.
	return static_cast<std::uint32_t>(blockCompressionLayout(format).byteSize);
}

/** @brief Vulkan sample count for a Kaldi sample count. */
VkSampleCountFlagBits sampleCount(std::uint8_t samples) noexcept
{
	switch (samples) {
		case 2: return VK_SAMPLE_COUNT_2_BIT;
		case 4: return VK_SAMPLE_COUNT_4_BIT;
		case 8: return VK_SAMPLE_COUNT_8_BIT;
		case 16: return VK_SAMPLE_COUNT_16_BIT;
		case 32: return VK_SAMPLE_COUNT_32_BIT;
		case 64: return VK_SAMPLE_COUNT_64_BIT;
		default: return VK_SAMPLE_COUNT_1_BIT;
	}
}

/** @brief Rounds @p value up to the next multiple of @p alignment. */
std::uint32_t alignUp(std::uint32_t value, std::uint32_t alignment) noexcept
{
	if (alignment == 0) {
		return value;
	}
	return ((value + alignment - 1) / alignment) * alignment;
}

/** @brief Destroys the Vulkan objects of a partially or fully built image. */
void destroyImageObjects(VmaAllocator allocator, VkDevice device, VkTextureObject& object) noexcept
{
	for (const auto& entry : object.sliceViews) {
		if (entry.second != VK_NULL_HANDLE) {
			vkDestroyImageView(device, entry.second, nullptr);
		}
	}
	if (object.view != VK_NULL_HANDLE) {
		vkDestroyImageView(device, object.view, nullptr);
	}
	if (object.image != VK_NULL_HANDLE || object.allocation != VK_NULL_HANDLE) {
		vmaDestroyImage(allocator, object.image, object.allocation);
	}
	object = VkTextureObject {};
}

/** @brief Presentation of one policy word: zero keeps (Load/Store), one discards (DontCare). */
constexpr std::uint32_t kPassOpKeep = 0u;
constexpr std::uint32_t kPassOpDiscard = 1u;

/**
 * @brief Encodes a Kaldi attachment policy into the variant key.
 *
 * Narrowed to "keep" or "discard" because that is all Vulkan distinguishes once Lotte's clears
 * are issued as clears: a `Clear` loads nothing, so it is the same render-pass variant as
 * `DontCare`.
 */
std::uint32_t encodeLoadPolicy(Kld::AttachmentLoadOp op) noexcept
{
	return op == Kld::AttachmentLoadOp::Load ? kPassOpKeep : kPassOpDiscard;
}

/** @brief Encodes a Kaldi store policy into the variant key. */
std::uint32_t encodeStorePolicy(Kld::AttachmentStoreOp op) noexcept
{
	return op == Kld::AttachmentStoreOp::Store ? kPassOpKeep : kPassOpDiscard;
}

/**
 * @brief Appends the subpass list and the dependency list to a pass policy signature.
 *
 * A zero subpass count means "the implicit single subpass" and a zero dependency count "the
 * default external-to-subpass-0 dependency", so a descriptor that states neither hashes the same
 * as the base pass. Each list is count-prefixed; a subpass adds its colour indices and a
 * `usesDepthStencil` flag, a dependency its two subpass indices and the four stage/access masks.
 */
void appendPassLayout(std::vector<std::uint32_t>& policy, const Kld::RenderPassDescriptor* descriptor)
{
	if (descriptor == nullptr || descriptor->subpasses == nullptr || descriptor->subpassCount == 0u) {
		policy.push_back(0u);
	} else {
		policy.push_back(descriptor->subpassCount);
		for (std::uint32_t index = 0; index < descriptor->subpassCount; ++index) {
			const Kld::RenderPassSubpass& subpass = descriptor->subpasses[index];
			policy.push_back(subpass.colorAttachmentCount);
			for (std::uint32_t colour = 0; colour < subpass.colorAttachmentCount; ++colour) {
				policy.push_back(subpass.colorAttachmentIndices[colour]);
			}
			policy.push_back(subpass.usesDepthStencil ? 1u : 0u);
			policy.push_back(subpass.inputAttachmentCount);
			for (std::uint32_t input = 0; input < subpass.inputAttachmentCount; ++input) {
				policy.push_back(subpass.inputAttachmentIndices[input]);
			}
		}
	}
	if (descriptor == nullptr || descriptor->dependencies == nullptr || descriptor->dependencyCount == 0u) {
		policy.push_back(0u);
	} else {
		policy.push_back(descriptor->dependencyCount);
		for (std::uint32_t index = 0; index < descriptor->dependencyCount; ++index) {
			const Kld::RenderPassDependency& dependency = descriptor->dependencies[index];
			policy.push_back(dependency.srcSubpass);
			policy.push_back(dependency.dstSubpass);
			policy.push_back(dependency.srcStageMask);
			policy.push_back(dependency.dstStageMask);
			policy.push_back(dependency.srcAccessMask);
			policy.push_back(dependency.dstAccessMask);
		}
	}
}

/**
 * @brief The policy of the base pass: LOAD/STORE everywhere, one implicit subpass.
 *
 * A stencil-only depth attachment is the exception the base pass always had: its depth aspect
 * is never loaded or stored (the stencil aspect is). The layout is two words per colour
 * attachment in index order, then the depth attachment's depth and stencil load/store, then the
 * implicit subpass and dependency lists.
 */
std::vector<std::uint32_t> basePassPolicy(const VkFramebufferObject& target)
{
	std::vector<std::uint32_t> policy(target.colorFormats.size() * 2u + 4u, kPassOpKeep);
	if (target.stencilOnly) {
		const std::size_t depth = target.colorFormats.size() * 2u;
		policy[depth] = kPassOpDiscard;
		policy[depth + 1u] = kPassOpDiscard;
	}
	appendPassLayout(policy, nullptr);
	return policy;
}

/** @brief The full pass policy a `BeginRenderPass` descriptor asks for. */
std::vector<std::uint32_t> descriptorPolicy(const VkFramebufferObject& target,
		const Kld::RenderPassDescriptor& descriptor)
{
	std::vector<std::uint32_t> policy(target.colorFormats.size() * 2u + 4u, kPassOpKeep);
	if (target.stencilOnly) {
		const std::size_t depth = target.colorFormats.size() * 2u;
		policy[depth] = kPassOpDiscard;
		policy[depth + 1u] = kPassOpDiscard;
	}
	for (std::uint32_t index = 0; index < descriptor.colorAttachmentCount; ++index) {
		const Kld::RenderPassColorAttachment& attachment = descriptor.colorAttachments[index];
		if (attachment.colorAttachmentIndex >= target.colorFormats.size()) {
			continue;
		}
		const std::size_t offset = attachment.colorAttachmentIndex * 2u;
		policy[offset] = encodeLoadPolicy(attachment.loadOp);
		policy[offset + 1u] = encodeStorePolicy(attachment.storeOp);
	}
	const Kld::RenderPassDepthStencilAttachment& depth = descriptor.depthStencilAttachment;
	if (depth.enabled && target.depthFormat != VK_FORMAT_UNDEFINED) {
		const std::size_t offset = target.colorFormats.size() * 2u;
		if (!target.stencilOnly) {
			policy[offset] = encodeLoadPolicy(depth.depthLoadOp);
			policy[offset + 1u] = encodeStorePolicy(depth.depthStoreOp);
		}
		if (target.hasStencil) {
			policy[offset + 2u] = encodeLoadPolicy(depth.stencilLoadOp);
			policy[offset + 3u] = encodeStorePolicy(depth.stencilStoreOp);
		}
	}
	appendPassLayout(policy, &descriptor);
	return policy;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────
// Buffers
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::createMappedBuffer(std::uint32_t size, VkBuffer& buffer,
						  VmaAllocation& allocation, void*& mapped)
{
	VkBufferCreateInfo info {};
	info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	info.size = size == 0 ? 4 : size;
	// The placeholder buffer stands in for unbound uniform and storage slots, so it
	// has to be usable as both.
	info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT
		| VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	VmaAllocationCreateInfo allocationInfo {};
	allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
	allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
		| VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo created {};
	if (vmaCreateBuffer(memory_.handle(), &info, &allocationInfo, &buffer, &allocation, &created)
	    != VK_SUCCESS) {
		buffer = VK_NULL_HANDLE;
		allocation = VK_NULL_HANDLE;
		mapped = nullptr;
		return fail(Kld::HalStatusCode::AllocationFailed, "vmaCreateBuffer failed");
	}
	mapped = created.pMappedData;
	return Kld::HalOk;
}

void CommandExecutor::destroyMappedBuffer(VkBuffer& buffer, VmaAllocation& allocation,
					 void*& mapped) noexcept
{
	// The mapping belongs to the allocation, so unmapping is VMA's job.
	mapped = nullptr;
	if (buffer != VK_NULL_HANDLE || allocation != VK_NULL_HANDLE) {
		vmaDestroyBuffer(memory_.handle(), buffer, allocation);
	}
	buffer = VK_NULL_HANDLE;
	allocation = VK_NULL_HANDLE;
}

Kld::HalStatus CommandExecutor::createStagingRing(FrameSlot& slot, std::uint32_t capacity)
{
	VkBufferCreateInfo info {};
	info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	info.size = capacity;
	info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	VmaAllocationCreateInfo allocationInfo {};
	allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
	// Every byte is written once per slice and never re-read by the host, which is
	// exactly what the sequential-write hint asks VMA for.
	allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
		| VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;
	VmaAllocationInfo created {};
	if (vmaCreateBuffer(memory_.handle(), &info, &allocationInfo, &buffer, &allocation, &created)
	    != VK_SUCCESS) {
		return fail(Kld::HalStatusCode::AllocationFailed,
			    "the staging ring could not be allocated");
	}
	if (created.pMappedData == nullptr) {
		vmaDestroyBuffer(memory_.handle(), buffer, allocation);
		return fail(Kld::HalStatusCode::AllocationFailed,
			    "the staging ring is not host visible");
	}
	if (slot.staging.buffer != VK_NULL_HANDLE || slot.staging.allocation != VK_NULL_HANDLE) {
		// The previous ring is still read by copies recorded before the growth.
		DeferredDestroy entry {};
		entry.buffer_ = slot.staging.buffer;
		entry.bufferAllocation_ = slot.staging.allocation;
		defer(entry);
	}
	slot.staging.buffer = buffer;
	slot.staging.allocation = allocation;
	slot.staging.mapped = static_cast<std::uint8_t*>(created.pMappedData);
	slot.staging.capacity = capacity;
	slot.staging.cursor = 0;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::requestStaging(std::uint32_t size, StagingSlice& slice)
{
	if (size == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a staging request needs a non-zero size");
	}
	FrameSlot& slot = frames_[currentSlot_];
	const std::uint32_t reserve = alignUp(size, stagingAlignment_);
	const bool fits = slot.staging.buffer != VK_NULL_HANDLE
		&& slot.staging.cursor <= slot.staging.capacity
		&& reserve <= slot.staging.capacity - slot.staging.cursor;
	if (!fits) {
		// The ring grows rather than wrapping: rewinding would overwrite slices the
		// command buffer currently being recorded already references. Doubling keeps
		// the growth amortised, and the old ring stays alive through the slot's
		// retirement list until its fence signals.
		const std::uint64_t wanted = std::uint64_t(slot.staging.cursor) + reserve;
		const std::uint64_t doubled = std::uint64_t(slot.staging.capacity) * 2;
		// A first slice would otherwise size the ring to that one upload; a floor keeps
		// a stream of small uploads from reallocating on every call.
		constexpr std::uint64_t kInitialCapacity = 256u * 1024u;
		const std::uint64_t grown = std::max(
			std::max(wanted, std::max<std::uint64_t>(reserve, doubled)), kInitialCapacity);
		const std::uint32_t capacity =
			static_cast<std::uint32_t>(std::min<std::uint64_t>(grown, UINT32_MAX));
		const Kld::HalStatus status = createStagingRing(slot, capacity);
		if (!status.ok()) {
			return status;
		}
	}
	slice.buffer = slot.staging.buffer;
	slice.allocation = slot.staging.allocation;
	slice.offset = slot.staging.cursor;
	slice.size = reserve;
	slice.mapped = slot.staging.mapped + slice.offset;
	slot.staging.cursor += reserve;
	return Kld::HalOk;
}

void CommandExecutor::flushStaging(const StagingSlice& slice) noexcept
{
	if (slice.allocation == VK_NULL_HANDLE) {
		return;
	}
	// A no-op on coherent memory; VMA forwards to `vkFlushMappedMemoryRanges`
	// otherwise, and the slice offset/size are already aligned for it.
	(void)vmaFlushAllocation(memory_.handle(), slice.allocation, slice.offset, slice.size);
}

void CommandExecutor::invalidateStaging(const StagingSlice& slice) noexcept
{
	if (slice.allocation == VK_NULL_HANDLE) {
		return;
	}
	(void)vmaInvalidateAllocation(memory_.handle(), slice.allocation, slice.offset,
				      slice.size);
}

void CommandExecutor::recordStagingToBuffer(const StagingSlice& slice,
					   const VkBufferObject& object, std::uint32_t offset,
					   std::uint32_t size) noexcept
{
	endActiveRenderPass();
	VkMemoryBarrier preBarrier {};
	preBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	preBarrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	preBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &preBarrier, 0, nullptr, 0,
			     nullptr);
	VkBufferCopy copy {};
	copy.srcOffset = slice.offset;
	copy.dstOffset = offset;
	copy.size = size;
	vkCmdCopyBuffer(commandBuffer_, slice.buffer, object.buffer, 1, &copy);
	transferBarrier(commandBuffer_);
}

void CommandExecutor::recordBufferToStaging(const VkBufferObject& object, std::uint32_t offset,
					   std::uint32_t size, const StagingSlice& slice) noexcept
{
	endActiveRenderPass();
	VkBufferCopy copy {};
	copy.srcOffset = offset;
	copy.dstOffset = slice.offset;
	copy.size = size;
	vkCmdCopyBuffer(commandBuffer_, object.buffer, slice.buffer, 1, &copy);
	transferBarrier(commandBuffer_);
}

Kld::HalStatus CommandExecutor::stagedBufferUpload(const VkBufferObject& object,
						  std::uint32_t offset, std::uint32_t size,
						  const void* data)
{
	if (data == nullptr || size == 0) {
		return Kld::HalOk;
	}
	Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	StagingSlice slice;
	status = requestStaging(size, slice);
	if (!status.ok()) {
		return status;
	}
	std::memcpy(slice.mapped, data, size);
	flushStaging(slice);
	recordStagingToBuffer(slice, object, offset, size);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createBuffer(const Kld::OpCreateBufferObject& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "buffer handle is zero or already in use");
	}
	VkBufferObject object;
	object.size = op.size;
	// Buffers the host rewrites every frame - or reads back - keep a host-visible,
	// persistently mapped allocation. Everything else (vertex, index and plain
	// transfer buffers, which are static by nature) goes to device-local memory and
	// is filled once through the staging ring.
	const bool hostFacing = (op.policy
				 & (Kld::BUFFER_USAGE_UNIFORM | Kld::BUFFER_USAGE_STORAGE
				    | Kld::BUFFER_USAGE_INDIRECT | Kld::BUFFER_USAGE_READBACK))
		!= 0;
	object.hostVisible = hostFacing;
	object.policy = op.policy;
	VkBufferCreateInfo info {};
	info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	info.size = op.size == 0 ? 4 : op.size;
	info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if ((op.policy & Kld::BUFFER_USAGE_VERTEX) != 0) info.usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	if ((op.policy & Kld::BUFFER_USAGE_INDEX) != 0) info.usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
	if ((op.policy & Kld::BUFFER_USAGE_UNIFORM) != 0) info.usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	if ((op.policy & Kld::BUFFER_USAGE_STORAGE) != 0) info.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
	if ((op.policy & Kld::BUFFER_USAGE_INDIRECT) != 0) info.usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	VmaAllocationCreateInfo allocationInfo {};
	allocationInfo.usage = hostFacing ? VMA_MEMORY_USAGE_AUTO
					  : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if (hostFacing) {
		allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
			| VMA_ALLOCATION_CREATE_MAPPED_BIT;
	}
	VmaAllocationInfo created {};
	if (vmaCreateBuffer(memory_.handle(), &info, &allocationInfo, &object.buffer,
			    &object.allocation, &created) != VK_SUCCESS) {
		return fail(Kld::HalStatusCode::AllocationFailed, "vmaCreateBuffer failed");
	}
	if (hostFacing) {
		object.mapped = created.pMappedData;
		if (object.mapped == nullptr) {
			// Requesting MAPPED and getting no pointer means the allocator could not
			// give a mappable type; a host-facing buffer without a mapping is useless.
			vmaDestroyBuffer(memory_.handle(), object.buffer, object.allocation);
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "the buffer has no mappable memory type");
		}
	}
	if (op.data != nullptr) {
		Kld::HalStatus status = Kld::HalOk;
		if (object.mapped != nullptr) {
			std::memcpy(object.mapped, op.data, op.size);
			(void)vmaFlushAllocation(memory_.handle(), object.allocation, 0,
						 VK_WHOLE_SIZE);
		} else {
			status = stagedBufferUpload(object, 0, op.size, op.data);
		}
		if (!status.ok()) {
			vmaDestroyBuffer(memory_.handle(), object.buffer, object.allocation);
			return status;
		}
	}
	buffers_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyBuffer(const Kld::OpDestroy& op)
{
	const auto found = buffers_.find(op.id);
	if (found == buffers_.end()) {
		return failInvalidHandle("buffer", op.id);
	}
	uploadQueue_.cancelForHandle(op.id);
	DeferredDestroy deferred {};
	deferred.buffer_ = found->second.buffer;
	deferred.bufferAllocation_ = found->second.allocation;
	defer(deferred);
	buffers_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resizeBuffer(const Kld::OpResizeBufferObject& op)
{
	VkBufferObject* object = buffer(op.id);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.id);
	}
	if (object->size == op.size) {
		return Kld::HalOk;
	}
	// The HAL allows undefined contents after a resize, so the policy and the size
	// are all the replacement needs.
	DeferredDestroy deferred {};
	deferred.buffer_ = object->buffer;
	deferred.bufferAllocation_ = object->allocation;
	const std::uint32_t policy = object->policy;
	buffers_.erase(op.id);
	const Kld::HalStatus status = createBuffer(Kld::OpCreateBufferObject { op.id, op.size, policy, nullptr });
	// The old objects retire either way; a failed create must not leak them.
	defer(deferred);
	return status;
}

Kld::HalStatus CommandExecutor::updateBuffer(const Kld::OpUpdateBufferObject& op)
{
	VkBufferObject* object = buffer(op.id);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.id);
	}
	if (op.data == nullptr || op.offset > object->size || op.size > object->size - op.offset) {
		return fail(Kld::HalStatusCode::InvalidCommand, "buffer update range is outside the buffer");
	}
	if (!executingAsyncUpload_ && uploadQueue_.isBudgeted()) {
		const auto* bytes = static_cast<const std::byte*>(op.data);
		uploadQueue_.enqueueBufferUpdate(op.id, op.offset,
			std::span<const std::byte>(bytes, op.size));
		return Kld::HalOk;
	}
	// Pipeline the update through the current slot's staging ring with transfer
	// barriers so dynamic uniform/material updates never stall the GPU queue.
	// `mapBuffer()` still drains before host readbacks.
	return stagedBufferUpload(*object, op.offset, op.size, op.data);
}

Kld::HalStatus CommandExecutor::mapBuffer(const Kld::OpMapBufferObject& op)
{
	VkBufferObject* object = buffer(op.id);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.id);
	}
	const std::uint32_t size = op.size != 0 ? op.size : object->size - std::min(op.offset, object->size);
	if (op.offset > object->size || size > object->size - op.offset || op.callback == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "buffer map range or callback is invalid");
	}
	// The caller may read *or* write through the mapping, and either way the GPU
	// must be done with the range: queued work may still read it (write access),
	// or may have written it (read access).
	Kld::HalStatus status = flushForHostAccess();
	if (!status.ok()) {
		return status;
	}
	if (!object->hostVisible) {
		// Device-local buffer: give the caller a staging mapping and round-trip the
		// bytes, so map/modify keeps working without a host-visible allocation.
		StagingSlice slice;
		status = requestStaging(size, slice);
		if (!status.ok()) {
			return status;
		}
		if (op.access != Kld::BufferMapAccess::WriteOnly) {
			status = ensureRecording();
			if (!status.ok()) {
				return status;
			}
			recordBufferToStaging(*object, op.offset, size, slice);
			status = submitAndWait();
			if (!status.ok()) {
				return status;
			}
			invalidateStaging(slice);
		}
		op.callback(slice.mapped, size, op.userData);
		if (op.access != Kld::BufferMapAccess::ReadOnly) {
			flushStaging(slice);
			status = ensureRecording();
			if (!status.ok()) {
				return status;
			}
			recordStagingToBuffer(slice, *object, op.offset, size);
		}
		return Kld::HalOk;
	}
	if (object->mapped == nullptr) {
		return fail(Kld::HalStatusCode::BackendError, "the buffer has no host mapping");
	}
	if (op.access != Kld::BufferMapAccess::WriteOnly) {
		(void)vmaInvalidateAllocation(memory_.handle(), object->allocation, 0, VK_WHOLE_SIZE);
	}
	op.callback(static_cast<std::uint8_t*>(object->mapped) + op.offset, size, op.userData);
	if (op.access != Kld::BufferMapAccess::ReadOnly) {
		(void)vmaFlushAllocation(memory_.handle(), object->allocation, 0, VK_WHOLE_SIZE);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createVertexArray(const Kld::OpCreateVertexArrayObject& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "vertex array handle is zero or already in use");
	}
	// Vulkan has no vertex array objects; vertex input lives in the pipeline and
	// the buffer bindings. The handle is accepted so portable streams work.
	vertexArrays_.emplace(op.id, 0);
	return Kld::HalOk;
}

// ─────────────────────────────────────────────────────────────────────────────
// Image storage, uploads, mips and blits
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::ensureImageLayout(VkTextureObject& object)
{
	endActiveRenderPass();
	if (object.layout == VK_IMAGE_LAYOUT_GENERAL) {
		return Kld::HalOk;
	}
	Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	VkImageMemoryBarrier barrier {};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.srcAccessMask = 0;
	barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	barrier.oldLayout = object.layout;
	barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = object.image;
	barrier.subresourceRange = { object.aspect, 0, object.levels, 0, object.layers };
	vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
			     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1,
			     &barrier);
	object.layout = VK_IMAGE_LAYOUT_GENERAL;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createImageStorage(VkTextureObject& object, VkImageUsageFlags usage)
{
	if (object.format == VK_FORMAT_UNDEFINED || object.width == 0 || object.height == 0) {
		return failUnsupported("the texture format or extent cannot be expressed in Vulkan");
	}
	if (object.levels == 0) {
		object.levels = 1;
	}
	const std::uint32_t depth = object.imageType == VK_IMAGE_TYPE_3D ? object.depth : 1;
	const std::uint32_t largest = std::max({ object.width, object.height, depth });
	if (object.levels > fullMipCount(largest)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the mip level count exceeds the image dimensions");
	}
	if (object.imageType == VK_IMAGE_TYPE_3D) {
		// A 3D image has no array layers; Kaldi's "layer" is the z slice.
		object.layers = 1;
	}
	object.aspect = toVkAspectMask(object.euphemyFormat);
	VkImageCreateInfo info {};
	info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	info.imageType = object.imageType;
	info.format = object.format;
	info.extent = { object.width, object.height, depth };
	info.mipLevels = object.levels;
	info.arrayLayers = object.layers;
	info.samples = object.samples;
	info.tiling = VK_IMAGE_TILING_OPTIMAL;
	// The backend always needs transfer and sample access, and callers may declare
	// storage use, but not every format supports all of them: a depth/stencil format
	// cannot be a storage image, and asking for the bit makes the whole create fail.
	// Filtering against the format features keeps one image-creation path usable for
	// colour, depth/stencil and multisampled formats alike.
	VkImageUsageFlags resolvedUsage = usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
		| VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	VkFormatProperties formatProperties {};
	vkGetPhysicalDeviceFormatProperties(context_.physicalDevice(), object.format,
					    &formatProperties);
	const VkFormatFeatureFlags formatFeatures = formatProperties.optimalTilingFeatures;
	if ((formatFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) == 0) {
		resolvedUsage &= ~VK_IMAGE_USAGE_STORAGE_BIT;
	}
	if ((formatFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0) {
		resolvedUsage &= ~VK_IMAGE_USAGE_SAMPLED_BIT;
	}
	info.usage = resolvedUsage;
	if ((object.aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0) {
		info.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	} else {
		info.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	}
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (object.cube) {
		info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
	}
	object.usage = info.usage;
	VmaAllocationCreateInfo allocationInfo {};
	// Images are the classic device-local resource; VMA prefers the device-local
	// heap and only falls back when the format cannot live there.
	allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if (vmaCreateImage(memory_.handle(), &info, &allocationInfo, &object.image,
			   &object.allocation, nullptr) != VK_SUCCESS) {
		object.image = VK_NULL_HANDLE;
		object.allocation = VK_NULL_HANDLE;
		return fail(Kld::HalStatusCode::AllocationFailed, "vmaCreateImage failed");
	}
	VkImageViewCreateInfo viewInfo {};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = object.image;
	viewInfo.viewType = object.viewType;
	viewInfo.format = object.format;
	viewInfo.subresourceRange = { object.aspect, 0, object.levels, 0, object.layers };
	if (vkCreateImageView(context_.device(), &viewInfo, nullptr, &object.view) != VK_SUCCESS) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return fail(Kld::HalStatusCode::BackendError, "vkCreateImageView failed");
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::uploadImageLevel(VkTextureObject& object, std::uint8_t level,
						 std::uint16_t x, std::uint16_t y,
						 std::uint16_t layer, std::uint16_t width,
						 std::uint16_t height, const void* data,
						 std::uint32_t rowPitch, std::uint32_t byteSize)
{
	endActiveRenderPass();
	if (data == nullptr || width == 0 || height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the upload has no pixel data or extent");
	}
	if (level >= object.levels) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the mip level is outside the image");
	}
	const std::uint32_t levelWidth = mipExtent(object.width, level);
	const std::uint32_t levelHeight = mipExtent(object.height, level);
	if (static_cast<std::uint32_t>(x) + width > levelWidth
	    || static_cast<std::uint32_t>(y) + height > levelHeight) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the upload region is outside the mip level");
	}
	const std::uint32_t maxLayer = object.imageType == VK_IMAGE_TYPE_3D ? object.depth
									 : object.layers;
	if (static_cast<std::uint32_t>(layer) >= maxLayer) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the upload layer is out of range");
	}
	const std::uint32_t block = blockByteSize(object.euphemyFormat);
	const std::uint32_t texel = block != 0 ? 0
					      : static_cast<std::uint32_t>(pixelByteSize(object.euphemyFormat));
	if (block == 0 && texel == 0) {
		return failUnsupported("the image format has no known texel size");
	}
	const std::uint32_t rowTexels = block != 0 ? alignUp(width, 4) / 4 : width;
	const std::uint32_t rowStride = rowPitch != 0 ? rowPitch
						      : rowTexels * (block != 0 ? block : texel);
	const std::uint32_t rows = block != 0 ? alignUp(height, 4) / 4 : height;
	const std::uint32_t payload = byteSize != 0 ? byteSize : rowStride * rows;
	Kld::HalStatus status = ensureImageLayout(object);
	if (!status.ok()) {
		return status;
	}
	status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	StagingSlice slice;
	status = requestStaging(payload, slice);
	if (!status.ok()) {
		return status;
	}
	std::memcpy(slice.mapped, data, payload);
	flushStaging(slice);
	VkBufferImageCopy copy {};
	copy.bufferOffset = slice.offset;
	copy.bufferRowLength = rowStride / (block != 0 ? block : texel);
	copy.bufferImageHeight = rows;
	copy.imageSubresource.aspectMask = object.aspect;
	copy.imageSubresource.mipLevel = level;
	copy.imageSubresource.baseArrayLayer = object.imageType == VK_IMAGE_TYPE_3D ? 0 : layer;
	copy.imageSubresource.layerCount = 1;
	copy.imageOffset = { x, y, object.imageType == VK_IMAGE_TYPE_3D ? layer : 0 };
	copy.imageExtent = { width, height, 1 };
	vkCmdCopyBufferToImage(commandBuffer_, slice.buffer, object.image,
			       VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
	// The slice lives until the slot's fence signals, so only the ordering is left:
	// a sample or blit later in this frame must not read before the copy finished.
	transferBarrier(commandBuffer_);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::uploadImage(VkTextureObject& object, const void* data,
					    std::uint32_t byteSize, std::uint32_t rowPitch,
					    std::uint32_t levelWidth, std::uint32_t levelHeight)
{
	return uploadImageLevel(object, 0, 0, 0, 0, static_cast<std::uint16_t>(levelWidth),
				static_cast<std::uint16_t>(levelHeight), data, rowPitch, byteSize);
}

Kld::HalStatus CommandExecutor::generateMips(VkTextureObject& object)
{
	endActiveRenderPass();
	if (object.levels <= 1) {
		return Kld::HalOk;
	}
	if ((object.aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0) {
		return failUnsupported("mip generation is not implemented for depth/stencil images");
	}
	if (object.compressed) {
		return failUnsupported("mip generation is not implemented for block-compressed images");
	}
	Kld::HalStatus status = ensureImageLayout(object);
	if (!status.ok()) {
		return status;
	}
	status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	const std::uint32_t slices = object.imageType == VK_IMAGE_TYPE_3D ? object.depth
									 : object.layers;
	for (std::uint32_t level = 1; level < object.levels; ++level) {
		// The previous blit may still be reading the source level; order the two.
		VkImageMemoryBarrier barrier {};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
		barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = object.image;
		barrier.subresourceRange = { object.aspect, 0, object.levels, 0, object.layers };
		vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1,
				     &barrier);
		for (std::uint32_t slice = 0; slice < slices; ++slice) {
			VkImageBlit blit {};
			blit.srcSubresource = { object.aspect, level - 1, slice, 1 };
			blit.srcOffsets[1] = {
				static_cast<std::int32_t>(mipExtent(object.width, level - 1)),
				static_cast<std::int32_t>(mipExtent(object.height, level - 1)),
				static_cast<std::int32_t>(mipExtent(object.depth, level - 1))
			};
			blit.dstSubresource = { object.aspect, level, slice, 1 };
			blit.dstOffsets[1] = {
				static_cast<std::int32_t>(mipExtent(object.width, level)),
				static_cast<std::int32_t>(mipExtent(object.height, level)),
				static_cast<std::int32_t>(mipExtent(object.depth, level))
			};
			vkCmdBlitImage(commandBuffer_, object.image, VK_IMAGE_LAYOUT_GENERAL, object.image,
				       VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR);
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::blitImages(VkTextureObject& source, std::uint16_t sourceX,
					    std::uint16_t sourceY, VkTextureObject& destination,
					    std::uint16_t destinationX, std::uint16_t destinationY,
					    std::uint16_t width, std::uint16_t height)
{
	endActiveRenderPass();
	if (source.aspect != VK_IMAGE_ASPECT_COLOR_BIT
	    || destination.aspect != VK_IMAGE_ASPECT_COLOR_BIT) {
		return failUnsupported("blitting depth/stencil images is not implemented");
	}
	if (source.samples != destination.samples) {
		if (source.samples == VK_SAMPLE_COUNT_1_BIT
		    || destination.samples != VK_SAMPLE_COUNT_1_BIT) {
			return failUnsupported("a blit can only resolve a multisampled source");
		}
	} else if (source.compressed != destination.compressed) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a blit needs matching compressed or uncompressed storage");
	}
	if (width == 0 || height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a blit needs a non-zero extent");
	}
	Kld::HalStatus status = ensureImageLayout(source);
	if (!status.ok()) {
		return status;
	}
	status = ensureImageLayout(destination);
	if (!status.ok()) {
		return status;
	}
	status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	const std::uint32_t sourceWidth = mipExtent(source.width, 0);
	const std::uint32_t sourceHeight = mipExtent(source.height, 0);
	const std::uint32_t destinationWidth = mipExtent(destination.width, 0);
	const std::uint32_t destinationHeight = mipExtent(destination.height, 0);
	if (static_cast<std::uint32_t>(sourceX) + width > sourceWidth
	    || static_cast<std::uint32_t>(sourceY) + height > sourceHeight
	    || static_cast<std::uint32_t>(destinationX) + width > destinationWidth
	    || static_cast<std::uint32_t>(destinationY) + height > destinationHeight) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the blit region is outside an image");
	}
	VkImageMemoryBarrier barrier {};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = destination.image;
	barrier.subresourceRange = { destination.aspect, 0, destination.levels, 0,
				     destination.layers };
	vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1,
			     &barrier);
	VkImageBlit blit {};
	blit.srcSubresource = { source.aspect, 0, 0, 1 };
	blit.srcOffsets[0] = { sourceX, sourceY, 0 };
	blit.srcOffsets[1] = { static_cast<std::int32_t>(sourceX + width),
			       static_cast<std::int32_t>(sourceY + height), 1 };
	blit.dstSubresource = { destination.aspect, 0, 0, 1 };
	blit.dstOffsets[0] = { destinationX, destinationY, 0 };
	blit.dstOffsets[1] = { static_cast<std::int32_t>(destinationX + width),
			       static_cast<std::int32_t>(destinationY + height), 1 };
	// NEAREST reproduces the GL `glBlitFramebuffer`/`glCopyImageSubData` semantics
	// the portable commands describe; a resolve with different sample counts still
	// resolves exactly because only the sample count changes.
	vkCmdBlitImage(commandBuffer_, source.image, VK_IMAGE_LAYOUT_GENERAL, destination.image,
		       VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_NEAREST);
	return Kld::HalOk;
}

// ─────────────────────────────────────────────────────────────────────────────
// Sampled textures
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::createTexture1D(const Kld::OpCreateTexture1D& op)
{
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || isCompressedFormat(op.format)) {
		return failUnsupported("the requested 1D texture format cannot be expressed in Vulkan");
	}
	if (op.width == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 1D texture needs a non-zero width");
	}
	if (capabilities_.maxTexture1DSize != 0 && op.width > capabilities_.maxTexture1DSize) {
		return failUnsupported("the texture exceeds the probed 1D texture limit");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.imageType = VK_IMAGE_TYPE_1D;
	object.viewType = VK_IMAGE_VIEW_TYPE_1D;
	object.width = op.width;
	object.height = 1;
	Kld::HalStatus status = createImageStorage(object, VK_IMAGE_USAGE_SAMPLED_BIT);
	if (!status.ok()) {
		return status;
	}
	if (op.pixels != nullptr) {
		const std::uint32_t pitch = op.width * static_cast<std::uint32_t>(pixelByteSize(op.format));
		status = uploadImage(object, op.pixels, 0, pitch, op.width, 1);
	}
	if (!status.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return status;
	}
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTexture2D(const Kld::OpCreateTexture2D& op)
{
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED) {
		return failUnsupported("the requested texture format cannot be expressed in Vulkan");
	}
	if (isCompressedFormat(op.format)) {
		return failUnsupported("use CreateCompressedTexture2D for block-compressed formats");
	}
	if (op.width == 0 || op.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 2D texture needs non-zero extents");
	}
	if (capabilities_.maxTexture2DSize != 0
	    && (op.width > capabilities_.maxTexture2DSize || op.height > capabilities_.maxTexture2DSize)) {
		return failUnsupported("the texture exceeds the probed 2D texture limit");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	// Two creation flags have no Vulkan path in this backend yet, and both change what the
	// image *is*, so neither can be ignored: a tiled request would silently commit every
	// page, and a feedback request would silently produce no map.
	if (op.tiled) {
		return failUnsupported("tiled (sparse) textures need sparse image flags and a "
				       "sparse-binding queue, which this backend does not set up");
	}
	if (op.feedbackMap != 0) {
		return failUnsupported("sampler feedback maps need VK_KHR_sampler_feedback, which "
				       "this backend does not enable");
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.imageType = VK_IMAGE_TYPE_2D;
	object.viewType = VK_IMAGE_VIEW_TYPE_2D;
	object.width = op.width;
	object.height = op.height;
	object.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	Kld::HalStatus status = createImageStorage(object, VK_IMAGE_USAGE_SAMPLED_BIT);
	if (!status.ok()) {
		return status;
	}
	if (op.pixels != nullptr) {
		const std::uint32_t pitch = op.width * static_cast<std::uint32_t>(pixelByteSize(op.format));
		status = uploadImage(object, op.pixels, 0, pitch, op.width, op.height);
	}
	if (status.ok() && op.generateMipmaps && object.levels > 1) {
		status = generateMips(object);
	}
	if (status.ok() && object.layout != VK_IMAGE_LAYOUT_GENERAL) {
		status = ensureImageLayout(object);
	}
	if (!status.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return status;
	}
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createCompressedTexture2D(const Kld::OpCreateCompressedTexture2D& op)
{
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || !isCompressedFormat(op.format)) {
		return failUnsupported("the requested format is not a supported block-compressed format");
	}
	if (op.width == 0 || op.height == 0 || op.mipCount == 0 || op.mips == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a compressed texture needs extents, a mip count and a mip array");
	}
	if (op.layout.blockWidth == 0 || op.layout.blockHeight == 0
	    || op.layout.bytesPerBlock == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the compressed block layout is incomplete");
	}
	if ((op.width % 4) != 0 || (op.height % 4) != 0) {
		// Vulkan requires compressed texel-block alignment for both the image and
		// every copy extent; OpenGL tolerates partial edge blocks, Vulkan does not.
		return failUnsupported("Vulkan needs block-compressed extents that are multiples of 4");
	}
	if (capabilities_.maxTexture2DSize != 0
	    && (op.width > capabilities_.maxTexture2DSize || op.height > capabilities_.maxTexture2DSize)) {
		return failUnsupported("the texture exceeds the probed 2D texture limit");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.imageType = VK_IMAGE_TYPE_2D;
	object.viewType = VK_IMAGE_VIEW_TYPE_2D;
	object.width = op.width;
	object.height = op.height;
	object.levels = op.mipCount;
	object.compressed = true;
	Kld::HalStatus status = createImageStorage(object, VK_IMAGE_USAGE_SAMPLED_BIT);
	if (!status.ok()) {
		return status;
	}
	for (std::uint8_t level = 0; level < op.mipCount && status.ok(); ++level) {
		const Kld::TextureMipData& mip = op.mips[level];
		if (mip.data == nullptr || mip.byteSize == 0) {
			status = fail(Kld::HalStatusCode::InvalidCommand, "a compressed mip has no payload");
			break;
		}
		const std::uint32_t blocks = alignUp(mip.width, 4) / 4;
		status = uploadImageLevel(object, level, 0, 0, 0, mip.width, mip.height, mip.data,
					  blocks * op.layout.bytesPerBlock, mip.byteSize);
	}
	if (!status.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return status;
	}
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTextureFromDecodeTarget(
	const Kld::OpCreateTexture2DFromDecodeTarget& op)
{
	if (op.source == nullptr || op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the decode target or texture handle is invalid");
	}
	const std::pmr::vector<Euph::Media::Image::Frame>& frames = op.source->getFrames();
	if (frames.empty()) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the decode target has no frames");
	}
	const Kld::TextureFormat sourceFormat = op.source->getFormat();
	const VkFormat format = translateToVkFormat(sourceFormat);
	if (format == VK_FORMAT_UNDEFINED) {
		return failUnsupported("the decoded image format cannot be expressed in Vulkan");
	}
	const bool compressed = isCompressedFormat(sourceFormat);
	if (compressed && (frames.front().width % 4) != 0) {
		return failUnsupported("Vulkan needs block-compressed extents that are multiples of 4");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	std::uint8_t uploadLevels = static_cast<std::uint8_t>(std::min<std::size_t>(frames.size(), 255));
	if (uploadLevels < 1) {
		uploadLevels = 1;
	}
	std::uint8_t levels = uploadLevels;
	if (op.generateMipmaps && op.mipLevels > levels) {
		// The caller supplies one decoded frame and asks the backend for the rest of the
		// chain (the same contract GL already implements in `uploadTexture2D`).
		levels = op.mipLevels;
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = sourceFormat;
	object.imageType = VK_IMAGE_TYPE_2D;
	object.viewType = VK_IMAGE_VIEW_TYPE_2D;
	object.width = frames.front().width;
	object.height = frames.front().height;
	object.levels = levels;
	object.compressed = compressed;
	Kld::HalStatus status = createImageStorage(object, VK_IMAGE_USAGE_SAMPLED_BIT);
	if (!status.ok()) {
		return status;
	}
	for (std::uint8_t level = 0; level < uploadLevels && status.ok(); ++level) {
		const Euph::Media::Image::Frame& frame = frames[level];
		status = uploadImageLevel(object, level, 0, 0, 0,
					  static_cast<std::uint16_t>(frame.width),
					  static_cast<std::uint16_t>(frame.height), frame.data.data(),
					  frame.stride, static_cast<std::uint32_t>(frame.data.size()));
	}
	if (status.ok() && op.generateMipmaps && object.levels > uploadLevels) {
		status = generateMips(object);
	}
	if (!status.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return status;
	}
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTexture3D(const Kld::OpCreateTexture3D& op)
{
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || isCompressedFormat(op.format)) {
		return failUnsupported("the requested 3D texture format cannot be expressed in Vulkan");
	}
	if (op.width == 0 || op.height == 0 || op.depth == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 3D texture needs non-zero extents");
	}
	if (capabilities_.maxTexture3DSize != 0
	    && (op.width > capabilities_.maxTexture3DSize
		|| op.height > capabilities_.maxTexture3DSize
		|| op.depth > capabilities_.maxTexture3DSize)) {
		return failUnsupported("the texture exceeds the probed 3D texture limit");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.imageType = VK_IMAGE_TYPE_3D;
	object.viewType = VK_IMAGE_VIEW_TYPE_3D;
	object.width = op.width;
	object.height = op.height;
	object.depth = op.depth;
	object.layers = 1;
	if (op.generateMipmaps) {
		object.levels = fullMipCount(std::max({ op.width, op.height, op.depth }));
	}
	Kld::HalStatus status = createImageStorage(object, VK_IMAGE_USAGE_SAMPLED_BIT
		| ((op.usage & Kld::IMAGE_USAGE_STORAGE) != 0 ? VK_IMAGE_USAGE_STORAGE_BIT : 0));
	if (!status.ok()) {
		return status;
	}
	if (op.pixels != nullptr) {
		const std::uint32_t texel = static_cast<std::uint32_t>(pixelByteSize(op.format));
		status = uploadImageLevel(object, 0, 0, 0, 0, op.width, op.height, op.pixels,
					  op.width * texel, op.width * op.height * texel * op.depth);
	}
	if (status.ok() && op.generateMipmaps && object.levels > 1) {
		status = generateMips(object);
	}
	if (status.ok() && object.layout != VK_IMAGE_LAYOUT_GENERAL) {
		status = ensureImageLayout(object);
	}
	if (!status.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return status;
	}
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTextureCube(const Kld::OpCreateTextureCube& op)
{
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || isCompressedFormat(op.format)) {
		return failUnsupported("the requested cube-map format cannot be expressed in Vulkan");
	}
	if (op.size == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a cube map needs a non-zero face size");
	}
	if (capabilities_.maxCubeMapSize != 0 && op.size > capabilities_.maxCubeMapSize) {
		return failUnsupported("the cube map exceeds the probed limit");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.imageType = VK_IMAGE_TYPE_2D;
	object.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
	object.width = op.size;
	object.height = op.size;
	object.layers = 6;
	object.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	object.cube = true;
	Kld::HalStatus status = createImageStorage(object, VK_IMAGE_USAGE_SAMPLED_BIT);
	if (!status.ok()) {
		return status;
	}
	if (op.generateMipmaps && object.levels > 1) {
		status = generateMips(object);
	}
	if (status.ok() && object.layout != VK_IMAGE_LAYOUT_GENERAL) {
		status = ensureImageLayout(object);
	}
	if (!status.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return status;
	}
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTexture2DArray(const Kld::OpCreateTexture2DArray& op)
{
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || isCompressedFormat(op.format)) {
		return failUnsupported("the requested array format cannot be expressed in Vulkan");
	}
	if (op.width == 0 || op.height == 0 || op.layers == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a texture array needs extents and layers");
	}
	if (capabilities_.maxTextureArrayLayers != 0 && op.layers > capabilities_.maxTextureArrayLayers) {
		return failUnsupported("the array exceeds the probed layer limit");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.imageType = VK_IMAGE_TYPE_2D;
	object.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
	object.width = op.width;
	object.height = op.height;
	object.layers = op.layers;
	object.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	const VkImageUsageFlags extraUsage = (op.usage & Kld::IMAGE_USAGE_STORAGE) != 0
		? VkImageUsageFlags(VK_IMAGE_USAGE_STORAGE_BIT) : VkImageUsageFlags(0);
	Kld::HalStatus status = createImageStorage(object, VK_IMAGE_USAGE_SAMPLED_BIT | extraUsage);
	if (!status.ok()) {
		return status;
	}
	if (op.pixels != nullptr) {
		const std::uint32_t texel = static_cast<std::uint32_t>(pixelByteSize(op.format));
		for (std::uint16_t layer = 0; layer < op.layers && status.ok(); ++layer) {
			const auto* slice = static_cast<const std::uint8_t*>(op.pixels)
				+ static_cast<std::size_t>(layer) * op.width * op.height * texel;
			status = uploadImageLevel(object, 0, 0, 0, layer, op.width, op.height, slice,
						  op.width * texel, op.width * op.height * texel);
		}
	}
	if (status.ok() && op.generateMipmaps && object.levels > 1) {
		status = generateMips(object);
	}
	if (status.ok() && object.layout != VK_IMAGE_LAYOUT_GENERAL) {
		status = ensureImageLayout(object);
	}
	if (!status.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return status;
	}
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyTexture(const Kld::OpDestroy& op)
{
	const auto found = textures_.find(op.id);
	if (found == textures_.end()) {
		return failInvalidHandle("texture", op.id);
	}
	uploadQueue_.cancelForHandle(op.id);
	DeferredDestroy deferred {};
	deferred.view_ = found->second.view;
	for (const auto& entry : found->second.sliceViews) {
		deferred.views_.push_back(entry.second);
	}
	deferred.image_ = found->second.image;
	deferred.imageAllocation_ = found->second.allocation;
	defer(deferred);
	textures_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resizeTexture2D(const Kld::OpResizeTexture2D& op)
{
	VkTextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (object->imageType != VK_IMAGE_TYPE_2D || object->cube) {
		return fail(Kld::HalStatusCode::InvalidCommand, "ResizeTexture2D requires a 2D texture");
	}
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || isCompressedFormat(op.format)) {
		return failUnsupported("the requested resize format cannot be expressed in Vulkan");
	}
	if (op.width == 0 || op.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 2D texture needs non-zero extents");
	}
	if (capabilities_.maxTexture2DSize != 0
	    && (op.width > capabilities_.maxTexture2DSize || op.height > capabilities_.maxTexture2DSize)) {
		return failUnsupported("the texture exceeds the probed 2D texture limit");
	}
	const Kld::HalStatus status = ensureImageLayout(*object);
	if (!status.ok()) {
		return status;
	}
	DeferredDestroy deferred {};
	deferred.view_ = object->view;
	deferred.image_ = object->image;
	deferred.imageAllocation_ = object->allocation;
	defer(deferred);
	const VkImageUsageFlags usage = object->usage;
	object->view = VK_NULL_HANDLE;
	object->image = VK_NULL_HANDLE;
	object->allocation = VK_NULL_HANDLE;
	object->layout = VK_IMAGE_LAYOUT_UNDEFINED;
	object->format = format;
	object->euphemyFormat = op.format;
	object->width = op.width;
	object->height = op.height;
	object->levels = op.mipLevels > 0 ? op.mipLevels : 1;
	Kld::HalStatus result = createImageStorage(*object, usage);
	if (result.ok() && op.generateMipmaps && object->levels > 1) {
		result = generateMips(*object);
	}
	if (!result.ok()) {
		// The old storage is already retired; drop the handle rather than leave a
		// half-built object behind.
		destroyImageObjects(memory_.handle(), context_.device(), *object);
		textures_.erase(op.id);
	}
	return result;
}

Kld::HalStatus CommandExecutor::updateTexture2D(const Kld::OpUpdateTexture2D& op)
{
	VkTextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (object->imageType != VK_IMAGE_TYPE_2D || object->cube) {
		return fail(Kld::HalStatusCode::InvalidCommand, "UpdateTexture2D requires a 2D texture");
	}
	if (isCompressedFormat(op.format) || object->compressed) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "use the compressed update for block-compressed textures");
	}
	if (op.pixels == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the texture update has no pixel data");
	}
	const std::uint32_t texel = static_cast<std::uint32_t>(pixelByteSize(op.format));
	const std::uint32_t byteSize = op.width * op.height * texel;
	if (!executingAsyncUpload_ && uploadQueue_.isBudgeted()) {
		const auto* bytes = static_cast<const std::byte*>(op.pixels);
		uploadQueue_.enqueueTexture2DUpdate(op.id, op.format, op.mipLevel, op.x, op.y,
			op.width, op.height, std::span<const std::byte>(bytes, byteSize));
		return Kld::HalOk;
	}
	return uploadImageLevel(*object, op.mipLevel, op.x, op.y, 0, op.width, op.height, op.pixels,
				op.width * texel, byteSize);
}

Kld::HalStatus CommandExecutor::updateCompressedTexture2D(
	const Kld::OpUpdateCompressedTexture2D& op)
{
	VkTextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (!object->compressed) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "UpdateCompressedTexture2D requires a block-compressed 2D texture");
	}
	if (op.data == nullptr || op.byteSize == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the compressed update has no payload");
	}
	if ((op.x % 4) != 0 || (op.y % 4) != 0) {
		return failUnsupported("Vulkan needs block-compressed offsets that are multiples of 4");
	}
	const std::uint32_t blocks = alignUp(op.width, 4) / 4;
	return uploadImageLevel(*object, op.mipLevel, op.x, op.y, 0, op.width, op.height, op.data,
				blocks * op.layout.bytesPerBlock, op.byteSize);
}

Kld::HalStatus CommandExecutor::updateTextureCubeFace(const Kld::OpUpdateTextureCubeFace& op)
{
	VkTextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (!object->cube) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "UpdateTextureCubeFace requires a cube texture");
	}
	if (op.pixels == nullptr || isCompressedFormat(op.format)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the cube face update needs an uncompressed format and pixel data");
	}
	const std::uint32_t texel = static_cast<std::uint32_t>(pixelByteSize(op.format));
	return uploadImageLevel(*object, op.mipLevel, op.x, op.y,
				static_cast<std::uint16_t>(op.face), op.width, op.height, op.pixels,
				op.width * texel, op.width * op.height * texel);
}

Kld::HalStatus CommandExecutor::updateTexture2DArray(const Kld::OpUpdateTexture2DArray& op)
{
	VkTextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (object->viewType != VK_IMAGE_VIEW_TYPE_2D_ARRAY) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "UpdateTexture2DArray requires a 2D array texture");
	}
	if (op.pixels == nullptr || isCompressedFormat(op.format)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the array update needs an uncompressed format and pixel data");
	}
	const std::uint32_t texel = static_cast<std::uint32_t>(pixelByteSize(op.format));
	return uploadImageLevel(*object, op.mipLevel, op.x, op.y, op.layer, op.width, op.height,
				op.pixels, op.width * texel, op.width * op.height * texel);
}

Kld::HalStatus CommandExecutor::blitTexture2D(const Kld::OpBlitTexture2D& op)
{
	VkTextureObject* source = texture(op.source);
	VkTextureObject* destination = texture(op.destination);
	if (source == nullptr) {
		return failInvalidHandle("texture", op.source);
	}
	if (destination == nullptr) {
		return failInvalidHandle("texture", op.destination);
	}
	return blitImages(*source, op.sourceX, op.sourceY, *destination, op.destinationX,
			  op.destinationY, op.width, op.height);
}

Kld::HalStatus CommandExecutor::generateTextureMipmaps(const Kld::OpGenerateTextureMipmaps& op)
{
	VkTextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	return generateMips(*object);
}

// ─────────────────────────────────────────────────────────────────────────────
// Samplers
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::createSampler(const Kld::OpCreateSampler& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "sampler handle is zero or already in use");
	}
	if (op.lodBias != 0.0f) {
		// Vulkan 1.0 has no `samplerLodBias` feature; `VkSamplerCreateInfo::mipLodBias`
		// must stay 0 unless the 1.1 feature is enabled.
		return failUnsupported("Vulkan 1.0 cannot express a per-sampler LOD bias");
	}
	if (op.maxLod < op.minLod) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the sampler's maximum LOD is below its minimum LOD");
	}
	VkSamplerCreateInfo info {};
	info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	info.magFilter = toVkFilter(op.filtering);
	info.minFilter = toVkFilter(op.filtering);
	info.mipmapMode = toVkMipmapMode(op.filtering);
	info.addressModeU = toVkAddressMode(op.wrapping[0]);
	info.addressModeV = toVkAddressMode(op.wrapping[1]);
	info.addressModeW = toVkAddressMode(op.wrapping[2]);
	info.mipLodBias = 0.0f;
	info.anisotropyEnable = VK_FALSE;
	info.maxAnisotropy = 1.0f;
	if (op.maxAnisotropy > 1.0f) {
		if (!anisotropyEnabled_) {
			return failUnsupported("anisotropic filtering is not supported by this device");
		}
		info.anisotropyEnable = VK_TRUE;
		info.maxAnisotropy = std::min(op.maxAnisotropy, maxAnisotropy_);
	}
	info.compareEnable = VK_FALSE;
	info.minLod = op.minLod;
	info.maxLod = op.maxLod;
	info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
	info.unnormalizedCoordinates = VK_FALSE;
	VkSamplerObject object;
	if (vkCreateSampler(context_.device(), &info, nullptr, &object.sampler) != VK_SUCCESS) {
		return fail(Kld::HalStatusCode::AllocationFailed, "vkCreateSampler failed");
	}
	samplers_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroySampler(const Kld::OpDestroy& op)
{
	const auto found = samplers_.find(op.id);
	if (found == samplers_.end()) {
		return failInvalidHandle("sampler", op.id);
	}
	DeferredDestroy deferred {};
	deferred.sampler_ = found->second.sampler;
	defer(deferred);
	samplers_.erase(found);
	return Kld::HalOk;
}

// ─────────────────────────────────────────────────────────────────────────────
// Images
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::createImage2D(const Kld::OpCreateImage2D& op)
{
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || isCompressedFormat(op.format)) {
		return failUnsupported("the requested image format cannot be used as an attachment");
	}
	if (op.width == 0 || op.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 2D image needs non-zero extents");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "image handle is zero or already in use");
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.imageType = VK_IMAGE_TYPE_2D;
	object.viewType = VK_IMAGE_VIEW_TYPE_2D;
	object.width = op.width;
	object.height = op.height;
	object.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	Kld::HalStatus status =
		createImageStorage(object, toVkImageUsage(op.usage) | VK_IMAGE_USAGE_STORAGE_BIT);
	if (!status.ok()) {
		return status;
	}
	// Every later command (render pass attachment, storage image, sampled view)
	// expects the image in GENERAL, so transition once here instead of at each use.
	status = ensureImageLayout(object);
	if (!status.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), object);
		return status;
	}
	images_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resizeImage2D(const Kld::OpResizeImage2D& op)
{
	VkTextureObject* object = image(op.id);
	if (object == nullptr) {
		return failInvalidHandle("image", op.id);
	}
	if (object->samples != VK_SAMPLE_COUNT_1_BIT) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a multisampled image cannot be resized in place; destroy and recreate it");
	}
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || isCompressedFormat(op.format)) {
		return failUnsupported("the requested resize format cannot be used as an attachment");
	}
	if (op.width == 0 || op.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 2D image needs non-zero extents");
	}
	const Kld::HalStatus status = ensureImageLayout(*object);
	if (!status.ok()) {
		return status;
	}
	DeferredDestroy deferred {};
	deferred.view_ = object->view;
	deferred.image_ = object->image;
	deferred.imageAllocation_ = object->allocation;
	defer(deferred);
	const VkImageUsageFlags usage = object->usage;
	object->view = VK_NULL_HANDLE;
	object->image = VK_NULL_HANDLE;
	object->allocation = VK_NULL_HANDLE;
	object->layout = VK_IMAGE_LAYOUT_UNDEFINED;
	object->format = format;
	object->euphemyFormat = op.format;
	object->width = op.width;
	object->height = op.height;
	object->levels = op.mipLevels > 0 ? op.mipLevels : 1;
	const Kld::HalStatus result = createImageStorage(*object, usage);
	if (!result.ok()) {
		destroyImageObjects(memory_.handle(), context_.device(), *object);
		images_.erase(op.id);
	}
	return result;
}

Kld::HalStatus CommandExecutor::createMultisampledImage2D(
	const Kld::OpCreateMultisampledImage2D& op)
{
	const VkFormat format = translateToVkFormat(op.format);
	if (format == VK_FORMAT_UNDEFINED || isCompressedFormat(op.format)) {
		return failUnsupported("the requested format cannot be used as a multisample attachment");
	}
	if (op.width == 0 || op.height == 0 || op.samples < 2) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a multisampled image needs extents and at least two samples");
	}
	if (capabilities_.maxSamples != 0 && op.samples > capabilities_.maxSamples) {
		return failUnsupported("the requested sample count exceeds the probed limit");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "image handle is zero or already in use");
	}
	VkTextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.imageType = VK_IMAGE_TYPE_2D;
	object.viewType = VK_IMAGE_VIEW_TYPE_2D;
	object.width = op.width;
	object.height = op.height;
	object.levels = 1;
	object.samples = sampleCount(op.samples);
	Kld::HalStatus status =
		createImageStorage(object, toVkImageUsage(op.usage) | VK_IMAGE_USAGE_STORAGE_BIT);
	if (!status.ok()) {
		return status;
	}
	images_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::updateImage2D(const Kld::OpUpdateImage2D& op)
{
	VkTextureObject* object = image(op.id);
	if (object == nullptr) {
		return failInvalidHandle("image", op.id);
	}
	if (object->samples != VK_SAMPLE_COUNT_1_BIT) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a multisampled image cannot be updated with texel data");
	}
	if (op.pixels == nullptr || isCompressedFormat(op.format)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the image update needs an uncompressed format and pixel data");
	}
	const std::uint32_t texel = static_cast<std::uint32_t>(pixelByteSize(op.format));
	return uploadImageLevel(*object, op.mipLevel, op.x, op.y, 0, op.width, op.height, op.pixels,
				op.width * texel, op.width * op.height * texel);
}

Kld::HalStatus CommandExecutor::blitImage2D(const Kld::OpBlitImage2D& op)
{
	VkTextureObject* source = image(op.source);
	VkTextureObject* destination = image(op.destination);
	if (source == nullptr) {
		return failInvalidHandle("image", op.source);
	}
	if (destination == nullptr) {
		return failInvalidHandle("image", op.destination);
	}
	return blitImages(*source, op.sourceX, op.sourceY, *destination, op.destinationX,
			  op.destinationY, op.width, op.height);
}

Kld::HalStatus CommandExecutor::resolveImage2D(const Kld::OpResolveImage2D& op)
{
	VkTextureObject* source = image(op.source);
	VkTextureObject* destination = image(op.destination);
	if (source == nullptr) {
		return failInvalidHandle("image", op.source);
	}
	if (destination == nullptr) {
		return failInvalidHandle("image", op.destination);
	}
	if (source->samples == VK_SAMPLE_COUNT_1_BIT) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "ResolveImage2D needs a multisampled source image");
	}
	if (destination->samples != VK_SAMPLE_COUNT_1_BIT) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the resolve destination must be a single-sample image");
	}
	if (source->format != destination->format) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a resolve needs matching source and destination formats");
	}
	if (op.width == 0 || op.height == 0
	    || static_cast<std::uint32_t>(op.sourceX) + op.width > source->width
	    || static_cast<std::uint32_t>(op.sourceY) + op.height > source->height
	    || static_cast<std::uint32_t>(op.destinationX) + op.width > destination->width
	    || static_cast<std::uint32_t>(op.destinationY) + op.height > destination->height) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the resolve region is outside one of the images");
	}
	// The source is normally the attachment that was just drawn into, and a blit
	// or resolve cannot run inside an active render pass.
	endActiveRenderPass();
	Kld::HalStatus status = ensureImageLayout(*source);
	if (!status.ok()) {
		return status;
	}
	status = ensureImageLayout(*destination);
	if (!status.ok()) {
		return status;
	}
	status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	const bool depthOrStencil =
		(source->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0;
	if (depthOrStencil) {
		// vkCmdResolveImage is colour-only. Resolve depth/stencil through the render-pass
		// depth/stencil resolve attachment (Vulkan 1.2 / VK_KHR_depth_stencil_resolve), with
		// the mandatory sample-zero mode. The extension is enabled by VkContext when the
		// device advertises it; older devices report UnsupportedBaseline rather than a
		// validation error.
		if (!context_.hasDeviceExtension("VK_KHR_depth_stencil_resolve")
		    || !context_.hasDeviceExtension("VK_KHR_create_renderpass2")) {
			return failUnsupported(
				"depth/stencil resolves need VK_KHR_depth_stencil_resolve and "
				"VK_KHR_create_renderpass2");
		}
		if (op.sourceX != 0 || op.sourceY != 0 || op.destinationX != 0 || op.destinationY != 0
		    || op.width != source->width || op.height != source->height
		    || op.width != destination->width || op.height != destination->height) {
			return failUnsupported(
				"a depth/stencil resolve resolves the whole subresource");
		}
		const auto createRenderPass2 = reinterpret_cast<PFN_vkCreateRenderPass2KHR>(
			vkGetDeviceProcAddr(context_.device(), "vkCreateRenderPass2KHR"));
		if (createRenderPass2 == nullptr) {
			return failUnsupported("vkCreateRenderPass2KHR is unavailable");
		}
		ResolveAttachmentDescription2 attachments[2] {};
		attachments[0].sType = kAttachmentDescription2Type;
		attachments[0].format = source->format;
		attachments[0].samples = source->samples;
		attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[0].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		attachments[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		attachments[1].sType = kAttachmentDescription2Type;
		attachments[1].format = destination->format;
		attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
		attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[1].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		attachments[1].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		VkAttachmentReference2 depthReference {};
		depthReference.sType = kAttachmentReference2Type;
		depthReference.attachment = 0;
		depthReference.layout = VK_IMAGE_LAYOUT_GENERAL;
		depthReference.aspectMask = source->aspect;
		VkAttachmentReference2 resolveReference {};
		resolveReference.sType = kAttachmentReference2Type;
		resolveReference.attachment = 1;
		resolveReference.layout = VK_IMAGE_LAYOUT_GENERAL;
		resolveReference.aspectMask = source->aspect;
		ResolveDepthStencilResolve depthResolve {};
		depthResolve.sType = kDepthStencilResolveType;
		depthResolve.depthResolveMode = kResolveModeSampleZero;
		depthResolve.stencilResolveMode = kResolveModeSampleZero;
		depthResolve.pDepthStencilResolveAttachment = &resolveReference;
		ResolveSubpassDescription2 subpass {};
		subpass.sType = kSubpassDescription2Type;
		subpass.pNext = &depthResolve;
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.pDepthStencilAttachment = &depthReference;
		ResolveRenderPassCreateInfo2 passInfo {};
		passInfo.sType = kRenderPassCreateInfo2Type;
		passInfo.attachmentCount = 2u;
		passInfo.pAttachments = attachments;
		passInfo.subpassCount = 1u;
		passInfo.pSubpasses = &subpass;
		VkRenderPass renderPass = VK_NULL_HANDLE;
		if (createRenderPass2(context_.device(), &passInfo, nullptr, &renderPass) != VK_SUCCESS) {
			return fail(Kld::HalStatusCode::BackendError, "vkCreateRenderPass2KHR failed");
		}
		VkFramebuffer framebuffer = VK_NULL_HANDLE;
		const VkImageView views[2] { source->view, destination->view };
		VkFramebufferCreateInfo frameInfo {};
		frameInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		frameInfo.renderPass = renderPass;
		frameInfo.attachmentCount = 2u;
		frameInfo.pAttachments = views;
		frameInfo.width = source->width;
		frameInfo.height = source->height;
		frameInfo.layers = 1u;
		if (vkCreateFramebuffer(context_.device(), &frameInfo, nullptr, &framebuffer)
		    != VK_SUCCESS) {
			vkDestroyRenderPass(context_.device(), renderPass, nullptr);
			return fail(Kld::HalStatusCode::BackendError, "vkCreateFramebuffer failed");
		}
		VkRenderPassBeginInfo begin {};
		begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		begin.renderPass = renderPass;
		begin.framebuffer = framebuffer;
		begin.renderArea.offset = { 0, 0 };
		begin.renderArea.extent = { source->width, source->height };
		vkCmdBeginRenderPass(commandBuffer_, &begin, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdEndRenderPass(commandBuffer_);
		DeferredDestroy deferred {};
		deferred.framebuffer_ = framebuffer;
		deferred.renderPass_ = renderPass;
		defer(deferred);
		return Kld::HalOk;
	}
	// vkCmdBlitImage rejects a multisampled source; only a resolve is valid there.
	VkImageResolve region {};
	region.srcSubresource = { source->aspect, 0, 0, 1 };
	region.dstSubresource = { destination->aspect, 0, 0, 1 };
	region.srcOffset = { op.sourceX, op.sourceY, 0 };
	region.dstOffset = { op.destinationX, op.destinationY, 0 };
	region.extent = { op.width, op.height, 1 };
	vkCmdResolveImage(commandBuffer_, source->image, VK_IMAGE_LAYOUT_GENERAL,
			  destination->image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyImage(const Kld::OpDestroyImage& op)
{
	const auto found = images_.find(op.id);
	if (found == images_.end()) {
		return failInvalidHandle("image", op.id);
	}
	DeferredDestroy deferred {};
	deferred.view_ = found->second.view;
	deferred.image_ = found->second.image;
	deferred.imageAllocation_ = found->second.allocation;
	defer(deferred);
	images_.erase(found);
	return Kld::HalOk;
}

// ─────────────────────────────────────────────────────────────────────────────
// Framebuffers
// ─────────────────────────────────────────────────────────────────────────────

VkRenderPass CommandExecutor::buildRenderPass(const VkFramebufferObject& target,
		const std::vector<std::uint32_t>& policy,
		const Kld::RenderPassDescriptor* descriptor, VkRenderPass base)
{
	std::vector<VkAttachmentDescription> attachments;
	const std::size_t colorCount = target.colorFormats.size();
	const bool hasDepthAttachment = target.depthFormat != VK_FORMAT_UNDEFINED;
	attachments.reserve(colorCount + (hasDepthAttachment ? 1u : 0u));
	for (std::size_t index = 0; index < colorCount; ++index) {
		VkAttachmentDescription description {};
		description.format = target.colorFormats[index];
		description.samples = target.samples;
		description.loadOp = policy[index * 2u] == kPassOpKeep ? VK_ATTACHMENT_LOAD_OP_LOAD
								       : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		description.storeOp = policy[index * 2u + 1u] == kPassOpKeep
			? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
		description.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		description.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		description.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		description.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		attachments.push_back(description);
	}
	VkAttachmentReference depthRef { VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL };
	if (hasDepthAttachment) {
		const std::size_t offset = colorCount * 2u;
		VkAttachmentDescription description {};
		description.format = target.depthFormat;
		description.samples = target.samples;
		description.loadOp = policy[offset] == kPassOpKeep ? VK_ATTACHMENT_LOAD_OP_LOAD
								  : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		description.storeOp = policy[offset + 1u] == kPassOpKeep ? VK_ATTACHMENT_STORE_OP_STORE
									 : VK_ATTACHMENT_STORE_OP_DONT_CARE;
		description.stencilLoadOp = policy[offset + 2u] == kPassOpKeep
			? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		description.stencilStoreOp = policy[offset + 3u] == kPassOpKeep
			? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
		description.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		description.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		depthRef.attachment = static_cast<std::uint32_t>(attachments.size());
		attachments.push_back(description);
	}
	// Subpasses: an explicit list from the descriptor, or the classic single subpass over every
	// colour attachment and the depth attachment. Attachment index == colour index, because the
	// colour descriptions above are pushed in colour order.
	const bool explicitSubpasses = descriptor != nullptr && descriptor->subpasses != nullptr
		&& descriptor->subpassCount > 0u;
	const std::uint32_t subpassCount = explicitSubpasses ? descriptor->subpassCount : 1u;
	std::vector<std::vector<VkAttachmentReference>> colorRefs(subpassCount);
	std::vector<std::vector<VkAttachmentReference>> inputRefs(subpassCount);
	std::vector<VkSubpassDescription> subpasses(subpassCount);
	if (explicitSubpasses) {
		for (std::uint32_t index = 0; index < subpassCount; ++index) {
			const Kld::RenderPassSubpass& source = descriptor->subpasses[index];
			std::vector<VkAttachmentReference>& refs = colorRefs[index];
			refs.reserve(source.colorAttachmentCount);
			for (std::uint32_t colour = 0; colour < source.colorAttachmentCount; ++colour) {
				const std::uint32_t attachment = source.colorAttachmentIndices[colour];
				if (attachment >= colorCount) {
					return VK_NULL_HANDLE;
				}
				refs.push_back(VkAttachmentReference { attachment, VK_IMAGE_LAYOUT_GENERAL });
			}
			std::vector<VkAttachmentReference>& inputs = inputRefs[index];
			inputs.reserve(source.inputAttachmentCount);
			for (std::uint32_t input = 0; input < source.inputAttachmentCount; ++input) {
				const std::uint32_t attachment = source.inputAttachmentIndices[input];
				if (attachment >= colorCount) {
					return VK_NULL_HANDLE;
				}
				for (const VkAttachmentReference& written : refs) {
					if (written.attachment == attachment) {
						return VK_NULL_HANDLE;
					}
				}
				inputs.push_back(VkAttachmentReference { attachment, VK_IMAGE_LAYOUT_GENERAL });
			}
			VkSubpassDescription& subpass = subpasses[index];
			subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.inputAttachmentCount = static_cast<std::uint32_t>(inputs.size());
			subpass.pInputAttachments = inputs.empty() ? nullptr : inputs.data();
			subpass.colorAttachmentCount = static_cast<std::uint32_t>(refs.size());
			subpass.pColorAttachments = refs.empty() ? nullptr : refs.data();
			subpass.pDepthStencilAttachment =
				(source.usesDepthStencil && hasDepthAttachment) ? &depthRef : nullptr;
		}
	} else {
		std::vector<VkAttachmentReference>& refs = colorRefs[0];
		refs.reserve(colorCount);
		for (std::size_t index = 0; index < colorCount; ++index) {
			refs.push_back(VkAttachmentReference {
				static_cast<std::uint32_t>(index), VK_IMAGE_LAYOUT_GENERAL });
		}
		VkSubpassDescription& subpass = subpasses[0];
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = static_cast<std::uint32_t>(colorCount);
		subpass.pColorAttachments = refs.empty() ? nullptr : refs.data();
		subpass.pDepthStencilAttachment = hasDepthAttachment ? &depthRef : nullptr;
	}
	// Dependencies: the descriptor's list, or the single external-to-subpass-0 edge every pass
	// had before subpasses existed.
	std::vector<VkSubpassDependency> dependencies;
	if (descriptor != nullptr && descriptor->dependencies != nullptr
	    && descriptor->dependencyCount > 0u) {
		dependencies.reserve(descriptor->dependencyCount);
		for (std::uint32_t index = 0; index < descriptor->dependencyCount; ++index) {
			const Kld::RenderPassDependency& source = descriptor->dependencies[index];
			VkSubpassDependency dependency {};
			dependency.srcSubpass = source.srcSubpass == Kld::kRenderPassExternalSubpass
				? VK_SUBPASS_EXTERNAL : source.srcSubpass;
			dependency.dstSubpass = source.dstSubpass == Kld::kRenderPassExternalSubpass
				? VK_SUBPASS_EXTERNAL : source.dstSubpass;
			dependency.srcStageMask = toVkPipelineStageFlags(source.srcStageMask);
			dependency.dstStageMask = toVkPipelineStageFlags(source.dstStageMask);
			dependency.srcAccessMask = toVkAccessFlags(source.srcAccessMask);
			dependency.dstAccessMask = toVkAccessFlags(source.dstAccessMask);
			dependencies.push_back(dependency);
		}
	} else {
		VkSubpassDependency dependency {};
		dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
		dependency.dstSubpass = 0;
		dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
			| VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
		dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
			| VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
		dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
			| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
			| VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
			| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT
			| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		dependencies.push_back(dependency);
		// A pass with subpasses and no stated dependencies still has to order them against each
		// other: each subpass waits for the previous one's colour and depth work, which is what
		// the subpass chain means by default.
		for (std::uint32_t index = 0; index + 1u < subpassCount; ++index) {
			VkSubpassDependency chain {};
			chain.srcSubpass = index;
			chain.dstSubpass = index + 1u;
			chain.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
				| VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
				| VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			chain.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
				| VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
				| VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
				| VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			chain.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
				| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			chain.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
				| VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
				| VK_ACCESS_INPUT_ATTACHMENT_READ_BIT
				| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT
				| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			chain.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
			dependencies.push_back(chain);
		}
	}
	VkRenderPassCreateInfo passInfo {};
	passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	passInfo.attachmentCount = static_cast<std::uint32_t>(attachments.size());
	passInfo.pAttachments = attachments.empty() ? nullptr : attachments.data();
	passInfo.subpassCount = subpassCount;
	passInfo.pSubpasses = subpasses.data();
	passInfo.dependencyCount = static_cast<std::uint32_t>(dependencies.size());
	passInfo.pDependencies = dependencies.data();
	VkRenderPass pass = VK_NULL_HANDLE;
	if (vkCreateRenderPass(context_.device(), &passInfo, nullptr, &pass) != VK_SUCCESS) {
		return VK_NULL_HANDLE;
	}
	VkPassInfo info;
	info.colorFormats = target.colorFormats;
	info.depthFormat = target.depthFormat;
	info.hasDepth = target.hasDepth;
	info.hasStencil = target.hasStencil;
	info.samples = target.samples;
	info.subpassCount = subpassCount;
	info.base = base;
	passInfos_[pass] = info;
	return pass;
}

Kld::HalStatus CommandExecutor::acquireRenderPass(VkFramebufferObject& target,
		const Kld::RenderPassDescriptor& descriptor, VkRenderPass& pass)
{
	const std::vector<std::uint32_t> policy = descriptorPolicy(target, descriptor);
	for (const VkPassVariant& variant : target.passVariants) {
		if (variant.policy == policy) {
			pass = variant.renderPass;
			return Kld::HalOk;
		}
	}
	const VkRenderPass created = buildRenderPass(target, policy, &descriptor, target.renderPass);
	if (created == VK_NULL_HANDLE) {
		return fail(Kld::HalStatusCode::BackendError,
			    "vkCreateRenderPass failed for a pass variant");
	}
	target.passVariants.push_back(VkPassVariant { policy, created });
	pass = created;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createFramebuffer(const Kld::OpCreateFramebuffer& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "framebuffer handle is zero or already in use");
	}
	if (op.attachmentCount != 0 && op.attachments == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the attachment array is missing");
	}
	std::map<std::uint32_t, VkTextureObject*> colors;
	VkTextureObject* depth = nullptr;
	bool stencilOnly = false;
	VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
	bool samplesKnown = false;
	for (std::uint32_t index = 0; index < op.attachmentCount; ++index) {
		const Kld::FramebufferAttachment& attachment = op.attachments[index];
		VkTextureObject* target = image(attachment.image);
		if (target == nullptr) {
			return failInvalidHandle("image", attachment.image);
		}
		if (!samplesKnown) {
			samples = target->samples;
			samplesKnown = true;
		} else if (samples != target->samples) {
			// Vulkan has one sample count per render pass, so Kaldi's attachments
			// have to agree. Resolve multisampled targets with ResolveImage2D.
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "Vulkan requires every framebuffer attachment to share one sample "
				    "count");
		}
		if (attachment.role == Kld::FramebufferAttachmentRole::Color) {
			if (attachment.colorAttachmentIndex >= capabilities_.maxColorAttachments) {
				return fail(Kld::HalStatusCode::InvalidCommand,
					    "color attachment index exceeds the probed limit");
			}
			if (!colors.emplace(attachment.colorAttachmentIndex, target).second) {
				return fail(Kld::HalStatusCode::InvalidCommand,
					    "two attachments use the same color index");
			}
		} else {
			depth = target;
			stencilOnly = attachment.role == Kld::FramebufferAttachmentRole::Stencil;
		}
	}
	if (!colors.empty()) {
		const std::uint32_t highest = colors.rbegin()->first;
		if (highest + 1 != colors.size()) {
			// Vulkan indexes colour attachments by shader output location, so the
			// portable indices have to be contiguous starting at zero.
			return failUnsupported(
				"Vulkan needs colour attachment indices that are contiguous from zero");
		}
	}
	// The render pass declares GENERAL as the initial layout, so the attachments have to be
	// there before the first pass begins. Creating an image does not transition it, and a
	// framebuffer may be built from an image that no upload ever touched.
	for (const auto& entry : colors) {
		const Kld::HalStatus status = ensureImageLayout(*entry.second);
		if (!status.ok()) {
			return status;
		}
	}
	if (depth != nullptr) {
		const Kld::HalStatus status = ensureImageLayout(*depth);
		if (!status.ok()) {
			return status;
		}
	}
	std::vector<VkImageView> views;
	views.reserve(colors.size() + (depth != nullptr ? 1u : 0u));
	VkFramebufferObject object;
	object.width = op.width;
	object.height = op.height;
	object.hasDepth = depth != nullptr && !stencilOnly;
	object.stencilOnly = stencilOnly;
	object.samples = samples;
	// Only a depth/stencil format carries a stencil aspect (`DEPTH_COMPONENT24` maps to
	// `X8_D24`, which has none). Clearing or testing stencil on it is an invalid call that the
	// driver may answer by dropping the whole attachment clear - which is how the shadow maps
	// once stayed uncleared.
	object.hasStencil = depth != nullptr
		&& (depth->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
	for (const auto& entry : colors) {
		views.push_back(entry.second->view);
		object.colorFormats.push_back(entry.second->format);
		object.colorViews.push_back(entry.second->view);
	}
	if (depth != nullptr) {
		views.push_back(depth->view);
		object.depthFormat = depth->format;
	}
	const std::vector<std::uint32_t> baseOps = basePassPolicy(object);
	object.renderPass = buildRenderPass(object, baseOps, nullptr, VK_NULL_HANDLE);
	if (object.renderPass == VK_NULL_HANDLE) {
		return fail(Kld::HalStatusCode::BackendError, "vkCreateRenderPass failed");
	}
	// The base pass is its own base; a variant records the base it was derived from.
	passInfos_[object.renderPass].base = object.renderPass;
	object.passVariants.push_back(VkPassVariant { baseOps, object.renderPass });
	VkFramebufferCreateInfo frameInfo {};
	frameInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
	frameInfo.renderPass = object.renderPass;
	frameInfo.attachmentCount = static_cast<std::uint32_t>(views.size());
	frameInfo.pAttachments = views.empty() ? nullptr : views.data();
	frameInfo.width = op.width;
	frameInfo.height = op.height;
	frameInfo.layers = 1;
	if (vkCreateFramebuffer(context_.device(), &frameInfo, nullptr, &object.framebuffer)
	    != VK_SUCCESS) {
		vkDestroyRenderPass(context_.device(), object.renderPass, nullptr);
		return fail(Kld::HalStatusCode::BackendError, "vkCreateFramebuffer failed");
	}
	framebuffers_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::executeStagedUpload(const Kld::StagedUploadRequest& request)
{
	const bool prev = executingAsyncUpload_;
	executingAsyncUpload_ = true;
	Kld::HalStatus status = Kld::HalOk;
	if (request.kind == Kld::StagedUploadKind::BufferUpdate) {
		Kld::OpUpdateBufferObject op {};
		op.id = request.handle;
		op.offset = request.offset;
		op.size = static_cast<std::uint32_t>(request.payload.size());
		op.data = request.payload.empty() ? nullptr : request.payload.data();
		status = updateBuffer(op);
	} else {
		Kld::OpUpdateTexture2D op {};
		op.id = request.handle;
		op.format = request.format;
		op.mipLevel = request.mipLevel;
		op.x = request.x;
		op.y = request.y;
		op.width = request.width;
		op.height = request.height;
		op.pixels = request.payload.empty() ? nullptr : request.payload.data();
		status = updateTexture2D(op);
	}
	executingAsyncUpload_ = prev;
	return status;
}

Kld::HalStatus CommandExecutor::flushAsyncUploads()
{
	if (uploadQueue_.empty()) {
		return Kld::HalOk;
	}
	// When a dedicated transfer queue is available, drain staged copies and wait on the
	// transfer fence so subsequent graphics reads observe completed uploads cleanly.
	const Kld::HalStatus status = uploadQueue_.flush(
		[this](const Kld::StagedUploadRequest& request) {
			return executeStagedUpload(request);
		});
	if (!status.ok()) {
		return status;
	}
	if (transferCommandBuffer_ != VK_NULL_HANDLE && transferFence_ != VK_NULL_HANDLE) {
		// Record an empty fence marker on the dedicated transfer queue so queue telemetry
		// and lifetime synchronization stay explicit.
		(void)vkResetFences(context_.device(), 1, &transferFence_);
		VkCommandBufferBeginInfo beginInfo {};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		if (vkBeginCommandBuffer(transferCommandBuffer_, &beginInfo) == VK_SUCCESS) {
			(void)vkEndCommandBuffer(transferCommandBuffer_);
			VkSubmitInfo submitInfo {};
			submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			submitInfo.commandBufferCount = 1;
			submitInfo.pCommandBuffers = &transferCommandBuffer_;
			if (vkQueueSubmit(context_.transferQueue(), 1, &submitInfo, transferFence_)
				== VK_SUCCESS) {
				(void)vkWaitForFences(context_.device(), 1, &transferFence_, VK_TRUE,
					UINT64_MAX);
			}
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyFramebuffer(const Kld::OpDestroyFramebuffer& op)
{
	const auto found = framebuffers_.find(op.id);
	if (found == framebuffers_.end()) {
		return failInvalidHandle("framebuffer", op.id);
	}
	if (found->second.backendOwned) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "framebuffer " + std::to_string(op.id)
				    + " belongs to a swapchain; destroy the swapchain instead");
	}
	std::vector<VkRenderPass> pendingRenderPasses;
	for (const VkPassVariant& variant : found->second.passVariants) {
		passInfos_.erase(variant.renderPass);
		if (variant.renderPass != found->second.renderPass) {
			pendingRenderPasses.push_back(variant.renderPass);
		}
	}
	DeferredDestroy deferred {};
	deferred.framebuffer_ = found->second.framebuffer;
	deferred.renderPass_ = found->second.renderPass;
	deferred.renderPasses_ = std::move(pendingRenderPasses);
	defer(deferred);
	if (boundFramebuffer_ == op.id) {
		endActiveRenderPass();
		boundFramebuffer_ = Kld::DefaultFramebuffer;
	}
	framebuffers_.erase(found);
	return Kld::HalOk;
}

const VkPassInfo* CommandExecutor::currentPassInfo() const
{
	const auto found = passInfos_.find(activePass_);
	return found == passInfos_.end() ? nullptr : &found->second;
}

}
