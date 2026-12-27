#ifndef KALDIVKCOMMANDEXECUTOR_HPP
#define KALDIVKCOMMANDEXECUTOR_HPP
/**
 * @file VkCommandExecutor.hpp
 * @brief Vulkan implementation of `Kld::Device::processCommandQueue()`.
 *
 * @section kaldivk_executor_model Execution model
 *
 * The executor keeps **three frames in flight**. `process()` records into the
 * current frame slot's command buffer and submits it when the call ends (or when a
 * frame is presented) **without waiting**; work is awaited only when a slot is
 * about to be reused, or when a command needs host-visible results (`MapBuffer`,
 * readbacks, query results, explicit barriers around a swapchain recreate).
 *
 * Each slot owns its command pool, command buffer, submit fence, a descriptor-pool
 * ring and its own deferred-destruction list, so a slot's retired objects are freed
 * as soon as its fence signals instead of when the device goes idle. A frame opened
 * with `BeginFrame` keeps its command buffer open until `Present`; a command that
 * needs host results mid-frame flushes and re-opens it, which is why the swapchain
 * render passes use `LOAD`/`STORE` and keep a stable attachment layout.
 *
 * @section kaldivk_executor_memory Memory policy
 *
 * Allocation goes through `VkMemoryAllocator` (`VkMemory.hpp`), so the executor
 * only decides *where* a resource lives, never how the memory type is picked:
 *
 * - **Device-local**: vertex, index and plain transfer buffers, plus every image.
 *   Static data is uploaded once through the staging ring, then read by the GPU at
 *   full bandwidth.
 * - **Host-visible, persistently mapped**: buffers flagged `BUFFER_USAGE_UNIFORM`,
 *   `BUFFER_USAGE_STORAGE`, `BUFFER_USAGE_INDIRECT` or `BUFFER_USAGE_READBACK`.
 *   Those are rewritten every frame (or read by the host), so a GPU round-trip
 *   would be pure overhead.
 *
 * The staging ring is one host-visible buffer per frame slot, bumped per upload. A
 * slice is only overwritten after the slot's fence signalled - either because the
 * slot was reused or because the ring wrapped - so a copy never reads bytes the
 * host has already replaced. `MapBuffer`, `UpdateBuffer` and `ReadBuffer` work on
 * either kind of buffer: the device-local path stages the transfer instead of
 * touching a mapping the buffer does not have.
 *
 * @section kaldivk_executor_scope Implemented command scope
 *
 * Implemented: buffers (create/destroy/resize/update/map); 1D, 2D, 3D, array and
 * cube textures plus 2D, multisampled and depth/stencil images
 * (create/destroy/resize/update/readback, compressed uploads, blit-chain mip
 * generation, `vkCmdResolveImage` resolves); samplers; framebuffers - including
 * multisampled attachments, each with its own render pass and sample count -
 * graphics pipelines from SPIR-V with a pipeline-variant cache and one descriptor
 * set per binding kind; compute pipelines and dispatch; texture/sampler/uniform/
 * storage-buffer/storage-image bindings; every draw and indirect form; tessellated patch
 * draws (`OpDrawPatches`, with the patch size baked into the pipeline as Vulkan requires);
 * alpha-to-coverage and logical blend operations; viewport and
 * scissor; clears; barriers/transitions; buffer and image copies; occlusion and
 * timestamp queries; debug labels (`VK_EXT_debug_utils`); explicit swapchain
 * objects; and the default swapchain path (`BeginFrame`/`EndFrame`/`Present`).
 *
 * Deliberately unsupported (`HalStatusCode::UnsupportedBaseline`): base-instance
 * draws (Vulkan 1.0 has no base-instance draw parameter without
 * `VK_KHR_shader_draw_parameters`), vertex instance divisors above 1
 * (`VK_EXT_vertex_attribute_divisor`), per-sampler LOD bias (a Vulkan 1.1 feature),
 * mip generation for depth/stencil and block-compressed images, blits and readback
 * of depth/stencil images, readback of block-compressed images, block-compressed
 * uploads whose extents are not multiples of four, and explicit swapchains with a
 * depth attachment or caller-declared images. Limits come from
 * `Vk::probeCapabilities()`.
 *
 * The newer HAL commands are handled through the optional device extensions `Vk::Context` now
 * enables when the device offers them - it chains each extension's feature struct into device
 * creation and records the enabled names, and every command below checks both before calling an
 * extension entry point:
 *
 * | Command | Extension / feature |
 * |---|---|
 * | `OpDispatchMesh`, mesh/amplification stages | `VK_EXT_mesh_shader` (`vkCmdDrawMeshTasksEXT`) |
 * | `OpBeginStreamOutput` / `OpEndStreamOutput` | `VK_EXT_transform_feedback` (one target; the primitive count is refused because a pool's query type is fixed) |
 * | `conservativeRaster` | `VK_EXT_conservative_rasterization` (pipeline variant) |
 * | `shadingRate` | `VK_KHR_fragment_shading_rate` (`vkCmdSetFragmentShadingRateKHR`, dynamic state) |
 * | `rasterizerOrderedViews` | `VK_EXT_fragment_shader_interlock` (the shader declares the ordering) |
 *
 * Still refused, because the hardware API has no equivalent or the backend's structure cannot
 * express it:
 *
 * | Command | Why |
 * |---|---|
 * | `OpBindTile`, `OpCreateTexture2D` with `tiled` | sparse binding is a queue submission, and the images need sparse flags on a sparse-binding queue |
 * | `forcedSampleCount` | the render pass owns the sample count |
 * | `StorageImageBindingLayout::count == 0` | needs variable-count descriptor sets (`VK_EXT_descriptor_indexing`) |
 * | `OpCreateTexture2D` with `feedbackMap` | no such Vulkan extension exists in the specification |
 *
 * `D3D::FeatureStatus::BackendPending` exists for exactly the remaining rows: the HAL
 * can ask for the command and the device may have the hardware, but this executor has
 * no translation for it.
 */
#include "VkCapabilities.hpp"
#include "VkContext.hpp"
#include "VkMemory.hpp"
#include "VkUtil.hpp"
#include <Kaldi/KldHal.hpp>
#include <Kaldi/KldRenderPassPlan.hpp>
#include <Kaldi/KldUploadScheduler.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Vk {

/** @brief One device-local image plus its view and tracked layout. */
struct VkTextureObject {
	VkImage image = VK_NULL_HANDLE;
	/** @brief VMA allocation backing @ref image. */
	VmaAllocation allocation = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VkFormat format = VK_FORMAT_UNDEFINED;
	Kld::TextureFormat euphemyFormat {};
	VkImageType imageType = VK_IMAGE_TYPE_2D;
	VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
	std::uint32_t width = 0;
	std::uint32_t height = 1;
	/** @brief Mip-0 depth of a 3D image, or 1. */
	std::uint32_t depth = 1;
	/** @brief Array layers, or 6 for a cube map. */
	std::uint32_t layers = 1;
	std::uint32_t levels = 1;
	VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
	VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
	VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
	VkImageUsageFlags usage = 0;
	/** @brief True for BC1/BC2/BC3 storage (row pitch is measured in blocks). */
	bool compressed = false;
	/** @brief True when the image was created with `CUBE_COMPATIBLE`. */
	bool cube = false;
	/** @brief Per-`(mip << 16 | layer)` single-slice views created by sliceView. */
	std::vector<std::pair<std::uint32_t, VkImageView>> sliceViews;
};

/**
 * @brief One buffer plus the VMA allocation that backs it.
 *
 * `hostVisible` mirrors the memory the allocator chose: uniform, storage, indirect
 * and readback buffers stay mappable for the caller, while static vertex/index and
 * transfer buffers live in device-local memory and are filled through the staging
 * ring instead.
 */
