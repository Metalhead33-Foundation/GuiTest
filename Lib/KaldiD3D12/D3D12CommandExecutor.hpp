#ifndef KALDID3D12COMMANDEXECUTOR_HPP
#define KALDID3D12COMMANDEXECUTOR_HPP
/**
 * @file D3D12CommandExecutor.hpp
 * @brief Direct3D 12 implementation of `Kld::Device::processCommandQueue()`.
 *
 * Direct3D 12 is the most explicit of the four backends, so this executor does the work the
 * others get for free:
 *
 * | Concern | D3D11 | D3D12 |
 * |---|---|---|
 * | Binding | bind the object directly | write a descriptor into a heap range and set a root table |
 * | State | one cached state object per descriptor | one **PSO** per (state, attachment formats) pair |
 * | Sync | the driver infers it | an explicit `ResourceBarrier` before every use change |
 * | Upload | `UpdateSubresource` | stage into a persistently mapped upload ring, then copy |
 *
 * @section kaldid3d12_executor_binding Binding model
 *
 * Kaldi numbers each binding kind independently (`OpBindTexture` slot 3 is texture unit 3, and
 * `OpBindSampler` slot 3 is also unit 3), which maps onto four root tables whose ranges live in
 * one shader-visible heap per frame slot:
 *
 * | Table | Range | Registers | Space |
 * |---|---|---|---|
 * | 0 | SRV | `t0..t255` | 0 |
 * | 1 | Sampler | `s0..s31` | 1 |
 * | 2 | CBV | `b0..b63` | 2 |
 * | 3 | UAV | `u0..u63` | 3 |
 *
 * The spaces are not arbitrary: Vulkan's descriptor *sets* become HLSL register spaces, and the
 * Vulkan executor binds sampled images to set 0, samplers to set 1, uniform buffers to set 2 and
 * storage resources to set 3. Using the same numbers here means one SPIR-V module binds the same
 * way on both backends.
 *
 * A bind *materialises* the descriptor at bind time from the description stored on the resource
 * (format, first element, size), so no persistent per-resource heap range has to be managed or
 * freed, and a frame's descriptors are recycled with its slot. Exhausting a ring reports
 * `AllocationFailed` naming the range - never a silently wrong binding.
 *
 * @section kaldid3d12_executor_sync Synchronisation
 *
 * One frame slot is open at a time (`BeginFrame` .. `Present`); `Present` closes the list,
 * executes it and signals that slot's fence. Commands that need host results (`ReadBuffer`,
 * `ReadImage2D`, `ReadQueryResults`, `WaitFence`) flush and wait first, which is the only place
 * this executor blocks.
 *
 * @section kaldid3d12_executor_unsupported Deliberate gaps
 *
 * `UnsupportedBaseline`, never a silent no-op: mesh shaders below feature level 12_2, sampler
 * feedback maps, tiled (sparse) resources, `ShadingRate` without `D3D12_FEATURE_D3D12_OPTIONS6`,
 * and rasterizer-ordered views without `D3D12_FEATURE_D3D12_OPTIONS3`.
 *
 * @note Compiled on Linux against `extern/directx-headers` plus DXVK's `native/windows` shims, and
 * exercised headless through vkd3d-proton (`docs/graphics/DIRECT3D_NATIVE.md`).
 */
#include "D3D12Context.hpp"
#include "D3D12Util.hpp"
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldHal.hpp>
#include <Kaldi/KldRenderPassPlan.hpp>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace D3D12 {

/** @brief Descriptors per kind in one frame slot's shader-visible heap. */
struct DescriptorRingSizes {
	static constexpr std::uint32_t sampledTextures = 256;
	static constexpr std::uint32_t samplers = 32;
	static constexpr std::uint32_t uniformBuffers = 64;
	static constexpr std::uint32_t storageImages = 64;
	static constexpr std::uint32_t total =
		sampledTextures + samplers + uniformBuffers + storageImages;
};

