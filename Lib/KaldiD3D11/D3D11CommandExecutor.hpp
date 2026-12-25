#ifndef KALDID3D11COMMANDEXECUTOR_HPP
#define KALDID3D11COMMANDEXECUTOR_HPP
/**
 * @file D3D11CommandExecutor.hpp
 * @brief Direct3D 11 implementation of `Kld::Device::processCommandQueue()`.
 *
 * The third complete Kaldi backend, and the one whose API is closest to the HAL: D3D11 is an
 * immediate-state API like OpenGL, so there is no command list to record, no descriptor set to
 * write and no barrier to translate. What it does have is *objects that must be rebuilt* - blend,
 * depth-stencil and rasterizer state are immutable COM objects, so every `OpSet*State` translates
 * into a descriptor struct that is cached and created on demand.
 *
 * @section kaldid3d11_executor_mapping Opcode mapping
 *
 * | Kaldi | D3D11 |
 * |---|---|
 * | `OpCreateBufferObject` | `CreateBuffer` with `BindFlags` from `Kld::BufferUsage` |
 * | `OpCreateTexture2D` | `CreateTexture2D` + SRV (and RTV/UAV when the flags ask) |
 * | `OpCreateImage2D` | `CreateTexture2D` + RTV/DSV, plus a SRV so a post pass can sample it |
 * | `OpCreatePipeline` | SPIR-V → HLSL → DXBC (`D3D::compileHlsl`) per stage + `CreateInputLayout` |
 * | `OpDraw*` | `IASetPrimitiveTopology` + `Draw`/`DrawIndexed` (+ `Instanced`) |
 * | `OpDrawPatches` | `D3D11_PRIMITIVE_TOPOLOGY_N_CONTROL_POINT_PATCHLIST` |
 * | `OpDispatchCompute` | `CSSetShader` + `Dispatch` |
 * | `OpBeginStreamOutput` | `SOSetTargets` + optional `D3D11_QUERY_SO_STATISTICS` |
 * | `OpBindTile` | `ID3D11DeviceContext2::UpdateTiles` when the device reports tiled resources |
 * | queries | `D3D11_QUERY_OCCLUSION`, `_TIMESTAMP`, `_TIMESTAMP_DISJOINT`, `_SO_STATISTICS`, `_EVENT` |
 *
 * @section kaldid3d11_executor_unsupported Deliberate gaps
 *
 * `UnsupportedBaseline`, never a silent no-op: mesh and amplification shaders (no D3D11 stage),
 * `ShadingRate` (no D3D11 equivalent), `rasterizerOrderedViews` (D3D11.3 has no ROV), sampler
 * feedback maps, `OpCreateTexture2D::tiled` on a device without tiled-resource support, logical
 * blend operations and `ForcedSampleCount` below feature level 11_1, conservative rasterisation
 * below 11_3, and constant-buffer offsets below 11_1.
 *
 * @note Compiled on Linux against DXVK Native's headers by the probe in
 * `docs/graphics/DIRECT3D_NATIVE.md`; `KaldiD3D11.pro` still gates it behind `win32` for shipping.
 */
#include "D3D11Context.hpp"
#include "D3D11Util.hpp"
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldHal.hpp>
#include <Kaldi/KldRenderPassPlan.hpp>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace D3D11 {

/** @brief One buffer plus the metadata later commands need. */
struct BufferObject {
	/** @brief The buffer, or null after retirement. */
	ID3D11Buffer* buffer = nullptr;
	/** @brief Size in bytes. */
	std::uint32_t size = 0;
	/** @brief `Kld::BufferUsage` bitmask the buffer was created with. */
	std::uint32_t policy = 0;
	/** @brief True for a `STAGING` copy used by readback. */
	bool staging = false;
};

/**
 * @brief One texture, image or attachment, with the views D3D11 needs separately.
 *
 * D3D11 splits what OpenGL calls "a texture" into a resource plus three kinds of view, so an
 * image that is both sampled and rendered keeps one resource and two views. `resource` is the
 * `ID3D11Resource` base pointer, which covers 1D, 2D, 3D and array flavours.
 */
