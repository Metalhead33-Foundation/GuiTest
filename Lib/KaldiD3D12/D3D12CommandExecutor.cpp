/**
 * @file D3D12CommandExecutor.cpp
 * @brief Core of the D3D12 executor: lifetime, recording, dispatch, state, frames, queries.
 *
 * Resource handlers live in `D3D12ExecutorResources.cpp` and pipeline/draw handlers in
 * `D3D12ExecutorPipelines.cpp`; the dispatch itself lives here because the computed-goto
 * structure needs every handler label in one function.
 */
#include "D3D12AbiShim.hpp"
#include "D3D12CommandExecutor.hpp"
#include "D3D12Modern.hpp"
#include <D3DShaderCompiler.hpp>
#include <Kaldi/KldDispatch.hpp>
#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

#ifndef D3D_FEATURE_LEVEL_12_2
/** @brief DirectX 12 Ultimate's level, which the vendored header set omits. */
#define D3D_FEATURE_LEVEL_12_2 static_cast<D3D_FEATURE_LEVEL>(0xc200)
#endif

namespace D3D12 {

namespace {

/** @brief Maps a handler call onto one dispatch arm, aborting on failure. */
#define KALDI_D3D12_HANDLER_PAYLOAD(Name, payload, handler) \
	KLD_DISPATCH_ON(Name) \
	{ \
		kldStatus = handler(kldIp->opt.payload); \
		if (kldStatus.ok()) { \
			++executedCommands_; \
			KLD_DISPATCH_NEXT(); \
		} else { \
			KLD_DISPATCH_ABORT(); \
		} \
	}
#define KALDI_D3D12_HANDLER(Name, handler) KALDI_D3D12_HANDLER_PAYLOAD(Name, op##Name, handler)

/** @brief Releases a COM pointer and nulls it. */
template <typename T>
void release(T*& object) noexcept
{
	if (object != nullptr) {
		object->Release();
		object = nullptr;
	}
}

/** @brief Heap properties for a heap type. */
D3D12_HEAP_PROPERTIES heapProperties(D3D12_HEAP_TYPE type) noexcept
{
	D3D12_HEAP_PROPERTIES props {};
	props.Type = type;
	props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
	props.CreationNodeMask = 1;
	props.VisibleNodeMask = 1;
	return props;
}

/** @brief Maps a HAL resource state onto the Direct3D 12 state it tracks. */
D3D12_RESOURCE_STATES d3d12ResourceState(Kld::ResourceState state) noexcept
{
	switch (state) {
		case Kld::ResourceState::Undefined: return D3D12_RESOURCE_STATE_COMMON;
		case Kld::ResourceState::CopySource: return D3D12_RESOURCE_STATE_COPY_SOURCE;
		case Kld::ResourceState::CopyDestination: return D3D12_RESOURCE_STATE_COPY_DEST;
		case Kld::ResourceState::VertexBuffer:
		case Kld::ResourceState::UniformBuffer:
			return D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
		case Kld::ResourceState::IndexBuffer: return D3D12_RESOURCE_STATE_INDEX_BUFFER;
		case Kld::ResourceState::ShaderRead:
			return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
				| D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
		case Kld::ResourceState::ShaderWrite:
		case Kld::ResourceState::ShaderReadWrite:
			return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
		case Kld::ResourceState::ColorAttachment: return D3D12_RESOURCE_STATE_RENDER_TARGET;
		case Kld::ResourceState::DepthStencilAttachment: return D3D12_RESOURCE_STATE_DEPTH_WRITE;
		case Kld::ResourceState::Present: return D3D12_RESOURCE_STATE_PRESENT;
	}
	return D3D12_RESOURCE_STATE_COMMON;
}

/** @brief Buffer description for @p size bytes. */
D3D12_RESOURCE_DESC bufferDescription(std::uint64_t size) noexcept
{
	D3D12_RESOURCE_DESC desc {};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = size;
	desc.Height = 1;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.Format = DXGI_FORMAT_UNKNOWN;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	return desc;
}

} // namespace

CommandExecutor::CommandExecutor(Context& context, const Kld::HalCapabilities& capabilities)
	: context_(context)
	, capabilities_(capabilities)
{
	ID3D12Device* device = context_.device();
	if (device == nullptr) {
		throw std::runtime_error("D3D12CommandExecutor: the context has no device");
	}
	// `ID3D12Device` has no `GetFeatureLevel`; the level is reported through a feature query.
	{
		D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1,
					   D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1,
					   D3D_FEATURE_LEVEL_11_0 };
		D3D12_FEATURE_DATA_FEATURE_LEVELS query {};
		query.NumFeatureLevels = 5;
		query.pFeatureLevelsRequested = levels;
		if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &query,
							 sizeof(query)))) {
			featureLevel_ = query.MaxSupportedFeatureLevel;
		}
	}

	const auto createOrThrow = [](HRESULT result, const char* what) {
		if (FAILED(result)) {
			throw std::runtime_error(std::string("D3D12CommandExecutor: ") + what + " failed");
		}
	};

	// Per-frame command objects, plus the fence each slot signals.
	for (FrameSlot& frame : frames_) {
		createOrThrow(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
							     IID_PPV_ARGS(&frame.allocator)),
			      "CreateCommandAllocator");
		createOrThrow(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
							frame.allocator, nullptr,
							IID_PPV_ARGS(&frame.list)),
			      "CreateCommandList");
		// A command list starts open; it is closed until something is recorded.
		frame.list->Close();
	}
	for (ID3D12Fence*& frameFence : frameFences_) {
		createOrThrow(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&frameFence)),
			      "CreateFence");
	}
	createOrThrow(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&timeline_)),
		      "CreateFence(timeline)");

	// Descriptor heaps: one shader-visible CBV/SRV/UAV heap and one sampler heap per slot.
	descriptorSizes_[0] = device->GetDescriptorHandleIncrementSize(
		D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	descriptorSizes_[1] = device->GetDescriptorHandleIncrementSize(
		D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
	for (std::size_t slotIndex = 0; slotIndex < frames_.size(); ++slotIndex) {
		D3D12_DESCRIPTOR_HEAP_DESC viewHeap {};
		viewHeap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		viewHeap.NumDescriptors = DescriptorRingSizes::sampledTextures
			+ DescriptorRingSizes::uniformBuffers + DescriptorRingSizes::storageImages;
		viewHeap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		createOrThrow(device->CreateDescriptorHeap(&viewHeap, IID_PPV_ARGS(&heaps_[slotIndex])),
			      "CreateDescriptorHeap(CBV/SRV/UAV)");
		D3D12_DESCRIPTOR_HEAP_DESC samplerHeap {};
		samplerHeap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
		samplerHeap.NumDescriptors = DescriptorRingSizes::samplers;
		samplerHeap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		createOrThrow(device->CreateDescriptorHeap(&samplerHeap,
							   IID_PPV_ARGS(&samplerHeaps_[slotIndex])),
			      "CreateDescriptorHeap(SAMPLER)");
	}
	// Framebuffer views live in non-shader-visible heaps: they are stable for the image's lifetime.
	renderTargetSize_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
	depthStencilSize_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
	D3D12_DESCRIPTOR_HEAP_DESC rtvHeap {};
	rtvHeap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	rtvHeap.NumDescriptors = renderTargetCapacity;
	createOrThrow(device->CreateDescriptorHeap(&rtvHeap, IID_PPV_ARGS(&renderTargetHeap_)),
		      "CreateDescriptorHeap(RTV)");
	D3D12_DESCRIPTOR_HEAP_DESC dsvHeap {};
	dsvHeap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
	dsvHeap.NumDescriptors = depthStencilCapacity;
	createOrThrow(device->CreateDescriptorHeap(&dsvHeap, IID_PPV_ARGS(&depthStencilHeap_)),
		      "CreateDescriptorHeap(DSV)");

	// Root signature: four descriptor tables, one per binding kind (see the header's model).
	D3D12_DESCRIPTOR_RANGE ranges[4] {};
	ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	ranges[0].NumDescriptors = DescriptorRingSizes::sampledTextures;
	ranges[0].BaseShaderRegister = 0;
	ranges[0].RegisterSpace = 0;
	ranges[0].OffsetInDescriptorsFromTableStart = 0;
	ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
	ranges[1].NumDescriptors = DescriptorRingSizes::samplers;
	ranges[1].BaseShaderRegister = 0;
	ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
	ranges[2].NumDescriptors = DescriptorRingSizes::uniformBuffers;
	ranges[2].BaseShaderRegister = 0;
	ranges[3].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
	ranges[3].NumDescriptors = DescriptorRingSizes::storageImages;
	ranges[3].BaseShaderRegister = 0;
	// Each kind lives in its own register *space*, mirroring the descriptor sets the Vulkan
	// executor binds (0 sampled images, 1 samplers, 2 uniform buffers, 3 storage). SPIRV-Cross
	// derives `spaceN` from the SPIR-V `set` decoration, so a shader compiled for Vulkan lands in
	// exactly these spaces without a per-backend rebinding pass.
	for (std::size_t index = 0; index < 4; ++index) {
		ranges[index].RegisterSpace = static_cast<UINT>(index);
	}
	D3D12_ROOT_PARAMETER parameters[4] {};
	for (std::size_t index = 0; index < 4; ++index) {
		parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		parameters[index].DescriptorTable.NumDescriptorRanges = 1;
		parameters[index].DescriptorTable.pDescriptorRanges = &ranges[index];
		parameters[index].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	}
	D3D12_ROOT_SIGNATURE_DESC signatureDesc {};
	signatureDesc.NumParameters = 4;
	signatureDesc.pParameters = parameters;
	signatureDesc.NumStaticSamplers = 0;
	signatureDesc.pStaticSamplers = nullptr;
	signatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
	ID3DBlob* blob = nullptr;
	ID3DBlob* errors = nullptr;
	std::string failure;
	HRESULT result = D3D12SerializeRootSignature(&signatureDesc, D3D_ROOT_SIGNATURE_VERSION_1,
						     &blob, &errors);
	if (FAILED(result)) {
		if (errors != nullptr) {
			failure.assign(static_cast<const char*>(errors->GetBufferPointer()),
				       errors->GetBufferSize());
			errors->Release();
		}
		releaseAll();
		throw std::runtime_error("D3D12CommandExecutor: D3D12SerializeRootSignature failed: "
					 + failure);
	}
	result = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
					     IID_PPV_ARGS(&rootSignature_));
	if (errors != nullptr) {
		errors->Release();
	}
	blob->Release();
	if (FAILED(result)) {
		releaseAll();
		throw std::runtime_error("D3D12CommandExecutor: CreateRootSignature failed");
	}

	// Upload ring: one persistently mapped buffer with a disjoint slice per frame slot.
	D3D12_HEAP_PROPERTIES uploadHeap = heapProperties(D3D12_HEAP_TYPE_UPLOAD);
	D3D12_RESOURCE_DESC uploadDesc = bufferDescription(uploadRingSize * frames_.size());
	result = device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &uploadDesc,
						 D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
						 IID_PPV_ARGS(&uploadBuffer_));
	if (FAILED(result) || FAILED(uploadBuffer_->Map(0, nullptr,
					reinterpret_cast<void**>(&uploadMapped_)))) {
		releaseAll();
		throw std::runtime_error("D3D12CommandExecutor: the upload ring could not be created");
	}
	// Rasterizer-ordered views are a device option in Direct3D 12 (`ROVsSupported`); the ordering
	// itself is declared by the shader, so the HAL flag only has to be accepted when the device
	// implements it.
	{
		D3D12_FEATURE_DATA_D3D12_OPTIONS options {};
		if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options,
							 sizeof(options)))) {
			rasterizerOrderedViews_ = options.ROVsSupported == TRUE;
			tiledResourcesTier_ = static_cast<std::uint32_t>(options.TiledResourcesTier);
		}
		D3D12::modern::FeatureDataOptions6 options6 {};
		if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options6,
							 sizeof(options6)))) {
			variableShadingRateTier_ = options6.VariableShadingRateTier;
			additionalShadingRates_ = options6.AdditionalShadingRatesSupported == TRUE;
		}
		D3D12::modern::FeatureDataOptions7 options7 {};
		if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options7,
							 sizeof(options7)))) {
			meshShaderTier_ = options7.MeshShaderTier;
		}
	}
	vertexBindings_.resize(std::max<std::uint32_t>(capabilities_.maxVertexBuffers, 16));
	// A PSO bakes the state in, so "nothing was set yet" still has to be *valid* state: a zeroed
	// `D3D12_RASTERIZER_DESC` has FillMode 0, which no pipeline accepts.
	drawState_.rasterizer = {};
	drawState_.rasterizer.FillMode = D3D12_FILL_MODE_SOLID;
	drawState_.rasterizer.CullMode = D3D12_CULL_MODE_NONE;
	drawState_.rasterizer.DepthClipEnable = TRUE;
	drawState_.depthStencil = {};
	drawState_.depthStencil.DepthEnable = FALSE;
	drawState_.depthStencil.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
	drawState_.depthStencil.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	// `StencilOp` and `D3D12_BLEND_OP` have no zero value either (KEEP is 1, ADD is 1).
	drawState_.depthStencil.FrontFace.StencilFailOp = D3D12_STENCIL_OP_KEEP;
	drawState_.depthStencil.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
	drawState_.depthStencil.FrontFace.StencilPassOp = D3D12_STENCIL_OP_KEEP;
	drawState_.depthStencil.FrontFace.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	drawState_.depthStencil.BackFace = drawState_.depthStencil.FrontFace;
	drawState_.blend = {};
	drawState_.blend.AlphaToCoverageEnable = FALSE;
	drawState_.blend.IndependentBlendEnable = FALSE;
	D3D12_RENDER_TARGET_BLEND_DESC& defaultTarget = drawState_.blend.RenderTarget[0];
	defaultTarget.BlendEnable = FALSE;
	defaultTarget.LogicOpEnable = FALSE;
	defaultTarget.SrcBlend = D3D12_BLEND_ONE;
	defaultTarget.DestBlend = D3D12_BLEND_ZERO;
	defaultTarget.BlendOp = D3D12_BLEND_OP_ADD;
	defaultTarget.SrcBlendAlpha = D3D12_BLEND_ONE;
	defaultTarget.DestBlendAlpha = D3D12_BLEND_ZERO;
	defaultTarget.BlendOpAlpha = D3D12_BLEND_OP_ADD;
	defaultTarget.LogicOp = D3D12_LOGIC_OP_NOOP;
	defaultTarget.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
}