/** @brief One buffer (or upload allocation) plus its tracked state. */
struct BufferObject {
	/** @brief The committed resource. */
	ID3D12Resource* resource = nullptr;
	/** @brief Size in bytes. */
	std::uint32_t size = 0;
	/** @brief `Kld::BufferUsage` bitmask the buffer was created with. */
	std::uint32_t policy = 0;
	/** @brief Current resource state, for barrier emission. */
	D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
};

/** @brief One texture, image or attachment. */
struct TextureObject {
	/** @brief The committed resource. */
	ID3D12Resource* resource = nullptr;
	/** @brief DXGI format of the resource. */
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	/** @brief Euphemy format the object was created with. */
	Kld::TextureFormat euphemyFormat {};
	/** @brief Resource dimension, for copy and view descriptions. */
	D3D12_RESOURCE_DIMENSION dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	/** @brief Mip-0 width in texels. */
	std::uint32_t width = 0;
	/** @brief Mip-0 height in texels. */
	std::uint32_t height = 1;
	/** @brief Mip-0 depth for 3D textures, or 1. */
	std::uint32_t depth = 1;
	/** @brief Array layer or cube face count. */
	std::uint32_t layers = 1;
	/** @brief Number of mip levels. */
	std::uint32_t levels = 1;
	/** @brief Sample count (`1` for an ordinary texture). */
	std::uint32_t samples = 1;
	/** @brief True when the storage is block-compressed. */
	bool compressed = false;
	/** @brief True for a cube map. */
	bool cube = false;
	/** @brief True for a 3D texture. */
	bool threeDimensional = false;
	/** @brief True when the object can be sampled. */
	bool sampleable = true;
	/** @brief True when the object is a render target. */
	bool renderable = false;
	/** @brief True when the object is a depth/stencil target. */
	bool depthTarget = false;
	/** @brief True when the object can be a storage image. */
	bool storage = false;
	/** @brief True when the object was created by `CreateTexture2DArray`. */
	bool arrayTexture = false;
	/** @brief True when the texture was created with `ALLOW_UNORDERED_ACCESS`. */
	bool unorderedAccess = false;
	/** @brief Tiled (sparse) texture flag. */
	bool tiled = false;
	/** @brief Per-mapped-tile heaps kept alive for a tiled texture. */
	std::map<std::uint64_t, ID3D12Heap*> tileHeaps;
	/** @brief Current resource state, for barrier emission. */
	D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
};

/** @brief One sampler: the description is enough, because a D3D12 sampler is a heap descriptor. */
struct SamplerObject {
	/** @brief Description materialised into the ring at bind time. */
	D3D12_SAMPLER_DESC desc {};
};

/** @brief One framebuffer: the images plus their declared extent. */
struct FramebufferObject {
	/** @brief Images attached as colour targets, indexed by `colorAttachmentIndex`. */
	std::vector<Kld::HandleId> colorImages;
	/** @brief Depth/stencil image, or `DefaultFramebuffer` for none. */
	Kld::HandleId depthImage = Kld::DefaultFramebuffer;
	/** @brief Declared width in pixels. */
	std::uint16_t width = 0;
	/** @brief Declared height in pixels. */
	std::uint16_t height = 0;
	/** @brief RTV handle per colour attachment, allocated from the persistent heap. */
	std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> colorViews;
	/** @brief DSV handle for the depth/stencil attachment, or a zeroed handle. */
	D3D12_CPU_DESCRIPTOR_HANDLE depthView {};
	/** @brief Colour formats per attachment, for the PSO key. */
	std::vector<DXGI_FORMAT> colorFormats;
	/** @brief Depth/stencil format, or `DXGI_FORMAT_UNKNOWN`. */
	DXGI_FORMAT depthFormat = DXGI_FORMAT_UNKNOWN;
	/** @brief Attachment sample count. */
	std::uint32_t samples = 1;
};