struct TextureObject {
	/** @brief `ID3D11Texture1D`/`2D`/`3D`, as the base interface. */
	ID3D11Resource* resource = nullptr;
	/** @brief Shader-resource view, or null for a depth-only image. */
	ID3D11ShaderResourceView* srv = nullptr;
	/** @brief Render-target view, or null when the texture is not renderable. */
	ID3D11RenderTargetView* rtv = nullptr;
	/** @brief Depth/stencil view, or null when the texture has no depth aspect. */
	ID3D11DepthStencilView* dsv = nullptr;
	/** @brief Unordered-access view, or null when the image is not bound for writing. */
	ID3D11UnorderedAccessView* uav = nullptr;
	/** @brief DXGI format of the resource. */
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	/** @brief Euphemy format the object was created with. */
	Kld::TextureFormat euphemyFormat {};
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
	/** @brief True when the storage is block-compressed. */
	bool compressed = false;
	/** @brief True for a multisampled resource. */
	bool multisampled = false;
	/** @brief True for a cube map (six array slices). */
	bool cube = false;
	/** @brief True for a 3D texture. */
	bool threeDimensional = false;
	/** @brief True when the resource was created as a tiled (sparse) reservation. */
	bool tiled = false;
	/** @brief True when the resource was created by `CreateTexture2DArray`. */
	bool arrayTexture = false;
	/** @brief True when the object has `IMAGE_USAGE_STORAGE` (an array's UAVs are per layer). */
	bool storage = false;
	/** @brief Per-`(layered << 24 | mip << 16 | layer)` UAVs for an array texture. */
	std::vector<std::pair<std::uint32_t, ID3D11UnorderedAccessView*>> layerUavs;
};

/** @brief One sampler state. */
struct SamplerObject {
	/** @brief The immutable sampler state object. */
	ID3D11SamplerState* state = nullptr;
};

/** @brief One framebuffer: render-target views plus an optional depth/stencil view. */
struct FramebufferObject {
	/** @brief Render targets, indexed by `colorAttachmentIndex`. */
	std::vector<ID3D11RenderTargetView*> renderTargets;
	/** @brief Depth/stencil view, or null. */
	ID3D11DepthStencilView* depthStencil = nullptr;
	/** @brief Declared width in pixels. */
	std::uint16_t width = 0;
	/** @brief Declared height in pixels. */
	std::uint16_t height = 0;
};

/**
 * @brief One linked graphics or compute pipeline.
 *
 * The input layout is created here rather than per draw because D3D11 binds the layout together
 * with the vertex shader, and the layout is only valid for the shader it was built against.
 */
struct PipelineObject {
	/** @brief Vertex shader, or null. */
	ID3D11VertexShader* vertexShader = nullptr;
	/** @brief Pixel shader, or null. */
	ID3D11PixelShader* pixelShader = nullptr;
	/** @brief Geometry shader, or null. */
	ID3D11GeometryShader* geometryShader = nullptr;
	/** @brief Hull shader, or null. */
	ID3D11HullShader* hullShader = nullptr;
	/** @brief Domain shader, or null. */
	ID3D11DomainShader* domainShader = nullptr;
	/** @brief Compute shader, or null for a graphics pipeline. */
	ID3D11ComputeShader* computeShader = nullptr;
	/** @brief Input layout built from the pipeline's vertex descriptor, or null. */
	ID3D11InputLayout* inputLayout = nullptr;
	/** @brief Control points per patch when the pipeline tessellates, else zero. */
	std::uint32_t patchControlPoints = 0;
	/** @brief True when the pipeline declares a stream-output capture. */
	bool streamOutput = false;
	/** @brief Stride of each stream-out buffer, in bytes. */
	std::uint32_t streamOutputStride = 0;
	/** @brief True for a compute pipeline. */
	bool compute = false;
	/**
	 * @brief Fixed-function state the pipeline carries from creation (`OpCreatePipeline::state`).
	 *
	 * When set, `bindPipeline` applies it through the same three handlers the dynamic ops use, so
	 * one `OpBindPipeline` carries the material's state. False keeps the dynamic state.
	 */
	bool hasFixedState = false;
	Kld::GraphicsPipelineState fixedState {};
	/** @brief Optional debug name from the create command. */
	std::string name;
};