struct VkBufferObject {
	VkBuffer buffer = VK_NULL_HANDLE;
	/** @brief VMA allocation backing @ref buffer. */
	VmaAllocation allocation = VK_NULL_HANDLE;
	/** @brief Persistent mapping; null for device-local buffers. */
	void* mapped = nullptr;
	std::uint32_t size = 0;
	/** @brief `Kld::BufferUsage` bitmask the buffer was created with. */
	std::uint32_t policy = 0;
	/** @brief True when the buffer is mappable (see the memory policy). */
	bool hostVisible = false;
};

/** @brief One sampler object. */
struct VkSamplerObject {
	VkSampler sampler = VK_NULL_HANDLE;
};

/**
 * @brief One render-pass variant of a framebuffer, keyed by its whole pass policy.
 *
 * A framebuffer's base pass is created at LOAD/STORE with one subpass. A `BeginRenderPass` that
 * asks for a different attachment policy, subpass layout or dependency list selects the matching
 * variant, which is created on first use and cached here. `policy` is the signature it was built
 * for: two words per colour attachment in index order (`load`, `store`; zero keeps, one discards),
 * then four for the depth attachment (`depthLoad`, `depthStore`, `stencilLoad`, `stencilStore`),
 * then the subpass list and the dependency list.
 */
struct VkPassVariant {
	std::vector<std::uint32_t> policy;
	VkRenderPass renderPass = VK_NULL_HANDLE;
};

/** @brief One render pass + framebuffer pair built from image attachments. */
struct VkFramebufferObject {
	VkRenderPass renderPass = VK_NULL_HANDLE;
	VkFramebuffer framebuffer = VK_NULL_HANDLE;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::vector<VkFormat> colorFormats;
	std::vector<VkImageView> colorViews;
	VkFormat depthFormat = VK_FORMAT_UNDEFINED;
	bool hasDepth = false;
	bool hasStencil = false;
	/** @brief True when the depth attachment was attached for stencil only (stencil-only role). */
	bool stencilOnly = false;
	/**
	 * @brief The base pass's attachment policy followed by every variant created so far.
	 *
	 * The first entry is always the base pass (`renderPass`) with its own policy, so a lookup
	 * never has to special-case the default.
	 */
	std::vector<VkPassVariant> passVariants;
	/** @brief Sample count of every attachment (Vulkan needs one value). */
	VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
	/**
	 * @brief True when the executor owns this framebuffer on behalf of a swapchain.
	 *
	 * Such entries are published under a handle from the backend-reserved range
	 * (`Kld::BackendHandleBase` upwards) so an acquire callback can hand the
	 * caller something usable with `BindFramebuffer`/`BeginRenderPass`. The
	 * caller must not destroy them: `DestroyFramebuffer` rejects them, and
	 * `DestroySwapchain` retires them.
	 */
	bool backendOwned = false;
};

/**
 * @brief One explicit swapchain: images, views, backend-owned framebuffers.
 *
 * Vulkan owns the presentable images, so they are never exposed as `Image`
 * handles; instead every image gets a framebuffer handle from the
 * backend-reserved range, which is what `SwapchainAcquireInfo` reports. That is
 * the whole draw path of an explicit swapchain: acquire, bind the reported
 * framebuffer, draw, present by image index.
 *
 * The render pass mirrors the default swapchain pass: one color attachment that
 * stays in `COLOR_ATTACHMENT_OPTIMAL` with `LOAD`/`STORE`. The acquire transitions
 * the image in and the present transitions it back to `PRESENT_SRC_KHR`, which is
 * what keeps a re-begun pass valid.
 */
struct VkSwapchainObject {
	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	VkRenderPass renderPass = VK_NULL_HANDLE;
	VkFormat format = VK_FORMAT_UNDEFINED;
	VkExtent2D extent {};
	std::vector<VkImage> images;
	std::vector<VkImageView> views;
	std::vector<VkFramebuffer> framebuffers;
	/** @brief Handles reported through `SwapchainAcquireInfo::framebuffer`. */
	std::vector<Kld::HandleId> framebufferHandles;
	Kld::PresentMode presentMode = Kld::PresentMode::Fifo;
	std::uint32_t currentImage = 0;
	bool acquired = false;
};

/** @brief A descriptor slot declared by a pipeline's binding layout. */
struct VkDescriptorSlot {
	std::uint32_t binding = 0;
	VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
	std::uint32_t count = 1;
	VkShaderStageFlags stages = 0;
	/** @brief Subpass input-attachment index (used by set 5 / `INPUT_ATTACHMENT`). */
	std::uint32_t inputAttachmentIndex = 0;
};

/** @brief Everything that affects a baked graphics pipeline. */
struct VkPipelineState {
	bool lines = false;
	bool blendEnabled = false;
	VkBlendFactor srcColor = VK_BLEND_FACTOR_ONE;
	VkBlendFactor dstColor = VK_BLEND_FACTOR_ZERO;
	VkBlendFactor srcAlpha = VK_BLEND_FACTOR_ONE;
	VkBlendFactor dstAlpha = VK_BLEND_FACTOR_ZERO;
	VkBlendOp colorOp = VK_BLEND_OP_ADD;
	VkBlendOp alphaOp = VK_BLEND_OP_ADD;
	VkColorComponentFlags colorMask = 0xF;
	bool depthTest = false;
	bool depthWrite = false;
	VkCompareOp depthCompare = VK_COMPARE_OP_ALWAYS;
	bool stencilTest = false;
	VkStencilOpState front {};
	VkStencilOpState back {};
	VkCullModeFlags cullMode = VK_CULL_MODE_NONE;
	VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	bool depthClamp = false;
	bool depthBias = false;
	float biasConstant = 0.0f;
	float biasClamp = 0.0f;
	float biasSlope = 0.0f;
	bool hasDepth = false;
	/** @brief True when the variant is built for `VK_PRIMITIVE_TOPOLOGY_PATCH_LIST`. */
	bool patches = false;
	/** @brief `VkPipelineMultisampleStateCreateInfo::alphaToCoverageEnable`. */
	bool alphaToCoverage = false;
	/** @brief True when the colour combine is a bitwise operation instead of a blend. */
	bool logicOpEnable = false;
	/** @brief Which bitwise operation, when @ref logicOpEnable is set. */
	VkLogicOp logicOp = VK_LOGIC_OP_COPY;
	/** @brief `VkPipelineRasterizationConservativeStateCreateInfoEXT::conservativeRasterizationMode`. */
	VkConservativeRasterizationModeEXT conservativeRaster =
		VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT;
	/**
	 * @brief Subpass the pipeline is created for.
	 *
	 * Vulkan bakes the subpass index and that subpass's attachment set into pipeline creation, so
	 * it is part of the variant key: the same state in another subpass is another pipeline.
	 */
	std::uint32_t subpass = 0;

	/** @brief Lexicographic key for the variant cache. */
	auto asTuple() const noexcept
	{
		return std::tie(lines, blendEnabled, srcColor, dstColor, srcAlpha, dstAlpha, colorOp,
				alphaOp, colorMask, depthTest, depthWrite, depthCompare, stencilTest,
				front.failOp, front.passOp, front.depthFailOp, front.compareOp,
				front.compareMask, front.writeMask, front.reference, back.failOp,
				back.passOp, back.depthFailOp, back.compareOp, back.compareMask,
				back.writeMask, back.reference, cullMode, frontFace, depthClamp,
				depthBias, biasConstant, biasClamp, biasSlope, hasDepth, patches,
				alphaToCoverage, logicOpEnable, logicOp, conservativeRaster, subpass);
	}
	bool operator<(const VkPipelineState& other) const noexcept
	{
		return asTuple() < other.asTuple();
	}
};