/**
 * @brief Everything a PSO depends on besides the shaders.
 *
 * Blend, depth-stencil and rasterizer state are baked into a D3D12 pipeline state object, and so
 * are the attachment formats, so the cache key is the whole tuple. `std::memcmp` is a valid
 * ordering here because every member is a trivially copyable scalar or a struct of them.
 */
struct PipelineKey {
	/** @brief Colour attachment formats, `DXGI_FORMAT_UNKNOWN` padding the rest. */
	std::array<DXGI_FORMAT, 8> colorFormats {};
	/** @brief Depth/stencil format, or `DXGI_FORMAT_UNKNOWN`. */
	DXGI_FORMAT depthFormat = DXGI_FORMAT_UNKNOWN;
	/** @brief Sample count of the attachments. */
	std::uint32_t samples = 1;
	/** @brief Patch control points, or zero for a non-patch topology. */
	std::uint32_t patchControlPoints = 0;
	/** @brief True when the draw is a line list. */
	std::uint32_t lines = 0;
	/** @brief Blend state. */
	D3D12_BLEND_DESC blend {};
	/** @brief Rasterizer state. */
	D3D12_RASTERIZER_DESC rasterizer {};
	/** @brief Depth/stencil state. */
	D3D12_DEPTH_STENCIL_DESC depthStencil {};
};

/** @brief Ordering for the PSO cache. */
struct PipelineKeyLess {
	bool operator()(const PipelineKey& left, const PipelineKey& right) const noexcept
	{
		return std::memcmp(&left, &right, sizeof(PipelineKey)) < 0;
	}
};

/**
 * @brief One captured varying, with the semantic name owned by the pipeline.
 *
 * `D3D12_SO_DECLARATION_ENTRY` points at the name, so the pipeline has to keep it alive for as long
 * as any PSO built from it exists.
 */
struct StreamOutputEntry {
	/** @brief Semantic name of the captured shader output. */
	std::string semantic;
	/** @brief Index of the semantic when the name repeats. */
	std::uint32_t semanticIndex = 0;
	/** @brief First component captured. */
	std::uint32_t startComponent = 0;
	/** @brief Components captured. */
	std::uint32_t componentCount = 0;
};

/** @brief One graphics or compute pipeline, with the PSOs created from it. */
struct PipelineObject {
	/** @brief Shader bytecode per stage, in `Kld::ShaderStage` order. */
	std::array<std::vector<std::uint8_t>, 8> stages;
	/** @brief True when the corresponding stage exists. */
	std::array<bool, 8> hasStage {};
	/** @brief Input layout; owns the semantic names the element array points at. */
	InputLayout inputLayout;
	/** @brief Control points per patch, or zero. */
	std::uint32_t patchControlPoints = 0;
	/** @brief Captured varyings; empty when the pipeline captures nothing. */
	std::vector<StreamOutputEntry> streamOutputVaryings;
	/** @brief Stride of each stream-out buffer, in bytes. */
	std::uint32_t streamOutputStride = 0;
	/** @brief True for a compute pipeline. */
	bool compute = false;
	/** @brief True for a mesh-shader pipeline (PSO stream, `OpDispatchMesh`). */
	bool mesh = false;
	/**
	 * @brief Fixed-function state the pipeline carries from creation (`OpCreatePipeline::state`).
	 *
	 * When set, `bindPipeline` applies it through the same three handlers the dynamic ops use, so
	 * the PSO is specialised for the material's state. False keeps the dynamic state.
	 */
	bool hasFixedState = false;
	Kld::GraphicsPipelineState fixedState {};
	/** @brief Graphics PSOs, keyed by attachment formats and state. */
	std::map<PipelineKey, ID3D12PipelineState*, PipelineKeyLess> variants;
	/** @brief Compute PSO, or null. */
	ID3D12PipelineState* computeState = nullptr;
	/** @brief Optional debug name. */
	std::string name;
};