/** @brief A fence backed by a `D3D11_QUERY_EVENT`. */
struct FenceObject {
	/** @brief The event query, or null before the first signal. */
	ID3D11Query* query = nullptr;
	/** @brief Greatest value signalled so far. */
	std::uint64_t value = 0;
	/** @brief True once a signal was recorded. */
	bool signalled = false;
};

/** @brief A homogeneous query pool, plus the disjoint query timestamps need. */
struct QueryPoolObject {
	/** @brief Query objects, one per slot. */
	std::vector<ID3D11Query*> queries;
	/** @brief `D3D11_QUERY_TIMESTAMP_DISJOINT` for a timestamp pool, or null. */
	ID3D11Query* disjoint = nullptr;
	/** @brief Pool query type. */
	Kld::QueryType type = Kld::QueryType::Occlusion;
};

/**
 * @brief One explicit swapchain object over the context's swap chain.
 *
 * D3D11 has no swapchain object the caller can create, so - exactly like the GL backend - an
 * explicit swapchain is a validated view of the one the context owns: `AcquireSwapchainImage`
 * reports `DefaultFramebuffer` with image index 0.
 */
struct SwapchainObject {
	/** @brief Advisory width in pixels. */
	std::uint16_t width = 0;
	/** @brief Advisory height in pixels. */
	std::uint16_t height = 0;
	/** @brief Recorded pacing policy. */
	Kld::PresentMode presentMode = Kld::PresentMode::Fifo;
	/** @brief True between a successful acquire and the matching present. */
	bool acquired = false;
};

/**
 * @brief Immutable D3D11 state objects, created on demand and keyed by their descriptor.
 *
 * Blend, depth-stencil and rasterizer state are objects in D3D11, so the executor keeps one per
 * distinct descriptor. `std::map` over the descriptor struct gives the cache a stable order and
 * lets the descriptors be compared by value.
 */
struct DescriptorLess {
	/** @brief Orders two state descriptors by their bytes; they are trivially copyable. */
	template <typename T>
	bool operator()(const T& left, const T& right) const noexcept
	{
		return std::memcmp(&left, &right, sizeof(T)) < 0;
	}
};

struct StateCache {
	/** @brief Blend states keyed by descriptor. */
	std::map<D3D11_BLEND_DESC, ID3D11BlendState*, DescriptorLess> blend;
	/** @brief Depth/stencil states keyed by descriptor. */
	std::map<D3D11_DEPTH_STENCIL_DESC, ID3D11DepthStencilState*, DescriptorLess> depthStencil;
	/** @brief Rasterizer states keyed by descriptor. */
	std::map<D3D11_RASTERIZER_DESC, ID3D11RasterizerState*, DescriptorLess> rasterizer;
};

/**
 * @brief Executes Kaldi command queues on a Direct3D 11 immediate context.
 */
class CommandExecutor {
public:
	/**
	 * @brief Creates an executor over @p context.
	 * @param context Device, immediate context and swap chain; must outlive the executor.
	 * @param capabilities Snapshot used to validate limits and feature gates.
	 */
	CommandExecutor(Context& context, const Kld::HalCapabilities& capabilities);

	/** @brief Releases every COM object the executor owns. */
	~CommandExecutor();

	CommandExecutor(const CommandExecutor&) = delete;
	CommandExecutor& operator=(const CommandExecutor&) = delete;
	CommandExecutor(CommandExecutor&&) = delete;
	CommandExecutor& operator=(CommandExecutor&&) = delete;

	/**
	 * @brief Executes @p commands in order.
	 * @return `HalOk`, or the first failure; processing stops at that command.
	 */
	Kld::HalStatus process(std::span<const Kld::GfxOp> commands);

	/** @brief Releases every COM object owned by the executor. */
	void releaseAll() noexcept;

	/** @brief Number of commands executed since construction (diagnostics). */
	std::uint64_t executedCommands() const noexcept { return executedCommands_; }