/**
 * @brief One graphics or compute pipeline together with its variants.
 *
 * @section kaldivk_pipeline_sets Descriptor sets
 *
 * Vulkan gives a descriptor set one namespace for all binding kinds, while Kaldi
 * numbers each kind independently (texture unit 0, sampler unit 0, uniform block
 * 0, ...). The executor therefore maps each kind to its own set index, with the
 * portable slot number as the binding inside that set:
 *
 * | Set | Kaldi binding kind                         |
 * |-----|--------------------------------------------|
 * | 0   | sampled textures (`BindTexture`)           |
 * | 1   | samplers (`BindSampler`)                   |
 * | 2   | uniform buffers (`BindUniformBuffer`)      |
 * | 3   | storage buffers (`BindStorageBuffer`)      |
 * | 4   | storage images (`BindStorageImage`)        |
 *
 * That is exactly how compiled HLSL declares them - `[[vk::binding(0, 0)]]` for a
 * `Texture2D`, `[[vk::binding(0, 1)]]` for its `SamplerState`, `[[vk::binding(0, 2)]]`
 * for a `cbuffer` - so no renumbering of the shader is needed and two kinds can
 * never collide on one binding.
 */
struct VkPipelineObject {
	VkPipelineLayout layout = VK_NULL_HANDLE;
	std::array<VkDescriptorSetLayout, 6> setLayouts {};
	/**
	 * @brief Descriptor types/counts this pipeline needs from a pool.
	 *
	 * Sets themselves come from the frame slot's descriptor ring (see
	 * `FrameSlot`), because a set must not be reset while the submission that
	 * reads it is still running. This vector only describes how large a pool has
	 * to be, so the first allocation for a pipeline can size one correctly.
	 */
	std::vector<VkDescriptorPoolSize> poolSizes;
	std::array<std::vector<VkDescriptorSlot>, 6> slotsByKind;
	std::vector<std::vector<std::uint32_t>> spirv;
	std::vector<VkShaderStageFlagBits> stages;
	std::vector<Kld::AttributeDescriptor> attributes;
	std::size_t stride = 0;
	/// @brief Stride of the per-instance stream (binding 1); `0` when no attribute is `Instance`.
	std::size_t instanceStride = 0;
	std::map<VkRenderPass, std::map<VkPipelineState, VkPipeline>> variants;
	/**
	 * @brief Control points per patch, or zero for a pipeline that does not tessellate.
	 *
	 * Vulkan bakes this into the pipeline (`VkPipelineTessellationStateCreateInfo`), so it is
	 * fixed at creation; `OpDrawPatches` may restate it but not change it.
	 */
	std::uint32_t patchControlPoints = 0;
	/** @brief Subpass the pipeline is created for (`OpCreatePipeline::subpass`). */
	std::uint32_t subpass = 0;
	/**
	 * @brief Fixed-function state the pipeline carries from creation (`OpCreatePipeline::state`).
	 *
	 * When set, `bindPipeline` copies it into the executor's current state, so one
	 * `OpBindPipeline` carries the material's state and a variant is created for it. False keeps
	 * the dynamic state every `OpSet*State` records.
	 */
	bool hasFixedState = false;
	VkPipelineState fixedState;
	VkPipeline computePipeline = VK_NULL_HANDLE;
	/** @brief True for a compute pipeline (selects the descriptor bind point). */
	bool compute = false;
	std::string name;
};

/** @brief A query pool with its Kaldi query type. */
struct VkQueryPoolObject {
	VkQueryPool pool = VK_NULL_HANDLE;
	Kld::QueryType type = Kld::QueryType::Occlusion;
	std::uint32_t count = 0;
};

/**
 * @brief Attachment formats of one render pass.
 *
 * Vulkan bakes attachment formats into both the render pass and every graphics
 * pipeline variant that draws into it, so the executor keeps a registry keyed by
 * `VkRenderPass`. The default swapchain pass registers itself when the swapchain
 * is (re)created; `CreateFramebuffer` registers the pass it builds.
 */
struct VkPassInfo {
	std::vector<VkFormat> colorFormats;
	std::vector<VkImageView> colorViews;
	VkFormat depthFormat = VK_FORMAT_UNDEFINED;
	bool hasDepth = false;
	bool hasStencil = false;
	std::uint32_t layers = 1;
	/** @brief Attachment sample count; the pipeline variant must match it. */
	VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
	/** @brief Number of subpasses the pass was created with; a pipeline's subpass must be below it. */
	std::uint32_t subpassCount = 1;
	/**
	 * @brief The base render pass of the framebuffer this pass is a variant of.
	 *
	 * Pipelines are cached and created against the base pass: a variant differs only in
	 * load/store ops, which Vulkan's render-pass compatibility rule allows, so one pipeline
	 * serves every variant and a pass variant costs no extra pipeline compile.
	 */
	VkRenderPass base = VK_NULL_HANDLE;
};

/**
 * @brief Executes Kaldi command queues on a `Vk::Context`.
 */
class CommandExecutor {
public:
	CommandExecutor(Context& context, const Kld::HalCapabilities& capabilities);
	~CommandExecutor();

	CommandExecutor(const CommandExecutor&) = delete;
	CommandExecutor& operator=(const CommandExecutor&) = delete;

	/** @brief Executes @p commands; see the file comment for the submission model. */
	Kld::HalStatus process(std::span<const Kld::GfxOp> commands);

	/** @brief Returns the VMA memory allocator backing this executor. */
	const MemoryAllocator& memory() const noexcept { return memory_; }

	/** @brief Returns the last debug-label/opcode breadcrumb captured on failure. */
	const char* lastBreadcrumb() const noexcept { return lastBreadcrumb_.c_str(); }

	/** @brief Configures the per-flush budget for time-sliced staging uploads (HAL 1.1). */
	void setUploadBudget(Kld::StagingUploadBudget budget) noexcept { uploadQueue_.setBudget(budget); }
	/** @brief Returns the active time-sliced staging upload budget (HAL 1.1). */
	Kld::StagingUploadBudget uploadBudget() const noexcept { return uploadQueue_.budget(); }
	/** @brief Drains queued async staging uploads up to budget (HAL 1.1). */
	Kld::HalStatus flushAsyncUploads();
	/** @brief Returns staging upload scheduler telemetry (HAL 1.1). */
	Kld::StagingUploadStats stagingUploadStats() const noexcept { return uploadQueue_.stats(); }

	/** @brief Releases every resource and swapchain object. Requires an idle device. */
	void releaseAll() noexcept;

	/** @brief Number of commands executed since construction. */
	std::uint64_t executedCommands() const noexcept { return executedCommands_; }

private:
	/** @brief One object whose physical destruction waits for its frame slot. */
	struct DeferredDestroy {
		VkBuffer buffer_ = VK_NULL_HANDLE;
		VmaAllocation bufferAllocation_ = VK_NULL_HANDLE;
		VkImage image_ = VK_NULL_HANDLE;
		VmaAllocation imageAllocation_ = VK_NULL_HANDLE;
		VkImageView view_ = VK_NULL_HANDLE;
		std::vector<VkImageView> views_;
		VkSampler sampler_ = VK_NULL_HANDLE;
		VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
		VkRenderPass renderPass_ = VK_NULL_HANDLE;
		std::vector<VkRenderPass> renderPasses_;
		VkPipeline pipeline_ = VK_NULL_HANDLE;
		VkPipelineLayout layout_ = VK_NULL_HANDLE;
		VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
		VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
		VkQueryPool queryPool_ = VK_NULL_HANDLE;
	};