/** @brief A fence plus the value the caller expects. */
struct FenceObject {
	/** @brief The timeline fence. */
	ID3D12Fence* fence = nullptr;
	/** @brief Greatest value signalled so far. */
	std::uint64_t value = 0;
	/** @brief True once a signal was recorded. */
	bool signalled = false;
};

/** @brief A query pool backed by one `ID3D12QueryHeap`. */
struct QueryPoolObject {
	/** @brief The heap. */
	ID3D12QueryHeap* heap = nullptr;
	/** @brief The readback buffer holding the resolved values. */
	ID3D12Resource* readback = nullptr;
	/** @brief The pool's type. */
	Kld::QueryType type = Kld::QueryType::Occlusion;
	/** @brief Slot count. */
	std::uint32_t count = 0;
};

/** @brief One explicit swapchain over the context's swap chain (a validated view, as in GL). */
struct SwapchainObject {
	std::uint16_t width = 0;
	std::uint16_t height = 0;
	Kld::PresentMode presentMode = Kld::PresentMode::Fifo;
	bool acquired = false;
};

/**
 * @brief Per-frame-list recording state.
 *
 * One slot is open at a time: `BeginFrame` opens it, `Present` closes and executes it, and the
 * slot is reused only after its fence signalled.
 */
struct FrameSlot {
	/** @brief Command allocator for this slot. */
	ID3D12CommandAllocator* allocator = nullptr;
	/** @brief The graphics/compute command list. */
	ID3D12GraphicsCommandList* list = nullptr;
	/** @brief Fence value the slot signals when its work completes. */
	std::uint64_t fenceValue = 0;
	/** @brief Bumped descriptor indices per kind (SRV, sampler, CBV, UAV). */
	std::array<std::uint32_t, 4> used {};
	/** @brief Bytes used in the upload ring. */
	std::uint64_t uploaded = 0;
	/** @brief Dedicated upload buffers allocated when a frame exceeds its ring slice. */
	std::vector<ID3D12Resource*> overflowUploads;
};

/**
 * @brief Executes Kaldi command queues on a Direct3D 12 device.
 */
class CommandExecutor {
public:
	/**
	 * @brief Creates an executor over @p context.
	 * @param context Device and queue; must outlive the executor.
	 * @param capabilities Snapshot used to validate limits and feature gates.
	 * @throws std::runtime_error When a per-frame object cannot be created.
	 */
	CommandExecutor(Context& context, const Kld::HalCapabilities& capabilities);

	/** @brief Waits for the GPU and releases everything. */
	~CommandExecutor();

	CommandExecutor(const CommandExecutor&) = delete;
	CommandExecutor& operator=(const CommandExecutor&) = delete;

	/**
	 * @brief Executes @p commands in order.
	 * @return `HalOk`, or the first failure; processing stops at that command.
	 */
	Kld::HalStatus process(std::span<const Kld::GfxOp> commands);

	/** @brief Waits for the GPU and releases every object owned by the executor. */
	void releaseAll() noexcept;

	/** @brief Number of commands executed since construction (diagnostics). */
	std::uint64_t executedCommands() const noexcept { return executedCommands_; }

	/** @brief The device's highest feature level. */
	D3D_FEATURE_LEVEL featureLevel() const noexcept { return featureLevel_; }

private:
	// Resource handlers.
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
	Kld::HalStatus bindTile(const Kld::OpBindTile&);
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

	// Pipeline, binding and draw handlers.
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
	Kld::HalStatus dispatchMesh(const Kld::OpDispatchMesh&);
	Kld::HalStatus beginStreamOutput(const Kld::OpBeginStreamOutput&);
	Kld::HalStatus endStreamOutput(const Kld::OpEndStreamOutput&);
	Kld::HalStatus setViewport(const Kld::OpSetViewport&);
	Kld::HalStatus setScissor(const Kld::OpSetScissor&);
	Kld::HalStatus setBlendState(const Kld::OpSetBlendState&);
	Kld::HalStatus setDepthStencilState(const Kld::OpSetDepthStencilState&);
	Kld::HalStatus setRasterizerState(const Kld::OpSetRasterizerState&);