CommandExecutor::~CommandExecutor()
{
	releaseAll();
}

void CommandExecutor::releaseAll() noexcept
{
	if (context_.commandQueue() != nullptr && timeline_ != nullptr) {
		// Drain the queue before anything it may still read is released, by polling the fence
		// (see `waitForSlot` for why polling rather than an event).
		if (SUCCEEDED(context_.commandQueue()->Signal(timeline_, ++timelineValue_))) {
			for (int spin = 0; timeline_->GetCompletedValue() < timelineValue_; ++spin) {
				if (spin > 5000) {
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		}
	}
	if (uploadMapped_ != nullptr && uploadBuffer_ != nullptr) {
		uploadBuffer_->Unmap(0, nullptr);
		uploadMapped_ = nullptr;
	}
	release(uploadBuffer_);
	for (auto& entry : buffers_) {
		release(entry.second.resource);
	}
	for (auto& entry : textures_) {
		release(entry.second.resource);
		for (auto& heap : entry.second.tileHeaps) {
			release(heap.second);
		}
		entry.second.tileHeaps.clear();
	}
	for (auto& entry : images_) {
		release(entry.second.resource);
		for (auto& heap : entry.second.tileHeaps) {
			release(heap.second);
		}
		entry.second.tileHeaps.clear();
	}
	for (auto& entry : pipelines_) {
		releasePipelineNow(entry.second);
	}
	for (auto& entry : computePipelines_) {
		releasePipelineNow(entry.second);
	}
	for (auto& entry : fences_) {
		release(entry.second.fence);
	}
	for (auto& entry : queryPools_) {
		release(entry.second.readback);
		release(entry.second.heap);
	}
	for (FrameSlot& frame : frames_) {
		for (ID3D12Resource*& overflow : frame.overflowUploads) {
			release(overflow);
		}
		frame.overflowUploads.clear();
		release(frame.list);
		release(frame.allocator);
	}
	for (ID3D12Fence*& frameFence : frameFences_) {
		release(frameFence);
	}
	release(timeline_);
	for (ID3D12DescriptorHeap*& heap : heaps_) {
		release(heap);
	}
	for (ID3D12DescriptorHeap*& heap : samplerHeaps_) {
		release(heap);
	}
	release(depthStencilHeap_);
	release(renderTargetHeap_);
	release(mipPipeline_);
	release(rootSignature_);
	releaseRetiredAll();
	buffers_.clear();
	textures_.clear();
	images_.clear();
	samplers_.clear();
	framebuffers_.clear();
	pipelines_.clear();
	computePipelines_.clear();
	fences_.clear();
	queryPools_.clear();
	swapchains_.clear();
	vertexBindings_.assign(vertexBindings_.size(), VertexBindingState {});
	indexBinding_ = IndexBindingState {};
	boundPipeline_ = 0;
	boundFramebuffer_ = Kld::DefaultFramebuffer;
	recording_ = false;
	frameOpen_ = false;
}

void CommandExecutor::drainRetired() noexcept
{
	if (retired_.empty() || recording_) {
		return;
	}
	for (std::size_t index = 0; index < frames_.size(); ++index) {
		const FrameSlot& frame = frames_[index];
		if (frame.fenceValue == 0) {
			continue;
		}
		ID3D12Fence* frameFence = frameFences_[index];
		if (frameFence != nullptr && frameFence->GetCompletedValue() < frame.fenceValue) {
			return;
		}
	}
	releaseRetiredAll();
}

void CommandExecutor::releaseRetiredAll() noexcept
{
	for (IUnknown* object : retired_) {
		if (object != nullptr) {
			object->Release();
		}
	}
	retired_.clear();
}

Kld::HalStatus CommandExecutor::fail(Kld::HalStatusCode code, std::string message)
{
	message_ = std::move(message);
	return Kld::HalStatus { code, message_.c_str() };
}

Kld::HalStatus CommandExecutor::failInvalidHandle(std::string_view kind, Kld::HandleId id)
{
	std::string message(kind);
	message += " handle ";
	message += std::to_string(id);
	message += " does not exist";
	return fail(Kld::HalStatusCode::InvalidHandle, std::move(message));
}

Kld::HalStatus CommandExecutor::failUnsupported(std::string message)
{
	return fail(Kld::HalStatusCode::UnsupportedBaseline, std::move(message));
}

bool CommandExecutor::isHandleInUse(Kld::HandleId id) const
{
	return buffers_.count(id) != 0 || textures_.count(id) != 0 || images_.count(id) != 0
		|| samplers_.count(id) != 0 || framebuffers_.count(id) != 0
		|| pipelines_.count(id) != 0 || computePipelines_.count(id) != 0
		|| fences_.count(id) != 0 || queryPools_.count(id) != 0
		|| swapchains_.count(id) != 0;
}

BufferObject* CommandExecutor::buffer(Kld::HandleId id)
{
	const auto found = buffers_.find(id);
	return found == buffers_.end() ? nullptr : &found->second;
}

TextureObject* CommandExecutor::texture(Kld::HandleId id)
{
	const auto found = textures_.find(id);
	return found == textures_.end() ? nullptr : &found->second;
}

TextureObject* CommandExecutor::image(Kld::HandleId id)
{
	const auto found = images_.find(id);
	return found == images_.end() ? nullptr : &found->second;
}

SamplerObject* CommandExecutor::sampler(Kld::HandleId id)
{
	const auto found = samplers_.find(id);
	return found == samplers_.end() ? nullptr : &found->second;
}

FramebufferObject* CommandExecutor::framebuffer(Kld::HandleId id)
{
	const auto found = framebuffers_.find(id);
	return found == framebuffers_.end() ? nullptr : &found->second;
}

PipelineObject* CommandExecutor::pipeline(Kld::HandleId id)
{
	const auto found = pipelines_.find(id);
	return found == pipelines_.end() ? nullptr : &found->second;
}

PipelineObject* CommandExecutor::computePipeline(Kld::HandleId id)
{
	const auto found = computePipelines_.find(id);
	return found == computePipelines_.end() ? nullptr : &found->second;
}

FenceObject* CommandExecutor::fence(Kld::HandleId id)
{
	const auto found = fences_.find(id);
	return found == fences_.end() ? nullptr : &found->second;
}

QueryPoolObject* CommandExecutor::queryPool(Kld::HandleId id)
{
	const auto found = queryPools_.find(id);
	return found == queryPools_.end() ? nullptr : &found->second;
}

// ─────────────────────────────────────────────────────────────────────────────
// Recording, descriptors and barriers
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::waitForSlot(FrameSlot& frame)
{
	if (frame.fenceValue == 0 || frameFences_[frameSlot_] == nullptr) {
		return Kld::HalOk;
	}
	ID3D12Fence* frameFence = frameFences_[frameSlot_];
	// A polling wait: `SetEventOnCompletion` needs a Win32 event object, and an implementation that
	// owns its own event handles (vkd3d-proton on a Linux host does) would never signal the one
	// this process created. Polling the fence value works with every implementation.
	for (int spin = 0; frameFence->GetCompletedValue() < frame.fenceValue; ++spin) {
		if (spin > 5000) {
			return fail(Kld::HalStatusCode::BackendError,
				    "timed out waiting for the frame fence (5 s)");
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::ensureRecording()
{
	if (recording_) {
		return Kld::HalOk;
	}
	FrameSlot& frame = slot();
	const Kld::HalStatus waited = waitForSlot(frame);
	if (!waited.ok()) {
		return waited;
	}
	if (FAILED(frame.allocator->Reset())) {
		return fail(Kld::HalStatusCode::BackendError, "CommandAllocator::Reset failed");
	}
	if (FAILED(frame.list->Reset(frame.allocator, nullptr))) {
		return fail(Kld::HalStatusCode::BackendError, "CommandList::Reset failed");
	}
	ID3D12DescriptorHeap* heaps[2] = { heaps_[frameSlot_], samplerHeaps_[frameSlot_] };
	frame.list->SetDescriptorHeaps(2, heaps);
	frame.list->SetGraphicsRootSignature(rootSignature_);
	frame.list->SetComputeRootSignature(rootSignature_);
	for (ID3D12Resource*& overflow : frame.overflowUploads) {
		release(overflow);
	}
	frame.overflowUploads.clear();
	frame.used = { 0, 0, 0, 0 };
	frame.uploaded = 0;
	tableHandles_ = {};
	recording_ = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::submitCurrent(bool waitForCompletion)
{
	if (!recording_) {
		return Kld::HalOk;
	}
	FrameSlot& frame = slot();
	if (FAILED(frame.list->Close())) {
		return fail(Kld::HalStatusCode::BackendError, "CommandList::Close failed");
	}
	recording_ = false;
	ID3D12CommandList* lists[1] = { frame.list };
	context_.commandQueue()->ExecuteCommandLists(1, lists);
	const std::uint64_t value = ++timelineValue_;
	frame.fenceValue = value;
	if (FAILED(context_.commandQueue()->Signal(frameFences_[frameSlot_], value))) {
		return fail(Kld::HalStatusCode::BackendError, "CommandQueue::Signal failed");
	}
	if (!waitForCompletion) {
		return Kld::HalOk;
	}
	const Kld::HalStatus waited = waitForSlot(frame);
	if (waited.ok()) {
		drainRetired();
	}
	return waited;
}

D3D12_CPU_DESCRIPTOR_HANDLE CommandExecutor::rangeStart(std::uint32_t frameSlot,
							std::uint32_t kind) const
{
	D3D12_CPU_DESCRIPTOR_HANDLE handle {};
	if (kind == 1) {
		if (samplerHeaps_[frameSlot] == nullptr) {
			return handle;
		}
		return abi::heapCpuStart(samplerHeaps_[frameSlot]);
	}
	if (heaps_[frameSlot] == nullptr) {
		return handle;
	}
	handle = abi::heapCpuStart(heaps_[frameSlot]);
	const std::uint32_t offset = kind == 0 ? 0
		: kind == 2 ? DescriptorRingSizes::sampledTextures
			    : DescriptorRingSizes::sampledTextures + DescriptorRingSizes::uniformBuffers;
	handle.ptr += static_cast<SIZE_T>(offset) * descriptorSizes_[0];
	return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE CommandExecutor::rangeStartGpu(std::uint32_t frameSlot,
							   std::uint32_t kind) const
{
	D3D12_GPU_DESCRIPTOR_HANDLE handle {};
	if (kind == 1) {
		if (samplerHeaps_[frameSlot] == nullptr) {
			return handle;
		}
		return abi::heapGpuStart(samplerHeaps_[frameSlot]);
	}
	if (heaps_[frameSlot] == nullptr) {
		return handle;
	}
	handle = abi::heapGpuStart(heaps_[frameSlot]);
	const std::uint32_t offset = kind == 0 ? 0
		: kind == 2 ? DescriptorRingSizes::sampledTextures
			    : DescriptorRingSizes::sampledTextures + DescriptorRingSizes::uniformBuffers;
	handle.ptr += static_cast<UINT64>(offset) * descriptorSizes_[0];
	return handle;
}

D3D12_CPU_DESCRIPTOR_HANDLE CommandExecutor::allocateDescriptor(std::uint32_t kind,
							 std::uint32_t count,
							 D3D12_GPU_DESCRIPTOR_HANDLE& gpu,
							 const char* what)
{
	const std::uint32_t capacity = kind == 0 ? DescriptorRingSizes::sampledTextures
		: kind == 1 ? DescriptorRingSizes::samplers
		: kind == 2 ? DescriptorRingSizes::uniformBuffers
			    : DescriptorRingSizes::storageImages;
	FrameSlot& frame = slot();
	D3D12_CPU_DESCRIPTOR_HANDLE cpu {};
	gpu = {};
	if (frame.used[kind] + count > capacity) {
		fail(Kld::HalStatusCode::AllocationFailed,
		     std::string("the per-frame ") + what + " descriptor ring is exhausted ("
			     + std::to_string(capacity) + " slots); split the stream or raise the ring size");
		return cpu;
	}
	const UINT size = kind == 1 ? descriptorSizes_[1] : descriptorSizes_[0];
	cpu = rangeStart(frameSlot_, kind);
	cpu.ptr += static_cast<SIZE_T>(frame.used[kind]) * size;
	gpu = rangeStartGpu(frameSlot_, kind);
	gpu.ptr += static_cast<UINT64>(frame.used[kind]) * size;
	frame.used[kind] += count;
	return cpu;
}

Kld::HalStatus CommandExecutor::stageUpload(const void* data, std::uint64_t size,
					    ID3D12Resource*& outResource,
					    std::uint64_t& outOffset)
{
	outResource = nullptr;
	outOffset = 0;
	if (data == nullptr || size == 0) {
		return Kld::HalOk;
	}
	// Ensure the current slot has finished and reset before touching its slice or overflow list.
	const Kld::HalStatus recording = ensureRecording();
	if (!recording.ok()) {
		return recording;
	}
	FrameSlot& frame = slot();
	// 512-byte alignment satisfies both D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT and 256-byte CBVs.
	const std::uint64_t aligned = (frame.uploaded + 511ull) & ~511ull;
	if (aligned + size <= uploadRingSize) {
		if (uploadMapped_ == nullptr || uploadBuffer_ == nullptr) {
			return fail(Kld::HalStatusCode::InitializationFailed,
				    "the upload ring is not mapped");
		}
		const std::uint64_t sliceOffset =
			static_cast<std::uint64_t>(frameSlot_) * uploadRingSize + aligned;
		std::memcpy(uploadMapped_ + sliceOffset, data, static_cast<std::size_t>(size));
		outResource = uploadBuffer_;
		outOffset = sliceOffset;
		frame.uploaded = aligned + size;
		return Kld::HalOk;
	}
	// Overflow path: allocate a dedicated upload buffer kept alive until this frame slot retires.
	const std::uint64_t allocSize = (size + 511ull) & ~511ull;
	D3D12_HEAP_PROPERTIES uploadHeap = heapProperties(D3D12_HEAP_TYPE_UPLOAD);
	D3D12_RESOURCE_DESC uploadDesc = bufferDescription(allocSize);
	ID3D12Resource* overflow = nullptr;
	if (FAILED(context_.device()->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
							 &uploadDesc,
							 D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
							 IID_PPV_ARGS(&overflow)))) {
		return fail(Kld::HalStatusCode::AllocationFailed,
			    "CreateCommittedResource(overflow upload) failed");
	}
	void* mapped = nullptr;
	if (FAILED(overflow->Map(0, nullptr, &mapped)) || mapped == nullptr) {
		overflow->Release();
		return fail(Kld::HalStatusCode::AllocationFailed, "overflow upload buffer Map failed");
	}
	std::memcpy(mapped, data, static_cast<std::size_t>(size));
	overflow->Unmap(0, nullptr);
	frame.overflowUploads.push_back(overflow);
	outResource = overflow;
	outOffset = 0;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::transitionTexture(TextureObject& object,
						  D3D12_RESOURCE_STATES state)
{
	if (object.resource == nullptr || object.state == state) {
		return Kld::HalOk;
	}
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	D3D12_RESOURCE_BARRIER barrier {};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
	barrier.Transition.pResource = object.resource;
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = object.state;
	barrier.Transition.StateAfter = state;
	slot().list->ResourceBarrier(1, &barrier);
	object.state = state;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::transitionBuffer(BufferObject& object,
						 D3D12_RESOURCE_STATES state)
{
	if (object.resource == nullptr || object.state == state) {
		return Kld::HalOk;
	}
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	D3D12_RESOURCE_BARRIER barrier {};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = object.resource;
	barrier.Transition.Subresource = 0;
	barrier.Transition.StateBefore = object.state;
	barrier.Transition.StateAfter = state;
	slot().list->ResourceBarrier(1, &barrier);
	object.state = state;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::process(std::span<const Kld::GfxOp> commands)
{
	if (context_.device() == nullptr || context_.commandQueue() == nullptr) {
		return fail(Kld::HalStatusCode::InitializationFailed, "the D3D12 device is not usable");
	}
	drainRetired();
	if (commands.empty()) {
		return Kld::HalOk;
	}

	KLD_DISPATCH_RUN(commands, KLD_OPCODE_LIST);
	KALDI_D3D12_HANDLER(CreateBufferObject, createBuffer)
	KALDI_D3D12_HANDLER_PAYLOAD(DestroyBufferObject, opDestroy, destroyBuffer)
	KALDI_D3D12_HANDLER(CreateVertexArrayObject, createVertexArray)
	KALDI_D3D12_HANDLER(CreateTexture1D, createTexture1D)
	KALDI_D3D12_HANDLER(CreateTexture2D, createTexture2D)
	KALDI_D3D12_HANDLER(CreateCompressedTexture2D, createCompressedTexture2D)
	KALDI_D3D12_HANDLER(CreateTexture2DFromDecodeTarget, createTextureFromDecodeTarget)
	KALDI_D3D12_HANDLER(CreateTexture3D, createTexture3D)
	KALDI_D3D12_HANDLER_PAYLOAD(DestroyTexture, opDestroy, destroyTexture)
	KALDI_D3D12_HANDLER(CreateSampler, createSampler)
	KALDI_D3D12_HANDLER_PAYLOAD(DestroySampler, opDestroy, destroySampler)
	KALDI_D3D12_HANDLER(CreateImage2D, createImage2D)
	KALDI_D3D12_HANDLER(DestroyImage, destroyImage)
	KALDI_D3D12_HANDLER(CreateFramebuffer, createFramebuffer)
	KALDI_D3D12_HANDLER(DestroyFramebuffer, destroyFramebuffer)
	KALDI_D3D12_HANDLER(BindFramebuffer, bindFramebuffer)
	KALDI_D3D12_HANDLER(BeginFrame, beginFrame)
	KALDI_D3D12_HANDLER(EndFrame, endFrame)
	KALDI_D3D12_HANDLER(ClearColorAttachment, clearColorAttachment)
	KALDI_D3D12_HANDLER(ClearDepthStencilAttachment, clearDepthStencilAttachment)
	KALDI_D3D12_HANDLER(Present, present)
	KALDI_D3D12_HANDLER(CreatePipeline, createPipeline)
	KALDI_D3D12_HANDLER(DestroyPipeline, destroyPipeline)
	KALDI_D3D12_HANDLER(BindPipeline, bindPipeline)
	KALDI_D3D12_HANDLER(BindTexture, bindTexture)
	KALDI_D3D12_HANDLER(BindSampler, bindSampler)
	KALDI_D3D12_HANDLER(BindUniformBuffer, bindUniformBuffer)
	KALDI_D3D12_HANDLER(BindVertexBuffer, bindVertexBuffer)
	KALDI_D3D12_HANDLER(BindIndexBuffer, bindIndexBuffer)
	KALDI_D3D12_HANDLER(DrawTriangles, drawTriangles)
	KALDI_D3D12_HANDLER(DrawIndexedTriangles, drawIndexedTriangles)
	KALDI_D3D12_HANDLER(DrawLines, drawLines)
	KALDI_D3D12_HANDLER(DrawIndexedLines, drawIndexedLines)
	KALDI_D3D12_HANDLER(ResizeBufferObject, resizeBuffer)
	KALDI_D3D12_HANDLER(UpdateBufferObject, updateBuffer)
	KALDI_D3D12_HANDLER(MapBufferObject, mapBuffer)
	KALDI_D3D12_HANDLER(ResizeTexture2D, resizeTexture2D)
	KALDI_D3D12_HANDLER(UpdateTexture2D, updateTexture2D)
	KALDI_D3D12_HANDLER(UpdateCompressedTexture2D, updateCompressedTexture2D)
	KALDI_D3D12_HANDLER(BlitTexture2D, blitTexture2D)
	KALDI_D3D12_HANDLER(GenerateTextureMipmaps, generateTextureMipmaps)
	KALDI_D3D12_HANDLER(ResizeImage2D, resizeImage2D)
	KALDI_D3D12_HANDLER(UpdateImage2D, updateImage2D)
	KALDI_D3D12_HANDLER(BlitImage2D, blitImage2D)
	KALDI_D3D12_HANDLER(SetViewport, setViewport)
	KALDI_D3D12_HANDLER(SetScissor, setScissor)
	KALDI_D3D12_HANDLER(SetBlendState, setBlendState)
	KALDI_D3D12_HANDLER(SetDepthStencilState, setDepthStencilState)
	KALDI_D3D12_HANDLER(SetRasterizerState, setRasterizerState)
	KALDI_D3D12_HANDLER(TransitionResource, transitionResource)
	KALDI_D3D12_HANDLER(BufferBarrier, bufferBarrier)
	KALDI_D3D12_HANDLER(ImageBarrier, imageBarrier)
	KALDI_D3D12_HANDLER(CreateFence, createFence)
	KALDI_D3D12_HANDLER(DestroyFence, destroyFence)
	KALDI_D3D12_HANDLER(SignalFence, signalFence)
	KALDI_D3D12_HANDLER(WaitFence, waitFence)
	KALDI_D3D12_HANDLER(CreateComputePipeline, createComputePipeline)
	KALDI_D3D12_HANDLER(DestroyComputePipeline, destroyComputePipeline)
	KALDI_D3D12_HANDLER(BindComputePipeline, bindComputePipeline)
	KALDI_D3D12_HANDLER(DispatchCompute, dispatchCompute)
	KALDI_D3D12_HANDLER(DispatchComputeIndirect, dispatchComputeIndirect)
	KALDI_D3D12_HANDLER(DrawIndirect, drawIndirect)
	KALDI_D3D12_HANDLER(DrawIndexedIndirect, drawIndexedIndirect)
	KALDI_D3D12_HANDLER(CreateQueryPool, createQueryPool)
	KALDI_D3D12_HANDLER(DestroyQueryPool, destroyQueryPool)
	KALDI_D3D12_HANDLER(ResetQueryPool, resetQueryPool)
	KALDI_D3D12_HANDLER(BeginQuery, beginQuery)
	KALDI_D3D12_HANDLER(EndQuery, endQuery)
	KALDI_D3D12_HANDLER(WriteTimestamp, writeTimestamp)
	KALDI_D3D12_HANDLER(DebugLabelBegin, debugLabelBegin)
	KALDI_D3D12_HANDLER(DebugLabelEnd, debugLabelEnd)
	KALDI_D3D12_HANDLER(DebugMarker, debugMarker)
	KALDI_D3D12_HANDLER(CopyBuffer, copyBuffer)
	KALDI_D3D12_HANDLER(CopyBufferToImage2D, copyBufferToImage2D)
	KALDI_D3D12_HANDLER(CopyImage2DToBuffer, copyImage2DToBuffer)
	KALDI_D3D12_HANDLER(CopyImage2D, copyImage2D)
	KALDI_D3D12_HANDLER(ReadBuffer, readBuffer)
	KALDI_D3D12_HANDLER(ReadImage2D, readImage2D)
	KALDI_D3D12_HANDLER(ReadQueryResults, readQueryResults)
	KALDI_D3D12_HANDLER(CreateTextureCube, createTextureCube)
	KALDI_D3D12_HANDLER(UpdateTextureCubeFace, updateTextureCubeFace)
	KALDI_D3D12_HANDLER(CreateTexture2DArray, createTexture2DArray)
	KALDI_D3D12_HANDLER(UpdateTexture2DArray, updateTexture2DArray)
	KALDI_D3D12_HANDLER(CreateMultisampledImage2D, createMultisampledImage2D)
	KALDI_D3D12_HANDLER(ResolveImage2D, resolveImage2D)
	KALDI_D3D12_HANDLER(BindStorageBuffer, bindStorageBuffer)
	KALDI_D3D12_HANDLER(BindStorageImage, bindStorageImage)
	KALDI_D3D12_HANDLER(DrawTrianglesInstanced, drawTrianglesInstanced)
	KALDI_D3D12_HANDLER(DrawIndexedTrianglesInstanced, drawIndexedTrianglesInstanced)
	KALDI_D3D12_HANDLER(DrawLinesInstanced, drawLinesInstanced)
	KALDI_D3D12_HANDLER(DrawIndexedLinesInstanced, drawIndexedLinesInstanced)
	KALDI_D3D12_HANDLER(CreateSwapchain, createSwapchain)
	KALDI_D3D12_HANDLER(DestroySwapchain, destroySwapchain)
	KALDI_D3D12_HANDLER(ResizeSwapchain, resizeSwapchain)
	KALDI_D3D12_HANDLER(AcquireSwapchainImage, acquireSwapchainImage)
	KALDI_D3D12_HANDLER(PresentSwapchain, presentSwapchain)
	KALDI_D3D12_HANDLER(BeginRenderPass, beginRenderPass)
	KALDI_D3D12_HANDLER(EndRenderPass, endRenderPass)
	KALDI_D3D12_HANDLER(NextSubpass, nextSubpass)
	KALDI_D3D12_HANDLER(DrawPatches, drawPatches)
	KALDI_D3D12_HANDLER(BindTile, bindTile)
	KALDI_D3D12_HANDLER(DispatchMesh, dispatchMesh)
	KALDI_D3D12_HANDLER(BeginStreamOutput, beginStreamOutput)
	KALDI_D3D12_HANDLER(EndStreamOutput, endStreamOutput)
	KLD_DISPATCH_UNKNOWN()
	{
		kldStatus = fail(Kld::HalStatusCode::InvalidCommand,
				 std::string("unknown opcode ")
					 + std::to_string(static_cast<unsigned>(kldIp->opcode)));
		KLD_DISPATCH_ABORT();
	}
	KLD_DISPATCH_END();
	return kldStatus;
}

// ─────────────────────────────────────────────────────────────────────────────
// State, frames and presentation
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::setViewport(const Kld::OpSetViewport& op)
{
	std::uint32_t height = context_.isOffscreen() ? 0 : context_.height();
	if (boundFramebuffer_ != Kld::DefaultFramebuffer) {
		const FramebufferObject* target = framebuffer(boundFramebuffer_);
		height = target != nullptr ? target->height : 0;
	}
	// Kaldi's viewport follows the GL convention (origin bottom-left); D3D12's is top-left.
	viewport_.TopLeftX = op.x;
	viewport_.TopLeftY = static_cast<float>(height) - (op.y + op.height);
	viewport_.Width = op.width;
	viewport_.Height = op.height;
	viewport_.MinDepth = op.minDepth;
	viewport_.MaxDepth = op.maxDepth;
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	slot().list->RSSetViewports(1, &viewport_);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setScissor(const Kld::OpSetScissor& op)
{
	std::uint32_t height = context_.isOffscreen() ? 0 : context_.height();
	if (boundFramebuffer_ != Kld::DefaultFramebuffer) {
		const FramebufferObject* target = framebuffer(boundFramebuffer_);
		height = target != nullptr ? target->height : 0;
	}
	scissor_.left = static_cast<LONG>(op.x);
	scissor_.top = static_cast<LONG>(height) - static_cast<LONG>(op.y + op.height);
	scissor_.right = scissor_.left + static_cast<LONG>(op.width);
	scissor_.bottom = scissor_.top + static_cast<LONG>(op.height);
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	slot().list->RSSetScissorRects(1, &scissor_);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setBlendState(const Kld::OpSetBlendState& op)
{
	const auto factor = [](Kld::BlendFactor value) {
		switch (value) {
			case Kld::BlendFactor::Zero: return D3D12_BLEND_ZERO;
			case Kld::BlendFactor::One: return D3D12_BLEND_ONE;
			case Kld::BlendFactor::SrcColor: return D3D12_BLEND_SRC_COLOR;
			case Kld::BlendFactor::OneMinusSrcColor: return D3D12_BLEND_INV_SRC_COLOR;
			case Kld::BlendFactor::DstColor: return D3D12_BLEND_DEST_COLOR;
			case Kld::BlendFactor::OneMinusDstColor: return D3D12_BLEND_INV_DEST_COLOR;
			case Kld::BlendFactor::SrcAlpha: return D3D12_BLEND_SRC_ALPHA;
			case Kld::BlendFactor::OneMinusSrcAlpha: return D3D12_BLEND_INV_SRC_ALPHA;
			case Kld::BlendFactor::DstAlpha: return D3D12_BLEND_DEST_ALPHA;
			case Kld::BlendFactor::OneMinusDstAlpha: return D3D12_BLEND_INV_DEST_ALPHA;
		}
		return D3D12_BLEND_ONE;
	};
	const auto operation = [](Kld::BlendOp value) {
		switch (value) {
			case Kld::BlendOp::Add: return D3D12_BLEND_OP_ADD;
			case Kld::BlendOp::Subtract: return D3D12_BLEND_OP_SUBTRACT;
			case Kld::BlendOp::ReverseSubtract: return D3D12_BLEND_OP_REV_SUBTRACT;
			case Kld::BlendOp::Min: return D3D12_BLEND_OP_MIN;
			case Kld::BlendOp::Max: return D3D12_BLEND_OP_MAX;
		}
		return D3D12_BLEND_OP_ADD;
	};
	D3D12_BLEND_DESC& desc = drawState_.blend;
	desc = {};
	desc.AlphaToCoverageEnable = op.alphaToCoverage ? TRUE : FALSE;
	desc.IndependentBlendEnable = FALSE;
	D3D12_RENDER_TARGET_BLEND_DESC& target = desc.RenderTarget[0];
	target.BlendEnable = op.enabled ? TRUE : FALSE;
	target.SrcBlend = factor(op.srcColor);
	target.DestBlend = factor(op.dstColor);
	target.BlendOp = operation(op.colorOp);
	target.SrcBlendAlpha = factor(op.srcAlpha);
	target.DestBlendAlpha = factor(op.dstAlpha);
	target.BlendOpAlpha = operation(op.alphaOp);
	target.RenderTargetWriteMask = op.colorWriteMask & 0x0F;
	// Direct3D 12 puts the logical operations in `D3D12_LOGIC_OP`, a field of the blend state
	// rather than of the blend equation, and the shader model must be 5.1+ for them to apply.
	if (op.logicalOpEnabled) {
		switch (op.logicalOp) {
			case Kld::LogicalBlendOp::And: desc.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_AND; break;
			case Kld::LogicalBlendOp::Or: desc.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_OR; break;
			case Kld::LogicalBlendOp::Xor: desc.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_XOR; break;
			case Kld::LogicalBlendOp::NotAnd:
				desc.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NAND;
				break;
			case Kld::LogicalBlendOp::NotOr: desc.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NOR; break;
			case Kld::LogicalBlendOp::NotXor:
				desc.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_EQUIV;
				break;
		}
		desc.RenderTarget[0].BlendEnable = TRUE;
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setDepthStencilState(const Kld::OpSetDepthStencilState& op)
{
	const auto compare = [](Kld::CompareOp value) {
		switch (value) {
			case Kld::CompareOp::Never: return D3D12_COMPARISON_FUNC_NEVER;
			case Kld::CompareOp::Less: return D3D12_COMPARISON_FUNC_LESS;
			case Kld::CompareOp::Equal: return D3D12_COMPARISON_FUNC_EQUAL;
			case Kld::CompareOp::LessOrEqual: return D3D12_COMPARISON_FUNC_LESS_EQUAL;
			case Kld::CompareOp::Greater: return D3D12_COMPARISON_FUNC_GREATER;
			case Kld::CompareOp::NotEqual: return D3D12_COMPARISON_FUNC_NOT_EQUAL;
			case Kld::CompareOp::GreaterOrEqual: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
			case Kld::CompareOp::AlwaysPass: return D3D12_COMPARISON_FUNC_ALWAYS;
		}
		return D3D12_COMPARISON_FUNC_ALWAYS;
	};
	const auto stencil = [](Kld::StencilOp value) {
		switch (value) {
			case Kld::StencilOp::Keep: return D3D12_STENCIL_OP_KEEP;
			case Kld::StencilOp::Zero: return D3D12_STENCIL_OP_ZERO;
			case Kld::StencilOp::Replace: return D3D12_STENCIL_OP_REPLACE;
			case Kld::StencilOp::IncrementClamp: return D3D12_STENCIL_OP_INCR_SAT;
			case Kld::StencilOp::DecrementClamp: return D3D12_STENCIL_OP_DECR_SAT;
			case Kld::StencilOp::Invert: return D3D12_STENCIL_OP_INVERT;
			case Kld::StencilOp::IncrementWrap: return D3D12_STENCIL_OP_INCR;
			case Kld::StencilOp::DecrementWrap: return D3D12_STENCIL_OP_DECR;
		}
		return D3D12_STENCIL_OP_KEEP;
	};
	const auto face = [&stencil, &compare](const Kld::StencilFaceState& state,
					      D3D12_DEPTH_STENCILOP_DESC& out) {
		out.StencilFailOp = stencil(state.failOp);
		out.StencilDepthFailOp = stencil(state.depthFailOp);
		out.StencilPassOp = stencil(state.passOp);
		out.StencilFunc = compare(state.compareOp);
	};
	D3D12_DEPTH_STENCIL_DESC& desc = drawState_.depthStencil;
	desc = {};
	desc.DepthEnable = op.depthTestEnabled ? TRUE : FALSE;
	desc.DepthWriteMask = op.depthWriteEnabled ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = compare(op.depthCompare);
	desc.StencilEnable = op.stencilTestEnabled ? TRUE : FALSE;
	desc.StencilReadMask = static_cast<UINT8>(op.front.compareMask & 0xFF);
	desc.StencilWriteMask = static_cast<UINT8>(op.front.writeMask & 0xFF);
	face(op.front, desc.FrontFace);
	face(op.back, desc.BackFace);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setRasterizerState(const Kld::OpSetRasterizerState& op)
{
	D3D12_RASTERIZER_DESC& desc = drawState_.rasterizer;
	desc = {};
	switch (op.cullMode) {
		case Kld::CullMode::NoCulling: desc.CullMode = D3D12_CULL_MODE_NONE; break;
		case Kld::CullMode::Front: desc.CullMode = D3D12_CULL_MODE_FRONT; break;
		case Kld::CullMode::Back: desc.CullMode = D3D12_CULL_MODE_BACK; break;
		case Kld::CullMode::FrontAndBack:
			return failUnsupported("D3D12 cannot cull both faces at once");
	}
	switch (op.polygonMode) {
		case Kld::PolygonMode::Fill: desc.FillMode = D3D12_FILL_MODE_SOLID; break;
		case Kld::PolygonMode::Line: desc.FillMode = D3D12_FILL_MODE_WIREFRAME; break;
		case Kld::PolygonMode::Point:
			return failUnsupported("D3D12 has no point polygon mode; use a point-list topology");
	}
	desc.FrontCounterClockwise = op.frontFace == Kld::FrontFace::CounterClockwise ? TRUE : FALSE;
	desc.DepthBias = op.depthBiasEnabled ? static_cast<INT>(op.depthBiasConstantFactor) : 0;
	desc.DepthBiasClamp = op.depthBiasEnabled ? op.depthBiasClamp : 0.0f;
	desc.SlopeScaledDepthBias = op.depthBiasEnabled ? op.depthBiasSlopeFactor : 0.0f;
	desc.DepthClipEnable = op.depthClampEnabled ? FALSE : TRUE;
	desc.MultisampleEnable = FALSE;
	desc.AntialiasedLineEnable = FALSE;
	desc.ForcedSampleCount = op.forcedSampleCount;
	switch (op.conservativeRaster) {
		case Kld::ConservativeRasterMode::Off:
			desc.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
			break;
		case Kld::ConservativeRasterMode::Overestimate:
			desc.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_ON;
			break;
		case Kld::ConservativeRasterMode::Underestimate:
			return failUnsupported("Direct3D's conservative rasterisation only overestimates");
	}
	if (op.shadingRate != Kld::ShadingRate::Default) {
		if (variableShadingRateTier_ == 0) {
			return failUnsupported("this device does not report variable-rate-shading "
					       "support (D3D12_FEATURE_D3D12_OPTIONS6)");
		}
		switch (op.shadingRate) {
			case Kld::ShadingRate::Default:
				shadingRate_ = static_cast<std::uint32_t>(modern::ShadingRate::Rate1x1);
				break;
			case Kld::ShadingRate::Rate1x1:
				shadingRate_ = static_cast<std::uint32_t>(modern::ShadingRate::Rate1x1);
				break;
			case Kld::ShadingRate::Rate1x2:
				shadingRate_ = static_cast<std::uint32_t>(modern::ShadingRate::Rate1x2);
				break;
			case Kld::ShadingRate::Rate2x1:
				shadingRate_ = static_cast<std::uint32_t>(modern::ShadingRate::Rate2x1);
				break;
			case Kld::ShadingRate::Rate2x2:
				shadingRate_ = static_cast<std::uint32_t>(modern::ShadingRate::Rate2x2);
				break;
			case Kld::ShadingRate::Rate4x4:
				if (!additionalShadingRates_) {
					return failUnsupported("this device does not report the "
							       "additional 4x4 shading rate "
							       "(D3D12_FEATURE_D3D12_OPTIONS6::"
							       "AdditionalShadingRatesSupported)");
				}
				shadingRate_ = static_cast<std::uint32_t>(modern::ShadingRate::Rate4x4);
				break;
		}
	} else {
		shadingRate_ = static_cast<std::uint32_t>(modern::ShadingRate::Rate1x1);
	}
	if (op.rasterizerOrderedViews && !rasterizerOrderedViews_) {
		return failUnsupported("this device does not report rasterizer-ordered-view support "
				       "(D3D12_FEATURE_D3D12_OPTIONS::ROVsSupported)");
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindFramebuffer(const Kld::OpBindFramebuffer& op)
{
	if (op.id != Kld::DefaultFramebuffer && framebuffer(op.id) == nullptr) {
		return failInvalidHandle("framebuffer", op.id);
	}
	if (op.id == Kld::DefaultFramebuffer && context_.isOffscreen()) {
		return failUnsupported("an offscreen context has no default framebuffer; bind an image "
				       "framebuffer instead");
	}
	Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	boundFramebuffer_ = op.id;
	// A D3D12 scissor rectangle has no "unset" value and an empty one clips everything, so binding
	// a target establishes a full-extent viewport and scissor; `SetViewport`/`SetScissor` narrow
	// them for the draws that follow.
	{
		std::uint32_t width = context_.isOffscreen() ? 1u : context_.width();
		std::uint32_t height = context_.isOffscreen() ? 1u : context_.height();
		if (op.id != Kld::DefaultFramebuffer) {
			if (const FramebufferObject* target = framebuffer(op.id)) {
				width = target->width;
				height = target->height;
			}
		}
		viewport_ = D3D12_VIEWPORT { 0.0f, 0.0f, static_cast<float>(width),
					     static_cast<float>(height), 0.0f, 1.0f };
		scissor_ = D3D12_RECT { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
		slot().list->RSSetViewports(1, &viewport_);
		slot().list->RSSetScissorRects(1, &scissor_);
	}
	return applyRenderTargets();
}

Kld::HalStatus CommandExecutor::applyRenderTargets()
{
	const Kld::HalStatus recording = ensureRecording();
	if (!recording.ok()) {
		return recording;
	}
	if (boundFramebuffer_ == Kld::DefaultFramebuffer) {
		const std::uint32_t index = context_.currentBackBufferIndex();
		ID3D12Resource* backBuffer = context_.backBuffer(index);
		if (backBuffer == nullptr) {
			return fail(Kld::HalStatusCode::InvalidResourceState, "the swap chain has no back buffer");
		}
		if (backBufferState_ != D3D12_RESOURCE_STATE_RENDER_TARGET) {
			D3D12_RESOURCE_BARRIER barrier {};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = backBuffer;
			barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			barrier.Transition.StateBefore = backBufferState_;
			barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
			slot().list->ResourceBarrier(1, &barrier);
			backBufferState_ = D3D12_RESOURCE_STATE_RENDER_TARGET;
		}
		const D3D12_CPU_DESCRIPTOR_HANDLE view = context_.renderTargetView(index);
		slot().list->OMSetRenderTargets(1, &view, FALSE, nullptr);
		return Kld::HalOk;
	}
	FramebufferObject* target = framebuffer(boundFramebuffer_);
	if (target == nullptr) {
		return failInvalidHandle("framebuffer", boundFramebuffer_);
	}
	for (Kld::HandleId imageId : target->colorImages) {
		if (imageId == 0) {
			continue;
		}
		TextureObject* attachment = image(imageId);
		if (attachment == nullptr) {
			continue;
		}
		const Kld::HalStatus transitioned = transitionTexture(
			*attachment, D3D12_RESOURCE_STATE_RENDER_TARGET);
		if (!transitioned.ok()) {
			return transitioned;
		}
	}
	if (target->depthImage != Kld::DefaultFramebuffer) {
		if (TextureObject* attachment = image(target->depthImage)) {
			const Kld::HalStatus transitioned = transitionTexture(
				*attachment, D3D12_RESOURCE_STATE_DEPTH_WRITE);
			if (!transitioned.ok()) {
				return transitioned;
			}
		}
	}
	const UINT count = static_cast<UINT>(target->colorViews.size());
	const bool hasDepth = target->depthView.ptr != 0;
	slot().list->OMSetRenderTargets(count, count == 0 ? nullptr : target->colorViews.data(), FALSE,
					hasDepth ? &target->depthView : nullptr);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::beginFrame(const Kld::OpBeginFrame& op)
{
	if (frameOpen_) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a frame is already open; end it before starting another");
	}
	frameOpen_ = true;
	++frameIndex_;
	return bindFramebuffer(Kld::OpBindFramebuffer { op.framebuffer });
}

Kld::HalStatus CommandExecutor::endFrame(const Kld::OpEndFrame& op)
{
	if (op.framebuffer != Kld::DefaultFramebuffer && boundFramebuffer_ != op.framebuffer) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "EndFrame does not match the framebuffer BeginFrame selected");
	}
	frameOpen_ = false;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::clearColorAttachment(const Kld::OpClearColorAttachment& op)
{
	if (op.colorAttachmentIndex >= capabilities_.maxColorAttachments) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "color attachment index exceeds the probed limit");
	}
	Kld::HalStatus status = bindFramebuffer(Kld::OpBindFramebuffer { op.framebuffer });
	if (!status.ok()) {
		return status;
	}
	if (op.framebuffer == Kld::DefaultFramebuffer) {
		if (op.colorAttachmentIndex != 0) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "the default framebuffer has one color attachment");
		}
		const D3D12_CPU_DESCRIPTOR_HANDLE view =
			context_.renderTargetView(context_.currentBackBufferIndex());
		slot().list->ClearRenderTargetView(view, op.color, 0, nullptr);
		return Kld::HalOk;
	}
	FramebufferObject* target = framebuffer(op.framebuffer);
	if (target == nullptr || op.colorAttachmentIndex >= target->colorViews.size()) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the framebuffer has no color attachment at that index");
	}
	slot().list->ClearRenderTargetView(target->colorViews[op.colorAttachmentIndex], op.color, 0,
					   nullptr);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::clearDepthStencilAttachment(
	const Kld::OpClearDepthStencilAttachment& op)
{
	Kld::HalStatus status = bindFramebuffer(Kld::OpBindFramebuffer { op.framebuffer });
	if (!status.ok()) {
		return status;
	}
	if (op.framebuffer == Kld::DefaultFramebuffer) {
		return failUnsupported("the default framebuffer has no depth/stencil attachment in this "
				       "backend; clear an image framebuffer's DSV instead");
	}
	FramebufferObject* target = framebuffer(op.framebuffer);
	if (target == nullptr || target->depthView.ptr == 0) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the framebuffer has no depth/stencil attachment");
	}
	D3D12_CLEAR_FLAGS flags = static_cast<D3D12_CLEAR_FLAGS>(0);
	if (op.clearDepth) {
		flags |= D3D12_CLEAR_FLAG_DEPTH;
	}
	if (op.clearStencil) {
		flags |= D3D12_CLEAR_FLAG_STENCIL;
	}
	slot().list->ClearDepthStencilView(target->depthView, flags, op.depth,
					   static_cast<UINT8>(op.stencil & 0xFF), 0, nullptr);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::present(const Kld::OpPresent& op)
{
	if (op.framebuffer != Kld::DefaultFramebuffer) {
		return failUnsupported("Present only supports the backend-owned default framebuffer");
	}
	if (frameOpen_) {
		frameOpen_ = false;
	}
	if (!context_.isOffscreen()) {
		const std::uint32_t index = context_.currentBackBufferIndex();
		ID3D12Resource* backBuffer = context_.backBuffer(index);
		if (backBuffer != nullptr && backBufferState_ != D3D12_RESOURCE_STATE_PRESENT) {
			const Kld::HalStatus status = ensureRecording();
			if (!status.ok()) {
				return status;
			}
			D3D12_RESOURCE_BARRIER barrier {};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = backBuffer;
			barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			barrier.Transition.StateBefore = backBufferState_;
			barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
			slot().list->ResourceBarrier(1, &barrier);
			backBufferState_ = D3D12_RESOURCE_STATE_PRESENT;
		}
	}
	const Kld::HalStatus submitted = submitCurrent(true);
	if (!submitted.ok()) {
		return submitted;
	}
	if (!context_.present()) {
		return fail(Kld::HalStatusCode::SwapchainLost, "IDXGISwapChain::Present failed");
	}
	// One frame in flight: the next frame reuses this slot, whose work already completed.
	frameSlot_ = (frameSlot_ + 1) % static_cast<std::uint32_t>(frames_.size());
	return Kld::HalOk;
}

// ─────────────────────────────────────────────────────────────────────────────
// Swapchain views, render passes, barriers
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::createSwapchain(const Kld::OpCreateSwapchain& op)
{
	if (op.id == Kld::DefaultSwapchain) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "DefaultSwapchain is reserved for the backend-owned path; use a nonzero id");
	}
	if (op.descriptor == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "CreateSwapchain requires a descriptor");
	}
	if (isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "swapchain handle is already in use");
	}
	const Kld::SwapchainDescriptor& descriptor = *op.descriptor;
	if (descriptor.colorFormat == Kld::TextureFormat::INVALID) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the swapchain descriptor needs a color format");
	}
	if (descriptor.nativeSurface != nullptr) {
		return failUnsupported("D3D12 presents through the context's own swap chain; pass a null "
				       "native surface");
	}
	for (std::uint32_t index = 0; index < descriptor.imageBindingCount; ++index) {
		const Kld::SwapchainImageBinding& binding = descriptor.imageBindings[index];
		if (binding.colorImage != 0 || binding.depthStencilImage != 0 || binding.framebuffer != 0) {
			return failUnsupported("D3D12 owns its back buffers; leave the swapchain image "
					       "bindings zero");
		}
	}
	SwapchainObject object;
	object.width = descriptor.width != 0 ? descriptor.width
					 : static_cast<std::uint16_t>(context_.width());
	object.height = descriptor.height != 0 ? descriptor.height
					  : static_cast<std::uint16_t>(context_.height());
	if (object.width == 0 || object.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the swapchain extent is zero");
	}
	object.presentMode = descriptor.presentMode;
	swapchains_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroySwapchain(const Kld::OpDestroySwapchain& op)
{
	if (op.id == Kld::DefaultSwapchain) {
		return Kld::HalOk;
	}
	const auto found = swapchains_.find(op.id);
	if (found == swapchains_.end()) {
		return failInvalidHandle("swapchain", op.id);
	}
	swapchains_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resizeSwapchain(const Kld::OpResizeSwapchain& op)
{
	if (op.id == Kld::DefaultSwapchain) {
		if (op.width != 0 && op.height != 0) {
			const Kld::HalStatus waited = submitCurrent(true);
			if (!waited.ok()) {
				return waited;
			}
			if (!context_.resize(op.width, op.height)) {
				return fail(Kld::HalStatusCode::SwapchainLost,
					    "IDXGISwapChain::ResizeBuffers failed");
			}
			backBufferState_ = D3D12_RESOURCE_STATE_COMMON;
		}
		return Kld::HalOk;
	}
	const auto found = swapchains_.find(op.id);
	if (found == swapchains_.end()) {
		return failInvalidHandle("swapchain", op.id);
	}
	for (std::uint32_t index = 0; index < op.imageBindingCount; ++index) {
		const Kld::SwapchainImageBinding& binding = op.imageBindings[index];
		if (binding.colorImage != 0 || binding.depthStencilImage != 0
		    || binding.framebuffer != 0) {
			return failUnsupported("D3D12 owns its back buffers; leave the swapchain image "
					       "bindings zero");
		}
	}
	// An explicit D3D12 swapchain is a validated view of the context's own DXGI swap chain, so
	// resizing it resizes the real drawable and recreates the back-buffer views.
	if (op.width != 0 && op.height != 0) {
		const Kld::HalStatus waited = submitCurrent(true);
		if (!waited.ok()) {
			return waited;
		}
		if (!context_.resize(op.width, op.height)) {
			return fail(Kld::HalStatusCode::SwapchainLost,
				    "IDXGISwapChain::ResizeBuffers failed");
		}
		backBufferState_ = D3D12_RESOURCE_STATE_COMMON;
	}
	if (op.width != 0) {
		found->second.width = op.width;
	}
	if (op.height != 0) {
		found->second.height = op.height;
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::acquireSwapchainImage(const Kld::OpAcquireSwapchainImage& op)
{
	if (op.swapchain != Kld::DefaultSwapchain) {
		const auto found = swapchains_.find(op.swapchain);
		if (found == swapchains_.end()) {
			return failInvalidHandle("swapchain", op.swapchain);
		}
		found->second.acquired = true;
	}
	if (op.callback != nullptr) {
		const Kld::SwapchainAcquireInfo info { op.swapchain, Kld::SwapchainStatus::Ready, 0, 0, 0,
						       Kld::DefaultFramebuffer };
		op.callback(&info, op.userData);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::presentSwapchain(const Kld::OpPresentSwapchain& op)
{
	if (op.swapchain == Kld::DefaultSwapchain) {
		return present(Kld::OpPresent { Kld::DefaultFramebuffer });
	}
	const auto found = swapchains_.find(op.swapchain);
	if (found == swapchains_.end()) {
		return failInvalidHandle("swapchain", op.swapchain);
	}
	if (!found->second.acquired) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "PresentSwapchain needs an acquired image (AcquireSwapchainImage)");
	}
	if (op.imageIndex != 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "D3D12 exposes one presentable image per acquire, so the index must be 0");
	}
	found->second.acquired = false;
	return present(Kld::OpPresent { Kld::DefaultFramebuffer });
}

Kld::HalStatus CommandExecutor::beginRenderPass(const Kld::OpBeginRenderPass& op)
{
	const Kld::RenderPassDescriptor* descriptor = op.descriptor;
	if (descriptor == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "BeginRenderPass requires a descriptor");
	}
	const Kld::HalStatus bound = bindFramebuffer(Kld::OpBindFramebuffer { descriptor->framebuffer });
	if (!bound.ok()) {
		return bound;
	}
	for (std::uint32_t index = 0; index < descriptor->colorAttachmentCount; ++index) {
		const Kld::RenderPassColorAttachment& attachment = descriptor->colorAttachments[index];
		if (attachment.loadOp != Kld::AttachmentLoadOp::Clear) {
			continue;
		}
		Kld::OpClearColorAttachment clear {};
		clear.framebuffer = descriptor->framebuffer;
		clear.colorAttachmentIndex = attachment.colorAttachmentIndex;
		for (int channel = 0; channel < 4; ++channel) {
			clear.color[channel] = attachment.clearColor[channel];
		}
		const Kld::HalStatus cleared = clearColorAttachment(clear);
		if (!cleared.ok()) {
			return cleared;
		}
	}
	const Kld::RenderPassDepthStencilAttachment& depthStencil = descriptor->depthStencilAttachment;
	if (depthStencil.enabled) {
		const bool clearDepth = depthStencil.depthLoadOp == Kld::AttachmentLoadOp::Clear;
		const bool clearStencil = depthStencil.stencilLoadOp == Kld::AttachmentLoadOp::Clear;
		if (clearDepth || clearStencil) {
			Kld::OpClearDepthStencilAttachment clear {};
			clear.framebuffer = descriptor->framebuffer;
			clear.clearDepth = clearDepth;
			clear.clearStencil = clearStencil;
			clear.depth = depthStencil.clearDepth;
			clear.stencil = depthStencil.clearStencil;
			const Kld::HalStatus cleared = clearDepthStencilAttachment(clear);
			if (!cleared.ok()) {
				return cleared;
			}
		}
	}
	// The subpass list is copied now: `NextSubpass` needs it for as long as the pass is open.
	passPlan_.begin(*descriptor);
	if (passPlan_.hasSubpasses()) {
		const Kld::HalStatus applied = applySubpassRenderTargets();
		if (!applied.ok()) {
			return applied;
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::endRenderPass(const Kld::OpEndRenderPass&)
{
	if (passPlan_.hasSubpasses()) {
		passPlan_.reset();
		return applyRenderTargets();
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::nextSubpass(const Kld::OpNextSubpass&)
{
	if (!passPlan_.next()) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "NextSubpass beyond the render pass's subpass list");
	}
	return applySubpassRenderTargets();
}

Kld::HalStatus CommandExecutor::applySubpassRenderTargets()
{
	FramebufferObject* target = boundFramebuffer_ == Kld::DefaultFramebuffer
		? nullptr : framebuffer(boundFramebuffer_);
	if (target == nullptr) {
		return applyRenderTargets();
	}
	const std::span<const std::uint32_t> colors = passPlan_.colorAttachmentIndices();
	std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> views;
	views.reserve(colors.size());
	for (const std::uint32_t index : colors) {
		if (index < target->colorViews.size()) {
			views.push_back(target->colorViews[index]);
		}
	}
	const bool hasDepth = passPlan_.usesDepthStencil() && target->depthView.ptr != 0;
	slot().list->OMSetRenderTargets(static_cast<UINT>(views.size()),
			views.empty() ? nullptr : views.data(), FALSE,
			hasDepth ? &target->depthView : nullptr);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::transitionResource(const Kld::OpTransitionResource& op)
{
	switch (op.kind) {
		case Kld::ResourceKind::Buffer: {
			BufferObject* object = buffer(op.id);
			if (object == nullptr) {
				return failInvalidHandle("buffer", op.id);
			}
			// The HAL's coarse states are a *hint*: the executor already inserts the barriers its
			// own commands need, so an explicit transition only has to be validated.
			(void)object;
			return Kld::HalOk;
		}
		case Kld::ResourceKind::Texture:
			if (texture(op.id) == nullptr) {
				return failInvalidHandle("texture", op.id);
			}
			return Kld::HalOk;
		case Kld::ResourceKind::Image:
			if (image(op.id) == nullptr) {
				return failInvalidHandle("image", op.id);
			}
			return Kld::HalOk;
		case Kld::ResourceKind::Framebuffer:
			if (op.id != Kld::DefaultFramebuffer && framebuffer(op.id) == nullptr) {
				return failInvalidHandle("framebuffer", op.id);
			}
			return Kld::HalOk;
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bufferBarrier(const Kld::OpBufferBarrier& op)
{
	if (buffer(op.buffer) == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	// An explicit barrier only names stages and accesses, which D3D12 derives from the states the
	// executor already tracks; there is nothing to emit without a state change.
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::imageBarrier(const Kld::OpImageBarrier& op)
{
	TextureObject* object = image(op.image);
	if (object == nullptr) {
		object = texture(op.image);
	}
	if (object == nullptr) {
		return failInvalidHandle("image", op.image);
	}
	const bool touchesUav = op.oldState == Kld::ResourceState::ShaderWrite
		|| op.oldState == Kld::ResourceState::ShaderReadWrite
		|| op.newState == Kld::ResourceState::ShaderWrite
		|| op.newState == Kld::ResourceState::ShaderReadWrite;
	if (touchesUav && !object->storage) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			"the image was not created with STORAGE usage");
	}
	Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	// A UAV barrier orders a UAV write against the next UAV or shader read of the same
	// resource. Direct3D 12 does not infer it the way Direct3D 11 does, and a state transition
	// into or out of UNORDERED_ACCESS does not cover a UAV-to-UAV dependency on its own. The
	// barrier is emitted only for an image that actually takes part in a UAV access, so an
	// ordinary attachment-to-sampled transition still costs one transition barrier.
	if (touchesUav && object->resource != nullptr) {
		D3D12_RESOURCE_BARRIER barrier {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
		barrier.UAV.pResource = object->resource;
		slot().list->ResourceBarrier(1, &barrier);
	}
	return transitionTexture(*object, d3d12ResourceState(op.newState));
}

// ─────────────────────────────────────────────────────────────────────────────
// Fences and queries
// ─────────────────────────────────────────────────────────────────────────────

Kld::HalStatus CommandExecutor::createFence(const Kld::OpCreateFence& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "fence handle is zero or already in use");
	}
	FenceObject object;
	object.value = op.initialValue;
	if (FAILED(context_.device()->CreateFence(op.initialValue, D3D12_FENCE_FLAG_NONE,
						 IID_PPV_ARGS(&object.fence)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateFence failed");
	}
	fences_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyFence(const Kld::OpDestroyFence& op)
{
	const auto found = fences_.find(op.id);
	if (found == fences_.end()) {
		return failInvalidHandle("fence", op.id);
	}
	retire(found->second.fence);
	fences_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::signalFence(const Kld::OpSignalFence& op)
{
	FenceObject* target = fence(op.id);
	if (target == nullptr) {
		return failInvalidHandle("fence", op.id);
	}
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	// Execute what is recorded first, then signal from the queue: the signal is ordered after the
	// lists this call submitted, and `ID3D12GraphicsCommandList::Signal` is not available in every
	// header set this backend compiles against.
	const Kld::HalStatus submitted = submitCurrent(false);
	if (!submitted.ok()) {
		return submitted;
	}
	if (FAILED(context_.commandQueue()->Signal(target->fence, op.value))) {
		return fail(Kld::HalStatusCode::BackendError, "CommandQueue::Signal failed");
	}
	target->value = op.value;
	target->signalled = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::waitFence(const Kld::OpWaitFence& op)
{
	FenceObject* target = fence(op.id);
	if (target == nullptr) {
		return failInvalidHandle("fence", op.id);
	}
	if (!target->signalled) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "WaitFence needs a value that was signalled before it");
	}
	// Submit what is recorded so the signal is actually in flight, then block on it.
	const Kld::HalStatus submitted = submitCurrent(false);
	if (!submitted.ok()) {
		return submitted;
	}
	// Polling, for the same reason `waitForSlot` polls: the event object is not ours to signal.
	for (int spin = 0; target->fence->GetCompletedValue() < op.value; ++spin) {
		if (spin > 5000) {
			return fail(Kld::HalStatusCode::BackendError, "timed out waiting for the fence (5 s)");
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createQueryPool(const Kld::OpCreateQueryPool& op)
{
	if (op.queryCount == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a query pool needs at least one slot");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "query pool handle is zero or already in use");
	}
	D3D12_QUERY_HEAP_TYPE heapType = D3D12_QUERY_HEAP_TYPE_OCCLUSION;
	switch (op.type) {
		case Kld::QueryType::Timestamp: heapType = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; break;
		case Kld::QueryType::Occlusion: heapType = D3D12_QUERY_HEAP_TYPE_OCCLUSION; break;
		case Kld::QueryType::TransformFeedbackPrimitives:
			heapType = D3D12_QUERY_HEAP_TYPE_SO_STATISTICS;
			break;
	}
	QueryPoolObject object;
	object.type = op.type;
	object.count = op.queryCount;
	D3D12_QUERY_HEAP_DESC heapDesc {};
	heapDesc.Type = heapType;
	heapDesc.Count = op.queryCount;
	if (FAILED(context_.device()->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&object.heap)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateQueryHeap failed");
	}
	// Stream-out statistics resolve two 64-bit values per slot, everything else one.
	const std::uint64_t stride = op.type == Kld::QueryType::TransformFeedbackPrimitives ? 16ull
									     : 8ull;
	D3D12_HEAP_PROPERTIES readbackHeap = heapProperties(D3D12_HEAP_TYPE_READBACK);
	D3D12_RESOURCE_DESC readbackDesc = bufferDescription(stride * op.queryCount);
	if (FAILED(context_.device()->CreateCommittedResource(
			&readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
			D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&object.readback)))) {
		release(object.heap);
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(query) failed");
	}
	queryPools_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyQueryPool(const Kld::OpDestroyQueryPool& op)
{
	const auto found = queryPools_.find(op.id);
	if (found == queryPools_.end()) {
		return failInvalidHandle("query pool", op.id);
	}
	retire(found->second.readback);
	retire(found->second.heap);
	queryPools_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resetQueryPool(const Kld::OpResetQueryPool& op)
{
	QueryPoolObject* pool = queryPool(op.id);
	if (pool == nullptr) {
		return failInvalidHandle("query pool", op.id);
	}
	if (op.firstQuery > pool->count || op.queryCount > pool->count - op.firstQuery) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query range is outside the pool");
	}
	// A D3D12 query is reset by `BeginQuery`; there is no separate reset entry point.
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::beginQuery(const Kld::OpBeginQuery& op)
{
	QueryPoolObject* pool = queryPool(op.id);
	if (pool == nullptr) {
		return failInvalidHandle("query pool", op.id);
	}
	if (pool->type == Kld::QueryType::Timestamp) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "timestamps are written by WriteTimestamp, not by BeginQuery");
	}
	if (op.query >= pool->count) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query index is outside the pool");
	}
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	slot().list->BeginQuery(pool->heap,
				pool->type == Kld::QueryType::TransformFeedbackPrimitives
					? D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0
					: D3D12_QUERY_TYPE_OCCLUSION,
				op.query);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::endQuery(const Kld::OpEndQuery& op)
{
	QueryPoolObject* pool = queryPool(op.id);
	if (pool == nullptr) {
		return failInvalidHandle("query pool", op.id);
	}
	if (pool->type == Kld::QueryType::Timestamp) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "timestamps are written by WriteTimestamp, not by EndQuery");
	}
	if (op.query >= pool->count) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query index is outside the pool");
	}
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	slot().list->EndQuery(pool->heap,
			      pool->type == Kld::QueryType::TransformFeedbackPrimitives
				      ? D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0
				      : D3D12_QUERY_TYPE_OCCLUSION,
			      op.query);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::writeTimestamp(const Kld::OpWriteTimestamp& op)
{
	QueryPoolObject* pool = queryPool(op.id);
	if (pool == nullptr || pool->type != Kld::QueryType::Timestamp) {
		return failInvalidHandle("timestamp query pool", op.id);
	}
	if (op.query >= pool->count) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query index is outside the pool");
	}
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	slot().list->EndQuery(pool->heap, D3D12_QUERY_TYPE_TIMESTAMP, op.query);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::readQueryResults(const Kld::OpReadQueryResults& op)
{
	QueryPoolObject* pool = queryPool(op.queryPool);
	if (pool == nullptr) {
		return failInvalidHandle("query pool", op.queryPool);
	}
	if (op.callback == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "ReadQueryResults needs a callback");
	}
	if (op.queryCount == 0 || op.firstQuery > pool->count
	    || op.queryCount > pool->count - op.firstQuery) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query range is outside the pool");
	}
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	const D3D12_QUERY_TYPE queryType = pool->type == Kld::QueryType::Timestamp
		? D3D12_QUERY_TYPE_TIMESTAMP
		: pool->type == Kld::QueryType::TransformFeedbackPrimitives
			? D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0
			: D3D12_QUERY_TYPE_OCCLUSION;
	const std::uint64_t stride = pool->type == Kld::QueryType::TransformFeedbackPrimitives ? 16ull
									      : 8ull;
	slot().list->ResolveQueryData(pool->heap, queryType, op.firstQuery, op.queryCount,
				      pool->readback, 0);
	const Kld::HalStatus submitted = submitCurrent(true);
	if (!submitted.ok()) {
		return submitted;
	}
	void* mapped = nullptr;
	const D3D12_RANGE range { 0, static_cast<SIZE_T>(stride * op.queryCount) };
	if (FAILED(pool->readback->Map(0, &range, &mapped)) || mapped == nullptr) {
		return fail(Kld::HalStatusCode::BackendError, "Map(query readback) failed");
	}
	std::vector<std::uint64_t> values(op.queryCount, 0);
	const auto* raw = static_cast<const std::uint64_t*>(mapped);
	for (std::uint32_t index = 0; index < op.queryCount; ++index) {
		values[index] = raw[static_cast<std::size_t>(index) * (stride / 8u)];
	}
	const D3D12_RANGE written { 0, 0 };
	pool->readback->Unmap(0, &written);
	op.callback(values.data(), op.queryCount, op.userData);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugLabelBegin(const Kld::OpDebugLabelBegin& op)
{
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	// `supportsDebugLabels` is false for this backend, but the marker is cheap and a debugger
	// attached through PIX reads it, so it is emitted rather than dropped.
	wchar_t wide[128] = {};
	if (op.name != nullptr) {
		for (int index = 0; index < 127 && op.name[index] != 0; ++index) {
			wide[index] = static_cast<wchar_t>(op.name[index]);
		}
	}
	slot().list->BeginEvent(0, wide, 0);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugLabelEnd(const Kld::OpDebugLabelEnd&)
{
	if (!recording_) {
		return Kld::HalOk;
	}
	slot().list->EndEvent();
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugMarker(const Kld::OpDebugMarker& op)
{
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	wchar_t wide[128] = {};
	if (op.name != nullptr) {
		for (int index = 0; index < 127 && op.name[index] != 0; ++index) {
			wide[index] = static_cast<wchar_t>(op.name[index]);
		}
	}
	slot().list->SetMarker(0, wide, 0);
	return Kld::HalOk;
}

// ─────────────────────────────────────────────────────────────────────────────
// Transfers and readback
// ─────────────────────────────────────────────────────────────────────────────

namespace {

/** @brief A placed-footprint copy location for a buffer region. */
D3D12_TEXTURE_COPY_LOCATION bufferCopyLocation(ID3D12Resource* resource, DXGI_FORMAT format,
					       std::uint32_t width, std::uint32_t height,
					       std::uint32_t depth, std::uint64_t offset,
					       std::uint32_t rowPitch) noexcept
{
	D3D12_TEXTURE_COPY_LOCATION location {};
	location.pResource = resource;
	location.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
	location.PlacedFootprint.Offset = offset;
	location.PlacedFootprint.Footprint.Format = format;
	location.PlacedFootprint.Footprint.Width = width;
	location.PlacedFootprint.Footprint.Height = height;
	location.PlacedFootprint.Footprint.Depth = depth;
	location.PlacedFootprint.Footprint.RowPitch = rowPitch;
	return location;
}

/** @brief A subresource copy location for a texture. */
D3D12_TEXTURE_COPY_LOCATION textureCopyLocation(ID3D12Resource* resource,
						std::uint32_t subresource) noexcept
{
	D3D12_TEXTURE_COPY_LOCATION location {};
	location.pResource = resource;
	location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	location.SubresourceIndex = subresource;
	return location;
}

} // namespace

Kld::HalStatus CommandExecutor::copyBuffer(const Kld::OpCopyBuffer& op)
{
	BufferObject* source = buffer(op.source);
	if (source == nullptr) {
		return failInvalidHandle("buffer", op.source);
	}
	BufferObject* destination = buffer(op.destination);
	if (destination == nullptr) {
		return failInvalidHandle("buffer", op.destination);
	}
	if (op.sourceOffset > source->size || op.size > source->size - op.sourceOffset
	    || op.destinationOffset > destination->size
	    || op.size > destination->size - op.destinationOffset) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the copy range is outside a buffer");
	}
	if (op.size == 0) {
		return Kld::HalOk;
	}
	Kld::HalStatus status = transitionBuffer(*source, D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (!status.ok()) {
		return status;
	}
	status = transitionBuffer(*destination, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		return status;
	}
	slot().list->CopyBufferRegion(destination->resource, op.destinationOffset, source->resource,
				      op.sourceOffset, op.size);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::copyBufferToImage2D(const Kld::OpCopyBufferToImage2D& op)
{
	BufferObject* source = buffer(op.sourceBuffer);
	if (source == nullptr) {
		return failInvalidHandle("buffer", op.sourceBuffer);
	}
	TextureObject* destination = image(op.destinationImage);
	if (destination == nullptr) {
		return failInvalidHandle("image", op.destinationImage);
	}
	// A placed footprint's row pitch has to be 256-byte aligned; a smaller or odd pitch is
	// refused instead of being silently rounded, which would shear the image.
	if ((op.bufferRowPitch % 256u) != 0) {
		return failUnsupported("a D3D12 buffer-to-image copy needs a 256-byte aligned row pitch; "
				       "stage the upload instead");
	}
	Kld::HalStatus status = transitionBuffer(*source, D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (!status.ok()) {
		return status;
	}
	status = transitionTexture(*destination, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		return status;
	}
	const std::uint32_t subresource = static_cast<std::uint32_t>(op.mipLevel)
		+ destination->levels * static_cast<std::uint32_t>(op.layer);
	D3D12_TEXTURE_COPY_LOCATION destinationLocation = textureCopyLocation(destination->resource,
									  subresource);
	D3D12_BOX region { op.x, op.y, 0, static_cast<UINT>(op.x + op.width),
			   static_cast<UINT>(op.y + op.height), 1 };
	const D3D12_TEXTURE_COPY_LOCATION sourceLocation = bufferCopyLocation(
		source->resource, destination->format, op.width, op.height, 1, op.bufferOffset,
		op.bufferRowPitch);
	slot().list->CopyTextureRegion(&destinationLocation, op.x, op.y, 0, &sourceLocation, &region);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::copyImage2DToBuffer(const Kld::OpCopyImage2DToBuffer& op)
{
	TextureObject* source = image(op.sourceImage);
	if (source == nullptr) {
		return failInvalidHandle("image", op.sourceImage);
	}
	BufferObject* destination = buffer(op.destinationBuffer);
	if (destination == nullptr) {
		return failInvalidHandle("buffer", op.destinationBuffer);
	}
	if ((op.bufferRowPitch % 256u) != 0) {
		return failUnsupported("a D3D12 image-to-buffer copy needs a 256-byte aligned row pitch");
	}
	Kld::HalStatus status = transitionTexture(*source, D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (!status.ok()) {
		return status;
	}
	status = transitionBuffer(*destination, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		return status;
	}
	const std::uint32_t subresource = static_cast<std::uint32_t>(op.mipLevel)
		+ source->levels * static_cast<std::uint32_t>(op.layer);
	D3D12_TEXTURE_COPY_LOCATION sourceLocation = textureCopyLocation(source->resource,
									subresource);
	D3D12_BOX region { op.x, op.y, 0, static_cast<UINT>(op.x + op.width),
			   static_cast<UINT>(op.y + op.height), 1 };
	const D3D12_TEXTURE_COPY_LOCATION destinationLocation = bufferCopyLocation(
		destination->resource, source->format, op.width, op.height, 1, op.bufferOffset,
		op.bufferRowPitch);
	slot().list->CopyTextureRegion(&destinationLocation, 0, 0, 0, &sourceLocation, &region);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::copyImage2D(const Kld::OpCopyImage2D& op)
{
	TextureObject* source = image(op.sourceImage);
	if (source == nullptr) {
		return failInvalidHandle("image", op.sourceImage);
	}
	TextureObject* destination = image(op.destinationImage);
	if (destination == nullptr) {
		return failInvalidHandle("image", op.destinationImage);
	}
	if (source->format != destination->format) {
		return failUnsupported("CopyTextureRegion needs matching formats; use a shader pass");
	}
	Kld::HalStatus status = transitionTexture(*source, D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (!status.ok()) {
		return status;
	}
	status = transitionTexture(*destination, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		return status;
	}
	const std::uint32_t sourceSubresource = static_cast<std::uint32_t>(op.sourceMipLevel)
		+ source->levels * static_cast<std::uint32_t>(op.sourceLayer);
	const std::uint32_t destinationSubresource =
		static_cast<std::uint32_t>(op.destinationMipLevel)
		+ destination->levels * static_cast<std::uint32_t>(op.destinationLayer);
	D3D12_TEXTURE_COPY_LOCATION sourceLocation = textureCopyLocation(source->resource,
									sourceSubresource);
	D3D12_TEXTURE_COPY_LOCATION destinationLocation =
		textureCopyLocation(destination->resource, destinationSubresource);
	D3D12_BOX region { op.sourceX, op.sourceY, 0, static_cast<UINT>(op.sourceX + op.width),
			   static_cast<UINT>(op.sourceY + op.height), 1 };
	slot().list->CopyTextureRegion(&destinationLocation, op.destinationX, op.destinationY, 0,
				       &sourceLocation, &region);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::readbackTexture(const TextureObject& object, std::uint8_t mipLevel,
					       std::uint16_t layer, std::uint16_t x, std::uint16_t y,
					       std::uint16_t width, std::uint16_t height, void* destination,
					       std::uint32_t destinationSize, std::uint32_t* rowPitch)
{
	if (object.samples > 1) {
		return failUnsupported("a multisampled resource has to be resolved before it can be read");
	}
	if (object.depthTarget) {
		return failUnsupported("D3D12 depth/stencil readback needs a format conversion pass");
	}
	D3D12_RESOURCE_DESC desc = abi::resourceDescription(object.resource);
	const std::uint32_t subresource = static_cast<std::uint32_t>(mipLevel)
		+ object.levels * static_cast<std::uint32_t>(layer);
	D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout {};
	UINT rows = 0;
	UINT64 rowSize = 0;
	UINT64 total = 0;
	context_.device()->GetCopyableFootprints(&desc, subresource, 1, 0, &layout, &rows, &rowSize,
						 &total);
	D3D12_HEAP_PROPERTIES readbackHeap = heapProperties(D3D12_HEAP_TYPE_READBACK);
	D3D12_RESOURCE_DESC readbackDesc = bufferDescription(total);
	ID3D12Resource* buffer = nullptr;
	if (FAILED(context_.device()->CreateCommittedResource(&readbackHeap, D3D12_HEAP_FLAG_NONE,
							 &readbackDesc, D3D12_RESOURCE_STATE_COPY_DEST,
							 nullptr, IID_PPV_ARGS(&buffer)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(readback) failed");
	}
	Kld::HalStatus status = transitionTexture(const_cast<TextureObject&>(object),
						  D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (status.ok()) {
		const D3D12_TEXTURE_COPY_LOCATION destinationLocation = bufferCopyLocation(
			buffer, object.format, layout.Footprint.Width, layout.Footprint.Height, 1,
			layout.Offset, layout.Footprint.RowPitch);
		D3D12_TEXTURE_COPY_LOCATION sourceLocation = textureCopyLocation(
			object.resource, subresource);
		const D3D12_BOX region { x, y, 0, static_cast<UINT>(x + width),
					 static_cast<UINT>(y + height), 1 };
		slot().list->CopyTextureRegion(&destinationLocation, 0, 0, 0, &sourceLocation, &region);
		status = submitCurrent(true);
	}
	if (status.ok()) {
		void* mapped = nullptr;
		const D3D12_RANGE range { 0, static_cast<SIZE_T>(total) };
		if (FAILED(buffer->Map(0, &range, &mapped)) || mapped == nullptr) {
			status = fail(Kld::HalStatusCode::BackendError, "Map(readback) failed");
		} else {
			const std::uint32_t bytesPerRow = static_cast<std::uint32_t>(width) * 4u;
			if (rowPitch != nullptr) {
				*rowPitch = bytesPerRow;
			}
			if (static_cast<std::uint64_t>(bytesPerRow) * height > destinationSize) {
				status = fail(Kld::HalStatusCode::InvalidCommand,
					      "the readback destination is too small for the region");
			} else {
				auto* out = static_cast<std::uint8_t*>(destination);
				const auto* base = static_cast<const std::uint8_t*>(mapped);
				for (std::uint32_t row = 0; row < height; ++row) {
					std::memcpy(out + static_cast<std::size_t>(row) * bytesPerRow,
						    base + layout.Offset
							    + static_cast<std::size_t>(row) * layout.Footprint.RowPitch,
						    bytesPerRow);
				}
			}
			const D3D12_RANGE written { 0, 0 };
			buffer->Unmap(0, &written);
		}
	}
	release(buffer);
	return status;
}

Kld::HalStatus CommandExecutor::readBuffer(const Kld::OpReadBuffer& op)
{
	BufferObject* source = buffer(op.buffer);
	if (source == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	if (op.callback == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "ReadBuffer needs a callback");
	}
	if (op.offset > source->size || op.size > source->size - op.offset) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the readback range is outside the buffer");
	}
	D3D12_HEAP_PROPERTIES readbackHeap = heapProperties(D3D12_HEAP_TYPE_READBACK);
	D3D12_RESOURCE_DESC readbackDesc = bufferDescription(op.size);
	ID3D12Resource* staging = nullptr;
	if (FAILED(context_.device()->CreateCommittedResource(&readbackHeap, D3D12_HEAP_FLAG_NONE,
							 &readbackDesc, D3D12_RESOURCE_STATE_COPY_DEST,
							 nullptr, IID_PPV_ARGS(&staging)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(readback) failed");
	}
	Kld::HalStatus status = transitionBuffer(*source, D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (status.ok()) {
		slot().list->CopyBufferRegion(staging, 0, source->resource, op.offset, op.size);
		status = submitCurrent(true);
	}
	if (status.ok()) {
		void* mapped = nullptr;
		const D3D12_RANGE range { 0, op.size };
		if (FAILED(staging->Map(0, &range, &mapped)) || mapped == nullptr) {
			status = fail(Kld::HalStatusCode::BackendError, "Map(readback) failed");
		} else {
			op.callback(mapped, op.size, op.userData);
			const D3D12_RANGE written { 0, 0 };
			staging->Unmap(0, &written);
		}
	}
	release(staging);
	return status;
}

Kld::HalStatus CommandExecutor::readImage2D(const Kld::OpReadImage2D& op)
{
	TextureObject* source = image(op.image);
	if (source == nullptr) {
		return failInvalidHandle("image", op.image);
	}
	if (op.callback == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "ReadImage2D needs a callback");
	}
	std::vector<std::uint8_t> pixels(static_cast<std::size_t>(op.width) * op.height * 4u);
	std::uint32_t rowPitch = 0;
	const Kld::HalStatus status = readbackTexture(*source, op.mipLevel, op.layer, op.x, op.y,
						      op.width, op.height, pixels.data(),
						      static_cast<std::uint32_t>(pixels.size()), &rowPitch);
	if (!status.ok()) {
		return status;
	}
	op.callback(pixels.data(), static_cast<std::uint32_t>(pixels.size()), op.width, op.height,
		    rowPitch, op.userData);
	return Kld::HalOk;
}

}