	/**
	 * @brief One host-visible region of the current frame slot's staging ring.
	 *
	 * Valid until the slot's fence signals, which is also when the ring rewinds.
	 * `size` is the *reservation*, aligned so a non-coherent flush can name it: the
	 * caller copies at most the bytes it asked for.
	 */
	struct StagingSlice {
		VkBuffer buffer = VK_NULL_HANDLE;
		VmaAllocation allocation = VK_NULL_HANDLE;
		void* mapped = nullptr;
		std::uint32_t offset = 0;
		std::uint32_t size = 0;
	};

	/**
	 * @brief Host-visible upload ring owned by one frame slot.
	 *
	 * Static data travels through this buffer instead of living in host-visible
	 * memory for its whole life. `cursor` only rewinds once the slot's fence
	 * signalled, so a slice is never overwritten while the copy that reads it is
	 * still queued; the ring grows instead of wrapping in the middle of a frame
	 * whenever one frame stages more than it holds.
	 */
	struct StagingRing {
		VkBuffer buffer = VK_NULL_HANDLE;
		VmaAllocation allocation = VK_NULL_HANDLE;
		std::uint8_t* mapped = nullptr;
		std::uint32_t capacity = 0;
		/** @brief Next free byte offset. */
		std::uint32_t cursor = 0;
	};

	/**
	 * @brief One frame in flight: command pool, command buffer, fence, descriptors.
	 *
	 * Submission rotates through these slots. A slot may be submitted and left
	 * running; the executor only waits for its fence when the slot is about to be
	 * reused (a real frames-in-flight ring) or when a command needs host-visible
	 * results (`Buffer::map`, readbacks, query results, and the paths that call
	 * `submitAndWait()`).
	 *
	 * Descriptor pools live here rather than in the pipeline objects: every draw
	 * writes its own descriptor sets, and a set must not be reset while the
	 * submission that reads it is still running. Resetting a slot's pools together
	 * with its command pool (on reuse, once the fence signalled) gives exactly that
	 * lifetime, so the sets behave as a per-frame ring instead of accumulating.
	 *
	 * `deferred` is the slot's retirement list: objects destroyed by a command
	 * recorded here are freed when *this* slot's fence signals, not when the whole
	 * device goes idle.
	 */
	/**
	 * @brief One descriptor pool of the slot's ring plus the capacity it was created with.
	 *
	 * The pool is never asked for a set it cannot hold. Vulkan requires a driver to answer that
	 * with `VK_ERROR_OUT_OF_POOL_MEMORY`, but the validation layer reports the attempt as an
	 * error even when the executor handles it, and NVIDIA answers it with
	 * `VK_ERROR_OUT_OF_DEVICE_MEMORY` instead. Tracking the remaining counts per type (they reset
	 * together with the pool in `ensureRecording`) keeps the allocator away from pools that are
	 * full for the layout it is about to allocate for.
	 */
	struct DescriptorPoolSlot {
		VkDescriptorPool pool = VK_NULL_HANDLE;
		std::uint32_t maxSets = 0;
		std::uint32_t setsRemaining = 0;
		std::map<VkDescriptorType, std::uint32_t> capacity;
		std::map<VkDescriptorType, std::uint32_t> remaining;
	};

	struct DescriptorSetKey {
		static constexpr std::size_t kMaxWords = 48u;
		VkDescriptorSetLayout layout = VK_NULL_HANDLE;
		std::uint32_t kind = 0u;
		std::uint32_t wordCount = 0u;
		std::array<std::uint64_t, kMaxWords> words {};
		bool operator==(const DescriptorSetKey& other) const noexcept
		{
			return layout == other.layout && kind == other.kind
				&& wordCount == other.wordCount
				&& (wordCount == 0u
				    || std::memcmp(words.data(), other.words.data(),
						   wordCount * sizeof(std::uint64_t))
					       == 0);
		}
	};
	struct DescriptorSetKeyHash {
		std::size_t operator()(const DescriptorSetKey& key) const noexcept
		{
			std::size_t h = std::hash<std::uint64_t>{}(reinterpret_cast<std::uint64_t>(key.layout));
			h ^= std::hash<std::uint32_t>{}(key.kind) + 0x9e3779b9u + (h << 6) + (h >> 2);
			h ^= std::hash<std::uint32_t>{}(key.wordCount) + 0x9e3779b9u + (h << 6) + (h >> 2);
			for (std::uint32_t i = 0u; i < key.wordCount; ++i) {
				h ^= std::hash<std::uint64_t>{}(key.words[i]) + 0x9e3779b9u + (h << 6) + (h >> 2);
			}
			return h;
		}
	};

	struct FrameSlot {
		VkCommandPool pool = VK_NULL_HANDLE;
		VkCommandBuffer commands = VK_NULL_HANDLE;
		VkFence fence = VK_NULL_HANDLE;
		/** @brief True between `vkQueueSubmit` and the fence wait. */
		bool pending = false;
		std::vector<DescriptorPoolSlot> descriptorPools;
		std::unordered_map<DescriptorSetKey, VkDescriptorSet, DescriptorSetKeyHash> descriptorSetCache;
		std::vector<DeferredDestroy> deferred;
		/** @brief Upload ring whose slices live as long as this slot's work. */
		StagingRing staging;
	};