	// Transfer, barrier and query handlers.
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
	/**
	 * @brief Binds the active subpass's colour targets (and depth, when it uses it).
	 *
	 * Direct3D 12 has no subpasses in the shape this backend records, so one is emulated by
	 * switching `OMSetRenderTargets` to the subpass's colour attachments; a subpass with
	 * `usesDepthStencil == false` gets a null depth handle.
	 */
	Kld::HalStatus applySubpassRenderTargets();

	// ── Helpers ──────────────────────────────────────────────────────────
	Kld::HalStatus fail(Kld::HalStatusCode code, std::string message);
	Kld::HalStatus failInvalidHandle(std::string_view kind, Kld::HandleId id);
	Kld::HalStatus failUnsupported(std::string message);
	bool isHandleInUse(Kld::HandleId id) const;

	BufferObject* buffer(Kld::HandleId id);
	TextureObject* texture(Kld::HandleId id);
	TextureObject* image(Kld::HandleId id);
	SamplerObject* sampler(Kld::HandleId id);
	FramebufferObject* framebuffer(Kld::HandleId id);
	PipelineObject* pipeline(Kld::HandleId id);
	PipelineObject* computePipeline(Kld::HandleId id);
	FenceObject* fence(Kld::HandleId id);
	QueryPoolObject* queryPool(Kld::HandleId id);

	// Recording and synchronisation.
	Kld::HalStatus ensureRecording();
	Kld::HalStatus submitCurrent(bool waitForCompletion);
	Kld::HalStatus waitForSlot(FrameSlot& slot);
	FrameSlot& slot() noexcept { return frames_[frameSlot_]; }
	Kld::HalStatus transitionTexture(TextureObject& object, D3D12_RESOURCE_STATES state);
	Kld::HalStatus transitionBuffer(BufferObject& object, D3D12_RESOURCE_STATES state);
	/** @brief Copies @p size bytes into the current slot's upload slice (or an overflow buffer). */
	Kld::HalStatus stageUpload(const void* data, std::uint64_t size,
				   ID3D12Resource*& outResource, std::uint64_t& outOffset);

	// Descriptors.
	/** @brief Allocates @p count descriptors of @p kind from the current slot's ring. */
	D3D12_CPU_DESCRIPTOR_HANDLE allocateDescriptor(std::uint32_t kind, std::uint32_t count,
						       D3D12_GPU_DESCRIPTOR_HANDLE& gpu, const char* what);
	/** @brief Base of a kind's range inside a slot's heap. */
	D3D12_CPU_DESCRIPTOR_HANDLE rangeStart(std::uint32_t frameSlot, std::uint32_t kind) const;
	D3D12_GPU_DESCRIPTOR_HANDLE rangeStartGpu(std::uint32_t frameSlot, std::uint32_t kind) const;