	/** @brief The Direct3D feature level of the device the executor drives. */
	D3D_FEATURE_LEVEL featureLevel() const noexcept { return featureLevel_; }

private:
	// ── Resource handlers ────────────────────────────────────────────────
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

	// ── Pipeline, binding and draw handlers ──────────────────────────────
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

	// ── Transfer, barrier and query handlers ─────────────────────────────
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
	 * Direct3D 11 has no subpasses, so one is emulated by switching `OMSetRenderTargets` to the
	 * subpass's colour attachments; a subpass with `usesDepthStencil == false` gets a null depth
	 * view, which is the closest equivalent of leaving the depth attachment out.
	 */
	void applySubpassRenderTargets();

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

	Kld::HalStatus buildGraphicsPipeline(PipelineObject& object, const Kld::OpCreatePipeline& op);
	Kld::HalStatus buildComputePipeline(PipelineObject& object,
					    const Kld::OpCreateComputePipeline& op);
	void releasePipeline(PipelineObject& object) noexcept;
	void releaseTexture(TextureObject& object) noexcept;
	void applyRenderTargets();
	ID3D11BlendState* blendStateFor(const D3D11_BLEND_DESC& desc);
	ID3D11DepthStencilState* depthStencilStateFor(const D3D11_DEPTH_STENCIL_DESC& desc);
	ID3D11RasterizerState* rasterizerStateFor(const D3D11_RASTERIZER_DESC& desc);
	Kld::HalStatus drawPrimitives(std::uint32_t vertexCount, std::uint32_t vertexOffset,
				      std::uint32_t indexCount, std::uint32_t indexOffset,
				      std::uint32_t instances, std::uint32_t firstInstance, bool indexed,
				      D3D11_PRIMITIVE_TOPOLOGY topology);
	/** @brief Extent of the currently bound render target, for the viewport flip. */
	void renderTargetSize(std::uint32_t& width, std::uint32_t& height) const;
	Kld::HalStatus readbackTexture(const TextureObject& object, std::uint8_t mipLevel,
				       std::uint16_t layer, std::uint16_t x, std::uint16_t y,
				       std::uint16_t width, std::uint16_t height, void* destination,
				       std::uint32_t destinationSize, std::uint32_t* rowPitch);

	Context& context_;
	Kld::HalCapabilities capabilities_;
	std::string message_;
	D3D_FEATURE_LEVEL featureLevel_ = D3D_FEATURE_LEVEL_11_0;
	/** @brief `ID3D11DeviceContext1`, or null on a 11.0 device (constant-buffer offsets). */
	ID3D11DeviceContext1* context1_ = nullptr;
	/** @brief `ID3D11Device1`, or null on a 11.0 device (constant offsets, forced samples). */
	ID3D11Device1* device1_ = nullptr;
	/** @brief `ID3D11Device3`, or null on a pre-11.3 device (conservative rasterisation). */
	ID3D11Device3* device3_ = nullptr;
	bool tiledResourcesSupported_ = false;
	std::uint64_t executedCommands_ = 0;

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
	StateCache states_;

	struct VertexBindingState {
		Kld::HandleId buffer = 0;
		std::uint32_t offset = 0;
		std::uint32_t stride = 0;
		std::uint32_t divisor = 0;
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
	ID3D11Buffer* streamOutputBuffer_ = nullptr;
	std::uint32_t streamOutputOffset_ = 0;
	bool streamOutputActive_ = false;
	Kld::HandleId streamOutputQueryPool_ = 0;
	bool timestampDisjointOpen_ = false;
	Kld::HandleId timestampDisjointPool_ = 0;

	/** @brief Rasterizer descriptor the last `OpSetRasterizerState` produced. */
	D3D11_RASTERIZER_DESC rasterizerDesc_ {};
	/** @brief True once a scissor rectangle was set (D3D11 has no separate enable op). */
	bool scissorEnabled_ = false;
	/** @brief Current viewport, kept for diagnostics and for the scissor flip. */
	D3D11_VIEWPORT viewport_ {};

	bool frameActive_ = false;
	std::uint64_t frameIndex_ = 0;
};

}

#endif // KALDID3D11COMMANDEXECUTOR_HPP