	Kld::HalStatus createBuffer(const Kld::OpCreateBufferObject&);
	Kld::HalStatus destroyBuffer(const Kld::OpDestroy&);
	Kld::HalStatus resizeBuffer(const Kld::OpResizeBufferObject&);
	Kld::HalStatus updateBuffer(const Kld::OpUpdateBufferObject&);
	Kld::HalStatus mapBuffer(const Kld::OpMapBufferObject&);
	Kld::HalStatus createVertexArray(const Kld::OpCreateVertexArrayObject&);
	Kld::HalStatus createTexture1D(const Kld::OpCreateTexture1D&);
	Kld::HalStatus createTexture2D(const Kld::OpCreateTexture2D&);
	Kld::HalStatus createCompressedTexture2D(const Kld::OpCreateCompressedTexture2D&);
	Kld::HalStatus createTextureFromDecodeTarget(const Kld::OpCreateTexture2DFromDecodeTarget&);
	Kld::HalStatus createTexture3D(const Kld::OpCreateTexture3D&);
	Kld::HalStatus createTextureCube(const Kld::OpCreateTextureCube&);
	Kld::HalStatus createTexture2DArray(const Kld::OpCreateTexture2DArray&);
	Kld::HalStatus destroyTexture(const Kld::OpDestroy&);
	Kld::HalStatus resizeTexture2D(const Kld::OpResizeTexture2D&);
	Kld::HalStatus updateTexture2D(const Kld::OpUpdateTexture2D&);
	Kld::HalStatus updateCompressedTexture2D(const Kld::OpUpdateCompressedTexture2D&);
	Kld::HalStatus updateTextureCubeFace(const Kld::OpUpdateTextureCubeFace&);
	Kld::HalStatus updateTexture2DArray(const Kld::OpUpdateTexture2DArray&);
	Kld::HalStatus blitTexture2D(const Kld::OpBlitTexture2D&);
	Kld::HalStatus generateTextureMipmaps(const Kld::OpGenerateTextureMipmaps&);
	Kld::HalStatus createSampler(const Kld::OpCreateSampler&);
	Kld::HalStatus destroySampler(const Kld::OpDestroy&);
	Kld::HalStatus createImage2D(const Kld::OpCreateImage2D&);
	Kld::HalStatus resizeImage2D(const Kld::OpResizeImage2D&);
	Kld::HalStatus createMultisampledImage2D(const Kld::OpCreateMultisampledImage2D&);
	Kld::HalStatus updateImage2D(const Kld::OpUpdateImage2D&);
	Kld::HalStatus blitImage2D(const Kld::OpBlitImage2D&);
	Kld::HalStatus resolveImage2D(const Kld::OpResolveImage2D&);
	Kld::HalStatus destroyImage(const Kld::OpDestroyImage&);
	Kld::HalStatus createFramebuffer(const Kld::OpCreateFramebuffer&);
	Kld::HalStatus destroyFramebuffer(const Kld::OpDestroyFramebuffer&);
	Kld::HalStatus bindFramebuffer(const Kld::OpBindFramebuffer&);
	Kld::HalStatus beginFrame(const Kld::OpBeginFrame&);
	Kld::HalStatus endFrame(const Kld::OpEndFrame&);
	Kld::HalStatus clearColorAttachment(const Kld::OpClearColorAttachment&);
	Kld::HalStatus clearDepthStencilAttachment(const Kld::OpClearDepthStencilAttachment&);
	Kld::HalStatus present(const Kld::OpPresent&);
	Kld::HalStatus createPipeline(const Kld::OpCreatePipeline&);
	Kld::HalStatus createComputePipeline(const Kld::OpCreateComputePipeline&);
	Kld::HalStatus destroyPipeline(const Kld::OpDestroyPipeline&);
	Kld::HalStatus destroyComputePipeline(const Kld::OpDestroyComputePipeline&);
	Kld::HalStatus bindPipeline(const Kld::OpBindPipeline&);
	Kld::HalStatus bindComputePipeline(const Kld::OpBindComputePipeline&);
	Kld::HalStatus bindTexture(const Kld::OpBindTexture&);
	Kld::HalStatus bindSampler(const Kld::OpBindSampler&);
	Kld::HalStatus bindUniformBuffer(const Kld::OpBindUniformBuffer&);
	Kld::HalStatus bindStorageBuffer(const Kld::OpBindStorageBuffer&);
	Kld::HalStatus bindStorageImage(const Kld::OpBindStorageImage&);
	Kld::HalStatus bindVertexBuffer(const Kld::OpBindVertexBuffer&);
	Kld::HalStatus bindIndexBuffer(const Kld::OpBindIndexBuffer&);
	Kld::HalStatus drawTriangles(const Kld::OpDrawTriangles&);
	Kld::HalStatus drawIndexedTriangles(const Kld::OpDrawIndexedTriangles&);
	Kld::HalStatus drawLines(const Kld::OpDrawLines&);
	Kld::HalStatus drawIndexedLines(const Kld::OpDrawIndexedLines&);
	Kld::HalStatus drawTrianglesInstanced(const Kld::OpDrawTrianglesInstanced&);
	Kld::HalStatus drawIndexedTrianglesInstanced(const Kld::OpDrawIndexedTrianglesInstanced&);
	Kld::HalStatus drawLinesInstanced(const Kld::OpDrawLinesInstanced&);
	Kld::HalStatus drawIndexedLinesInstanced(const Kld::OpDrawIndexedLinesInstanced&);
	Kld::HalStatus drawIndirect(const Kld::OpDrawIndirect&);
	Kld::HalStatus drawIndexedIndirect(const Kld::OpDrawIndexedIndirect&);
	Kld::HalStatus drawPatches(const Kld::OpDrawPatches&);
	Kld::HalStatus bindTile(const Kld::OpBindTile&);
	Kld::HalStatus dispatchMesh(const Kld::OpDispatchMesh&);
	Kld::HalStatus beginStreamOutput(const Kld::OpBeginStreamOutput&);
	Kld::HalStatus endStreamOutput(const Kld::OpEndStreamOutput&);
	Kld::HalStatus setViewport(const Kld::OpSetViewport&);
	Kld::HalStatus setScissor(const Kld::OpSetScissor&);
	Kld::HalStatus setBlendState(const Kld::OpSetBlendState&);
	Kld::HalStatus setDepthStencilState(const Kld::OpSetDepthStencilState&);
	Kld::HalStatus setRasterizerState(const Kld::OpSetRasterizerState&);
	/// @brief Converts @p op into @p target, shared by the dynamic setter and pipeline creation.
	Kld::HalStatus applyBlendState(const Kld::OpSetBlendState& op, VkPipelineState& target);
	/// @brief Converts @p op into @p target; see @ref applyBlendState.
	Kld::HalStatus applyDepthStencilState(const Kld::OpSetDepthStencilState& op,
					      VkPipelineState& target);
	/// @brief Converts @p op into @p target; the dynamic shading-rate side effect stays in
	///        @ref setRasterizerState (a fixed state cannot carry one).
	Kld::HalStatus applyRasterizerState(const Kld::OpSetRasterizerState& op,
					    VkPipelineState& target);
	Kld::HalStatus transitionResource(const Kld::OpTransitionResource&);
	Kld::HalStatus bufferBarrier(const Kld::OpBufferBarrier&);
	Kld::HalStatus imageBarrier(const Kld::OpImageBarrier&);
	Kld::HalStatus createFence(const Kld::OpCreateFence&);
	Kld::HalStatus destroyFence(const Kld::OpDestroyFence&);
	Kld::HalStatus signalFence(const Kld::OpSignalFence&);
	Kld::HalStatus waitFence(const Kld::OpWaitFence&);
	Kld::HalStatus dispatchCompute(const Kld::OpDispatchCompute&);
	Kld::HalStatus dispatchComputeIndirect(const Kld::OpDispatchComputeIndirect&);
	Kld::HalStatus createQueryPool(const Kld::OpCreateQueryPool&);
	Kld::HalStatus destroyQueryPool(const Kld::OpDestroyQueryPool&);
	Kld::HalStatus resetQueryPool(const Kld::OpResetQueryPool&);
	Kld::HalStatus beginQuery(const Kld::OpBeginQuery&);
	Kld::HalStatus endQuery(const Kld::OpEndQuery&);
	Kld::HalStatus writeTimestamp(const Kld::OpWriteTimestamp&);
	Kld::HalStatus readQueryResults(const Kld::OpReadQueryResults&);
	Kld::HalStatus copyBuffer(const Kld::OpCopyBuffer&);
	Kld::HalStatus copyBufferToImage2D(const Kld::OpCopyBufferToImage2D&);
	Kld::HalStatus copyImage2DToBuffer(const Kld::OpCopyImage2DToBuffer&);
	Kld::HalStatus copyImage2D(const Kld::OpCopyImage2D&);
	Kld::HalStatus readBuffer(const Kld::OpReadBuffer&);
	Kld::HalStatus readImage2D(const Kld::OpReadImage2D&);
	Kld::HalStatus debugLabelBegin(const Kld::OpDebugLabelBegin&);
	Kld::HalStatus debugLabelEnd(const Kld::OpDebugLabelEnd&);
	Kld::HalStatus debugMarker(const Kld::OpDebugMarker&);
	Kld::HalStatus createSwapchain(const Kld::OpCreateSwapchain&);
	Kld::HalStatus destroySwapchain(const Kld::OpDestroySwapchain&);
	Kld::HalStatus resizeSwapchain(const Kld::OpResizeSwapchain&);
	Kld::HalStatus acquireSwapchainImage(const Kld::OpAcquireSwapchainImage&);
	Kld::HalStatus presentSwapchain(const Kld::OpPresentSwapchain&);
	Kld::HalStatus beginRenderPass(const Kld::OpBeginRenderPass&);
	Kld::HalStatus endRenderPass(const Kld::OpEndRenderPass&);
	Kld::HalStatus nextSubpass(const Kld::OpNextSubpass&);