	// Pipelines and draws.
	Kld::HalStatus buildGraphicsPipeline(PipelineObject& object, const Kld::OpCreatePipeline& op);
	Kld::HalStatus buildComputePipeline(PipelineObject& object,
					    const Kld::OpCreateComputePipeline& op);
	void releasePipeline(PipelineObject& object) noexcept;
	void releasePipelineNow(PipelineObject& object) noexcept;
	void releaseTexture(TextureObject& object) noexcept;
	/** @brief Defers a COM pointer until every in-flight frame fence has completed. */
	template <typename T>
	void retire(T*& object) noexcept
	{
		if (object != nullptr) {
			retired_.push_back(static_cast<IUnknown*>(object));
			object = nullptr;
		}
	}
	/** @brief Releases retired COM objects once all submitted frame fences completed. */
	void drainRetired() noexcept;
	/** @brief Releases every retired COM object after a full queue drain. */
	void releaseRetiredAll() noexcept;
	Kld::HalStatus prepareDraw(PipelineObject*& object, bool lines, std::uint32_t patchControlPoints);
	/** @brief Creates (and caches) the PSO for one attachment/state tuple. */
	Kld::HalStatus buildPso(PipelineObject& object, const PipelineKey& key, ID3D12PipelineState*& pso);
	/** @brief Creates a mesh/amplification PSO through the pipeline-state stream. */
	Kld::HalStatus buildMeshPso(PipelineObject& object, const PipelineKey& key,
				    ID3D12PipelineState*& pso);
	/** @brief Lazily builds the internal compute PSO used by `GenerateTextureMipmaps`. */
	Kld::HalStatus ensureMipPipeline();
	/**
	 * @brief Re-applies the bound render targets to the current command list.
	 *
	 * A command list's state does not survive `Reset`, and this executor closes its list whenever
	 * something needs host results, so the render targets have to be established again on the next
	 * recording - otherwise the following draws rasterise into nothing.
	 */
	Kld::HalStatus applyRenderTargets();
	/** @brief Writes a descriptor into the current slot's fixed (kind, slot) location. */
	D3D12_CPU_DESCRIPTOR_HANDLE descriptorAt(std::uint32_t kind, std::uint32_t slotIndex,
					 const char* what);
	Kld::HalStatus drawPrimitives(std::uint32_t vertexCount, std::uint32_t vertexOffset,
				      std::uint32_t indexCount, std::uint32_t indexOffset,
				      std::uint32_t instances, std::uint32_t firstInstance, bool indexed,
				      bool lines, std::uint32_t patchControlPoints);
	/** @brief Stages @p pixels into the upload ring and copies them into one subresource. */
	Kld::HalStatus uploadTextureRegion(TextureObject& texture, const void* pixels,
					   std::uint8_t mipLevel, std::uint16_t layer,
					   std::uint16_t x, std::uint16_t y, std::uint16_t width,
					   std::uint16_t height, std::uint32_t bytesPerRow);
	/** @brief The attachment formats of the bound render target, for the PSO key. */
	void currentAttachmentFormats(PipelineKey& key);
	Kld::HalStatus readbackTexture(const TextureObject& object, std::uint8_t mipLevel,
				       std::uint16_t layer, std::uint16_t x, std::uint16_t y,
				       std::uint16_t width, std::uint16_t height, void* destination,
				       std::uint32_t destinationSize, std::uint32_t* rowPitch);

	Context& context_;
	Kld::HalCapabilities capabilities_;
	std::string message_;
	D3D_FEATURE_LEVEL featureLevel_ = D3D_FEATURE_LEVEL_11_0;
	std::uint64_t executedCommands_ = 0;

	/** @brief Probed Direct3D 12 feature tiers used to gate optional commands. */
	std::uint32_t tiledResourcesTier_ = 0;
	std::uint32_t meshShaderTier_ = 0;
	std::uint32_t variableShadingRateTier_ = 0;
	bool additionalShadingRates_ = false;
	/** @brief Current per-draw variable shading rate, encoded as `D3D12_SHADING_RATE`. */
	std::uint32_t shadingRate_ = 0;
	/** @brief Internal compute PSO for mip generation, or null until first use. */
	ID3D12PipelineState* mipPipeline_ = nullptr;