	// Recording, submission and helpers.
	Kld::HalStatus fail(Kld::HalStatusCode code, std::string message);
	Kld::HalStatus failUnsupported(std::string message);
	Kld::HalStatus failInvalidHandle(std::string_view kind, Kld::HandleId id);
	bool isHandleInUse(Kld::HandleId id) const;

	VkBufferObject* buffer(Kld::HandleId id);
	VkTextureObject* texture(Kld::HandleId id);
	VkTextureObject* image(Kld::HandleId id);
	VkSamplerObject* sampler(Kld::HandleId id);
	VkFramebufferObject* framebuffer(Kld::HandleId id);
	VkPipelineObject* pipeline(Kld::HandleId id);
	VkPipelineObject* computePipeline(Kld::HandleId id);
	VkQueryPoolObject* queryPool(Kld::HandleId id);

	Kld::HalStatus ensureRecording();
	/** @brief True when mesh/task shader stages can be created on this device. */
	bool meshShaderAvailable() const noexcept;
	Kld::HalStatus submitAndWait();
	Kld::HalStatus submitCurrent(bool wait);
	Kld::HalStatus flushForHostAccess();
	void waitForAllFrames() noexcept;
	void flushDeferred(std::vector<DeferredDestroy>& list) noexcept;
	void releaseFrameSlot(FrameSlot& slot) noexcept;

	Kld::HalStatus ensureImageLayout(VkTextureObject& object);
	Kld::HalStatus createImageStorage(VkTextureObject& object, VkImageUsageFlags usage);
	Kld::HalStatus uploadImage(VkTextureObject& object, const void* data, std::uint32_t byteSize,
				   std::uint32_t rowPitch, std::uint32_t levelWidth,
				   std::uint32_t levelHeight);
	Kld::HalStatus uploadImageLevel(VkTextureObject& object, std::uint8_t level,
					std::uint16_t x, std::uint16_t y, std::uint16_t layer,
					std::uint16_t width, std::uint16_t height, const void* data,
					std::uint32_t rowPitch, std::uint32_t byteSize);
	Kld::HalStatus generateMips(VkTextureObject& object);
	Kld::HalStatus blitImages(VkTextureObject& source, std::uint16_t sourceX,
				  std::uint16_t sourceY, VkTextureObject& destination,
				  std::uint16_t destinationX, std::uint16_t destinationY,
				  std::uint16_t width, std::uint16_t height);
	/**
	 * @brief Reads a depth and/or stencil image back in the portable texel layout.
	 *
	 * Vulkan can only copy one aspect at a time, so the depth and stencil planes are
	 * gathered separately and interleaved on the host: the depth bytes come first and
	 * the stencil byte is the last byte of the portable texel (see
	 * `pixelByteSize(Kld::TextureFormat)`), which is also what OpenGL returns.
	 */
	Kld::HalStatus readDepthStencilImage2D(const Kld::OpReadImage2D& op, VkTextureObject& object);
	Kld::HalStatus createMappedBuffer(std::uint32_t size, VkBuffer& buffer,
					  VmaAllocation& allocation, void*& mapped);
	void destroyMappedBuffer(VkBuffer& buffer, VmaAllocation& allocation,
				 void*& mapped) noexcept;
	/** @brief Reserves @p size bytes in the current slot's staging ring. */
	Kld::HalStatus requestStaging(std::uint32_t size, StagingSlice& slice);
	/** @brief Makes the host writes in @p slice visible to the device. */
	void flushStaging(const StagingSlice& slice) noexcept;
	/** @brief Makes device writes in @p slice visible to the host. */
	void invalidateStaging(const StagingSlice& slice) noexcept;
	/** @brief Creates or grows the staging ring of @p slot. */
	Kld::HalStatus createStagingRing(FrameSlot& slot, std::uint32_t capacity);
	/** @brief Uploads @p data into a device-local buffer through the staging ring. */
	Kld::HalStatus stagedBufferUpload(const VkBufferObject& object, std::uint32_t offset,
					  std::uint32_t size, const void* data);
	/** @brief Records `object[offset, offset + size)` into @p slice; recording only. */
	void recordBufferToStaging(const VkBufferObject& object, std::uint32_t offset,
				   std::uint32_t size, const StagingSlice& slice) noexcept;
	/** @brief Records @p slice into `object[offset, offset + size)`; recording only. */
	void recordStagingToBuffer(const StagingSlice& slice, const VkBufferObject& object,
				   std::uint32_t offset, std::uint32_t size) noexcept;

	Kld::HalStatus createPipelineLayout(VkPipelineObject& object,
					    const Kld::PipelineBindingLayout* layout);
	Kld::HalStatus createGraphicsVariant(VkPipelineObject& object, VkRenderPass renderPass,
					     const VkPipelineState& state, VkPipeline& pipeline);
	Kld::HalStatus createComputeObject(VkPipelineObject& object);
	Kld::HalStatus updateDescriptors(VkPipelineObject& object);
	/**
	 * @brief Allocates one descriptor set from the current frame slot's ring.
	 *
	 * @param layout The set layout the allocation is for.
	 * @param need Descriptors of each type one set of @p layout takes (`std::map` keyed by
	 *        `VkDescriptorType`); the ring only asks pools whose recorded capacity covers it, so
	 *        a pool sized for an earlier pipeline is never probed.
	 * @param sizes The pipeline's per-kind requirement, widened when a new pool has to be
	 *        appended to the slot.
	 * @param failure When the call returns `VK_NULL_HANDLE`, receives the failing `VkResult`.
	 *
	 * A pool the bookkeeping believed sufficient can still refuse (NVIDIA reports a pool that
	 * lacks the requested descriptor type as `VK_ERROR_OUT_OF_DEVICE_MEMORY`, not as
	 * `VK_ERROR_OUT_OF_POOL_MEMORY`); it is retired for the slot and the next pool, or a fresh
	 * widened one, is tried.
	 */
	VkDescriptorSet allocateDescriptorSet(VkDescriptorSetLayout layout,
					      const std::map<VkDescriptorType, std::uint32_t>& need,
					      const std::vector<VkDescriptorPoolSize>& sizes,
					      VkResult* failure = nullptr);
	/** @brief Fast single-type overload avoiding per-set `std::map` allocation. */
	VkDescriptorSet allocateDescriptorSet(VkDescriptorSetLayout layout,
					      VkDescriptorType kindType,
					      std::uint32_t descriptorCount,
					      const std::vector<VkDescriptorPoolSize>& sizes,
					      VkResult* failure = nullptr);
	Kld::HalStatus prepareDraw(VkPipelineObject*& object, bool lines, bool patches = false);
	VkStencilOpState toStencilState(const Kld::StencilFaceState& state) const;
	VkPipelineState currentPipelineState(bool lines) const;
	Kld::HalStatus bindVertexInputs();
	const VkPassInfo* currentPassInfo() const;

	Kld::HalStatus ensureSwapchain();
	/** @brief Creates the default swapchain; @p oldSwapchain is retired as part of it. */
	Kld::HalStatus createSwapchainObjects(VkSwapchainKHR oldSwapchain = VK_NULL_HANDLE);
	/**
	 * @brief Destroys the default swapchain's views/framebuffers/render pass.
	 *
	 * Keeps `swapchain_` for the caller, so a recreate can pass it as
	 * `oldSwapchain` - a native window backs one swapchain at a time.
	 */
	void releaseSwapchainObjects() noexcept;
	void destroySwapchainObjects() noexcept;
	/**
	 * @brief Notes that a present was queued, so retirement has to wait for it.
	 *
	 * `vkQueuePresentKHR` is not covered by the submit fences, and a presentation
	 * engine may keep a swapchain busy for an unbounded time (a minimised window, a
	 * headless X server, a slow compositor). Blocking the queue would hang the whole
	 * backend there, so a present only *arms a marker*: an empty submission on the
	 * presentation queue, whose fence signals once the queue got past the present.
	 */
	void notePresented() noexcept;
	/**
	 * @brief Waits (bounded) until the presentation queue consumed its last present.
	 * @param timeoutNanoseconds Upper bound for the wait; `0` polls once.
	 * @return True when nothing is pending on the presentation queue any more.
	 */
	bool drainPresentQueue(std::uint64_t timeoutNanoseconds) noexcept;
	/**
	 * @brief Destroys retired swapchains whose present completed; never blocks.
	 * @param timeoutNanoseconds Upper bound for the drain attempt.
	 */
	void flushRetiredSwapchains(std::uint64_t timeoutNanoseconds) noexcept;
	/**
	 * @brief Waits for pending presents and destroys all retired swapchains.
	 *
	 * Used only before recreating a swapchain with `oldSwapchain == VK_NULL_HANDLE`,
	 * where a retired handle still parked in `retiredSwapchains_` can otherwise
	 * block creation with `VK_ERROR_NATIVE_WINDOW_IN_USE_KHR`.
	 */
	void flushRetiredSwapchainsBlocking() noexcept;
	/**
	 * @brief Hands a swapchain handle to the deferred-destruction list.
	 *
	 * A handle whose last present is still on the queue cannot be destroyed, so it
	 * is parked here and released by @ref flushRetiredSwapchains once the marker
	 * fence signals - or by `releaseAll()`, after the device is idle.
	 */
	void retireSwapchainHandle(VkSwapchainKHR swapchain) noexcept;
	/**
	 * @brief Destroys the views/framebuffers/render pass of @p object and its handles.
	 *
	 * Leaves `swapchain`, `surface`, `format`, `extent` and `presentMode` alone: those
	 * are the pieces a resize carries over to the replacement swapchain.
	 */
	void releaseSwapchainResources(VkSwapchainObject& object) noexcept;
	/** @brief How long a swapchain destroy/resize may block on the present queue. */
	static constexpr std::uint64_t kPresentDrainTimeout = 100000000ull;
	Kld::HalStatus acquireDefaultImage();
	/**
	 * @brief Begins a render pass on @p framebufferId unless one is already active there.
	 *
	 * Without a @p descriptor an active pass simply continues: that is the implicit pass a
	 * draw or a clear gets when the caller never began one, and it must stay the pass that was
	 * begun with whichever load/store policy was asked for. With a descriptor, the pass is
	 * the one whose attachment policy matches it - the framebuffer's base pass for LOAD/STORE,
	 * a cached variant otherwise; an active pass with a different policy is ended first.
	 */
	Kld::HalStatus ensureRenderPass(Kld::HandleId framebufferId,
			const Kld::RenderPassDescriptor* descriptor = nullptr);
	/**
	 * @brief Selects the render pass variant for @p descriptor's attachment policy.
	 *
	 * @param target Framebuffer the pass is over.
	 * @param descriptor The begin-pass metadata; only its load/store ops are read.
	 * @param pass Receives the render pass to begin with.
	 * @return `HalOk`, or the failure of the variant's `vkCreateRenderPass`.
	 */
	Kld::HalStatus acquireRenderPass(VkFramebufferObject& target,
			const Kld::RenderPassDescriptor& descriptor, VkRenderPass& pass);
	/**
	 * @brief Creates a render pass over @p target's attachments for one whole pass policy.
	 * @param target Framebuffer whose attachment formats, samples and depth aspect describe the pass.
	 * @param policy Attachment policy: two words per colour attachment, then four for depth/stencil.
	 * @param descriptor The begin-pass metadata the subpasses and dependencies come from, or null
	 *        for the implicit single subpass with the default dependency.
	 * @param base The framebuffer's base pass, recorded in the pass info for pipeline lookups.
	 * @return The render pass, or `VK_NULL_HANDLE` when `vkCreateRenderPass` failed.
	 */
	VkRenderPass buildRenderPass(const VkFramebufferObject& target,
			const std::vector<std::uint32_t>& policy,
			const Kld::RenderPassDescriptor* descriptor, VkRenderPass base);
	void endActiveRenderPass();
	Kld::HalStatus applyClear(const Kld::OpClearColorAttachment& op);

	// Explicit swapchains (HAL 1.0).
	VkSwapchainObject* swapchain(Kld::HandleId id);
	Kld::HalStatus buildSwapchainObjects(VkSwapchainObject& object, VkSurfaceKHR surface,
					     VkExtent2D requestedExtent, VkFormat format,
					     Kld::PresentMode presentMode,
					     std::uint32_t requestedImageCount,
					     VkSwapchainKHR oldSwapchain);
	void destroySwapchainObject(VkSwapchainObject& object) noexcept;
	Kld::HandleId allocateBackendHandle();
	bool ownsActiveFramebuffer(VkSwapchainObject& object) const noexcept;
	Context& context_;
	Kld::HalCapabilities capabilities_;
	std::string message_;
	std::uint64_t executedCommands_ = 0;
	/**
	 * @brief VMA allocator serving every resource of this executor.
	 *
	 * Declared before the containers so it is destroyed *after* them: a `VmaAllocator`
	 * must outlive the allocations it handed out.
	 */
	MemoryAllocator memory_;

	/** @brief Frames the executor keeps in flight. */
	static constexpr std::size_t kFramesInFlight = 3;

	std::array<FrameSlot, kFramesInFlight> frames_ {};
	/** @brief Active ring size clamped from `ContextConfig::maxFramesInFlight`. */
	std::uint32_t activeFramesInFlight_ = static_cast<std::uint32_t>(kFramesInFlight);
	std::size_t currentSlot_ = 0;

	/** @brief Aliases of the current slot, so handler code needs no indirection. */
	VkCommandPool commandPool_ = VK_NULL_HANDLE;
	VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
	bool recording_ = false;
	/**
	 * @brief Granularity of staging ring slices.
	 *
	 * `optimalBufferCopyOffsetAlignment` keeps the copies fast, and rounding up to
	 * the non-coherent atom size keeps `vmaFlushAllocation` legal on memory types
	 * that need the range aligned.
	 */
	std::uint32_t stagingAlignment_ = 4;

	/** @brief Queues @p entry for destruction when this slot's fence signals. */
	void defer(DeferredDestroy entry) { frames_[currentSlot_].deferred.push_back(entry); }

	std::unordered_map<Kld::HandleId, VkBufferObject> buffers_;
	std::unordered_map<Kld::HandleId, VkTextureObject> textures_;
	std::unordered_map<Kld::HandleId, VkTextureObject> images_;
	std::unordered_map<Kld::HandleId, VkSamplerObject> samplers_;
	std::unordered_map<Kld::HandleId, VkFramebufferObject> framebuffers_;
	std::unordered_map<Kld::HandleId, VkSwapchainObject> swapchains_;
	/** @brief Next handle to hand out from the backend-reserved range. */
	Kld::HandleId nextBackendHandle_ = Kld::BackendHandleBase;
	std::unordered_map<Kld::HandleId, VkPipelineObject> pipelines_;
	std::unordered_map<Kld::HandleId, VkPipelineObject> computePipelines_;
	std::unordered_map<Kld::HandleId, std::uint64_t> fences_;
	std::unordered_map<Kld::HandleId, VkQueryPoolObject> queryPools_;
	std::unordered_map<Kld::HandleId, std::uint64_t> vertexArrays_;