	ID3D12RootSignature* rootSignature_ = nullptr;
	/** @brief One shader-visible CBV/SRV/UAV heap per frame slot. */
	std::array<ID3D12DescriptorHeap*, 3> heaps_ {};
	/** @brief One shader-visible sampler heap per frame slot (D3D12 keeps them separate). */
	std::array<ID3D12DescriptorHeap*, 3> samplerHeaps_ {};
	/** @brief `[0]` = CBV/SRV/UAV descriptor size, `[1]` = sampler descriptor size. */
	UINT descriptorSizes_[2] = { 0, 0 };
	/** @brief Non-shader-visible heap holding the framebuffers' RTVs. */
	ID3D12DescriptorHeap* renderTargetHeap_ = nullptr;
	/** @brief Non-shader-visible heap holding the framebuffers' DSVs. */
	ID3D12DescriptorHeap* depthStencilHeap_ = nullptr;
	UINT renderTargetSize_ = 0;
	UINT depthStencilSize_ = 0;
	std::uint32_t renderTargetsUsed_ = 0;
	std::uint32_t depthStencilsUsed_ = 0;
	static constexpr std::uint32_t renderTargetCapacity = 256;
	static constexpr std::uint32_t depthStencilCapacity = 64;
	std::array<ID3D12Fence*, 3> frameFences_ {};
	ID3D12Fence* timeline_ = nullptr;
	std::uint64_t timelineValue_ = 0;
	std::array<FrameSlot, 3> frames_ {};
	std::uint32_t frameSlot_ = 0;
	bool recording_ = false;
	bool frameOpen_ = false;

	/** @brief Upload ring, persistently mapped (one slice of @ref uploadRingSize per frame slot). */
	ID3D12Resource* uploadBuffer_ = nullptr;
	std::uint8_t* uploadMapped_ = nullptr;
	static constexpr std::uint64_t uploadRingSize = 8ull * 1024ull * 1024ull;

	std::unordered_map<Kld::HandleId, BufferObject> buffers_;
	std::unordered_map<Kld::HandleId, TextureObject> textures_;
	std::unordered_map<Kld::HandleId, TextureObject> images_;
	std::unordered_map<Kld::HandleId, SamplerObject> samplers_;
	std::unordered_map<Kld::HandleId, FramebufferObject> framebuffers_;
	std::unordered_map<Kld::HandleId, PipelineObject> pipelines_;
	std::unordered_map<Kld::HandleId, PipelineObject> computePipelines_;
	std::unordered_map<Kld::HandleId, FenceObject> fences_;
	std::unordered_map<Kld::HandleId, QueryPoolObject> queryPools_;
	std::unordered_map<Kld::HandleId, SwapchainObject> swapchains_;
	/** @brief Destroyed COM objects waiting for the frame fences that may reference them. */
	std::vector<IUnknown*> retired_;

	struct VertexBindingState {
		Kld::HandleId buffer = 0;
		std::uint32_t offset = 0;
		std::uint32_t stride = 0;
		bool valid = false;
	};
	struct IndexBindingState {
		Kld::HandleId buffer = 0;
		std::uint32_t offset = 0;
		Kld::IndexType type = Kld::IndexType::Uint16;
		bool valid = false;
	};

	Kld::HandleId boundPipeline_ = 0;
	Kld::HandleId boundFramebuffer_ = Kld::DefaultFramebuffer;
	/** @brief The open pass's subpass list; empty for the implicit single subpass. */
	Kld::RenderPassPlan passPlan_;
	std::vector<VertexBindingState> vertexBindings_;
	IndexBindingState indexBinding_;
	D3D12_VIEWPORT viewport_ {};
	D3D12_RECT scissor_ { 0, 0, 0, 0 };
	PipelineKey drawState_ {};
	/** @brief Last descriptor-table GPU handle set per table, to skip redundant sets. */
	std::array<D3D12_GPU_DESCRIPTOR_HANDLE, 4> tableHandles_ {};
	/** @brief True when the device reports rasterizer-ordered-view support. */
	bool rasterizerOrderedViews_ = false;
	/** @brief Tracked state of the context's back buffer (windowed path only). */
	D3D12_RESOURCE_STATES backBufferState_ = D3D12_RESOURCE_STATE_COMMON;
	bool streamOutputActive_ = false;
	/** @brief Pool that receives the stream-out primitive count, or 0 when nobody asked. */
	Kld::HandleId streamOutputQueryPool_ = 0;
	std::uint64_t frameIndex_ = 0;
};

}

#endif // KALDID3D12COMMANDEXECUTOR_HPP