	struct VertexBinding {
		Kld::HandleId buffer = 0;
		std::uint64_t offset = 0;
		std::uint32_t stride = 0;
		std::uint32_t divisor = 0;
		bool valid = false;
	};
	struct IndexBinding {
		Kld::HandleId buffer = 0;
		std::uint64_t offset = 0;
		VkIndexType type = VK_INDEX_TYPE_UINT16;
		bool valid = false;
	};
	struct BoundTexture {
		Kld::HandleId texture = 0;
		Kld::TextureBindingType type = Kld::TextureBindingType::Texture2D;
		bool valid = false;
	};
	struct BoundRange {
		Kld::HandleId buffer = 0;
		std::uint32_t offset = 0;
		std::uint32_t size = 0;
		Kld::StorageAccess access = Kld::StorageAccess::ReadOnly;
		bool valid = false;
	};
	struct BoundImage {
		Kld::HandleId image = 0;
		std::uint8_t mipLevel = 0;
		std::uint16_t layer = 0;
		Kld::StorageAccess access = Kld::StorageAccess::ReadOnly;
		bool valid = false;
		bool layered = false;
	};
	/** @brief Returns (and caches) a 2D view of one mip level and array slice. */
	VkImageView sliceView(VkTextureObject& object, std::uint8_t mipLevel, std::uint16_t layer);
	/** @brief A cached `2D_ARRAY` view of one mip with every layer, for layered storage binds. */
	VkImageView layeredMipView(VkTextureObject& object, std::uint8_t mipLevel);
	/** @brief A cached `3D` view of one mip, for a 3D storage image bound above mip 0. */
	VkImageView mipView3D(VkTextureObject& object, std::uint8_t mipLevel);
	std::vector<VertexBinding> vertexBindings_;
	IndexBinding indexBinding_;
	BoundTexture boundTextures_[64] {};
	Kld::HandleId boundSamplers_[64] {};
	BoundRange boundUniformBuffers_[32] {};
	BoundRange boundStorageBuffers_[32] {};
	BoundImage boundStorageImages_[32] {};
	Kld::HandleId boundPipelineId_ = 0;
	Kld::HandleId boundComputePipelineId_ = 0;
	bool computeBound_ = false;
	VkPipeline boundGraphicsVariant_ = VK_NULL_HANDLE;
	VkPipelineLayout boundGraphicsLayout_ = VK_NULL_HANDLE;
	std::array<VkDescriptorSet, 6> boundGraphicsSets_ {};
	VkPipelineLayout boundComputeLayout_ = VK_NULL_HANDLE;
	std::array<VkDescriptorSet, 6> boundComputeSets_ {};
	bool vertexBuffersDirty_ = true;
	Kld::HandleId boundFramebuffer_ = Kld::DefaultFramebuffer;
	VkPipelineState state_;
	VkViewport viewport_ {};
	VkRect2D scissor_ {};
	bool viewportSet_ = false;
	bool scissorSet_ = false;

	VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
	std::vector<VkImage> swapchainImages_;
	std::vector<VkImageView> swapchainViews_;
	std::vector<VkFramebuffer> swapchainFramebuffers_;
	VkRenderPass swapchainRenderPass_ = VK_NULL_HANDLE;
	VkFormat swapchainFormat_ = VK_FORMAT_UNDEFINED;
	VkExtent2D swapchainExtent_ {};
	VkFence acquireFence_ = VK_NULL_HANDLE;
	/**
	 * @brief Fence of the present marker; signals once the present queue advanced.
	 *
	 * Armed lazily, because it costs an empty submission. `presentMarkerStale_`
	 * records the case where another present was queued after the armed marker:
	 * that marker no longer proves anything about the newest present, so the drain
	 * reports "still pending" and a fresh marker is armed on the next attempt.
	 */
	VkFence presentMarkerFence_ = VK_NULL_HANDLE;
	/** @brief True while a present may still be unprocessed by the present queue. */
	bool presentPending_ = false;
	/** @brief True while a marker submission is waiting for its fence. */
	bool presentMarkerArmed_ = false;
	/** @brief True when a present was queued after the armed marker. */
	bool presentMarkerStale_ = false;
	/** @brief Swapchain handles whose last present has not finished yet. */
	std::vector<VkSwapchainKHR> retiredSwapchains_;
	std::uint32_t currentImageIndex_ = 0;
	bool imageAcquired_ = false;
	bool swapchainOutOfDate_ = false;
	bool frameActive_ = false;

	VkRenderPass activePass_ = VK_NULL_HANDLE;
	VkFramebuffer activeFramebuffer_ = VK_NULL_HANDLE;

	std::map<VkRenderPass, VkPassInfo> passInfos_;

	VkTextureObject dummyTexture_;
	VkBufferObject dummyBuffer_;
	VkSampler defaultSampler_ = VK_NULL_HANDLE;
	/** @brief Driver pipeline cache loaded from and saved to `PipelineCacheStore`. */
	VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;

	/** @brief Feature gates captured once at construction. */
	bool wideLines_ = false;
	bool depthClampEnabled_ = false;
	/** @brief True between `BeginStreamOutput` and the matching `EndStreamOutput`. */
	bool streamOutputActive_ = false;
	/** @brief Pool that receives the stream-out primitive count, or 0 when nobody asked. */
	Kld::HandleId streamOutputQueryPool_ = 0;
	/** @brief True when a per-draw shading rate is in force (dynamic state). */
	bool shadingRateActive_ = false;
	/** @brief Texel size of the active shading rate, in pixels. */
	VkExtent2D shadingRateExtent_ { 1, 1 };
	bool depthBiasClampEnabled_ = false;
	bool anisotropyEnabled_ = false;
	bool depthRangeUnrestricted_ = false;
	bool occlusionPrecise_ = false;
	float maxAnisotropy_ = 1.0f;

	/** @brief `VK_EXT_debug_utils` label entry points; null when unavailable. */
	PFN_vkCmdBeginDebugUtilsLabelEXT cmdBeginDebugUtilsLabel_ = nullptr;
	PFN_vkCmdEndDebugUtilsLabelEXT cmdEndDebugUtilsLabel_ = nullptr;
	PFN_vkCmdInsertDebugUtilsLabelEXT cmdInsertDebugUtilsLabel_ = nullptr;
	/** @brief True when all three label entry points were resolved. */
	bool debugLabels_ = false;
	/** @brief Open label regions, so an unbalanced End cannot underflow. */
	std::uint32_t debugLabelDepth_ = 0;
	/** @brief Active debug-label stack retained for diagnostics even without `VK_EXT_debug_utils`. */
	std::vector<std::string> debugBreadcrumbStack_;
	/** @brief Most recent debug marker text inserted in the command stream. */
	std::string lastMarker_;
	/** @brief Formatted diagnostic breadcrumb captured inside fail(). */
	std::string lastBreadcrumb_;
	/** @brief Most recently dispatched opcode for failure diagnostics. */
	Kld::Opcode lastOpcode_ = Kld::Opcode::CreateBufferObject;
	/** @brief Formats the active label stack, marker, and opcode into a breadcrumb string. */
	std::string formatBreadcrumb() const;
	/** @brief Active render-pass subpass plan (for set-5 input attachment resolution). */
	Kld::RenderPassPlan passPlan_;
	/** @brief Time-sliced staging upload queue (HAL 1.1). */
	Kld::TimeSlicedUploadQueue uploadQueue_;
	/** @brief Optional dedicated transfer-queue command resources (created when available). */
	VkCommandPool transferPool_ = VK_NULL_HANDLE;
	VkCommandBuffer transferCommandBuffer_ = VK_NULL_HANDLE;
	VkFence transferFence_ = VK_NULL_HANDLE;
	bool executingAsyncUpload_ = false;
	Kld::HalStatus executeStagedUpload(const Kld::StagedUploadRequest& request);
};

}
#endif // KALDIVKCOMMANDEXECUTOR_HPP
