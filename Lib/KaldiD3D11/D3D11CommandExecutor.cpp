/**
 * @file D3D11CommandExecutor.cpp
 * @brief Core of the Direct3D 11 executor: lifetime, dispatch, state, frames, queries, transfers.
 *
 * Resource handlers live in `D3D11ExecutorResources.cpp` and pipeline/draw handlers in
 * `D3D11ExecutorPipelines.cpp`; the dispatch itself lives here because the computed-goto
 * structure needs every handler label in one function.
 */
#include "D3D11CommandExecutor.hpp"
#include <Kaldi/KldDispatch.hpp>
#include <algorithm>
#include <cstring>
#include <utility>

namespace D3D11 {

namespace {

/** @brief Maps a handler call onto one dispatch arm, aborting on failure. */
#define KALDI_D3D_HANDLER_PAYLOAD(Name, payload, handler) \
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

/** @brief Maps a handler whose payload member is named after the opcode. */
#define KALDI_D3D_HANDLER(Name, handler) KALDI_D3D_HANDLER_PAYLOAD(Name, op##Name, handler)

/** @brief Releases a COM pointer and nulls it. */
template <typename T>
void release(T*& object) noexcept
{
	if (object != nullptr) {
		object->Release();
		object = nullptr;
	}
}

} // namespace

CommandExecutor::CommandExecutor(Context& context, const Kld::HalCapabilities& capabilities)
	: context_(context)
	, capabilities_(capabilities)
{
	featureLevel_ = context_.device() != nullptr ? context_.device()->GetFeatureLevel()
						      : D3D_FEATURE_LEVEL_11_0;
	// The versioned device interfaces carry the state fields the base headers lack: 11.1 adds
	// constant-buffer offsetting and ForcedSampleCount, 11.3 conservative rasterisation.
	if (context_.device() != nullptr) {
		context_.deviceContext()->QueryInterface(__uuidof(ID3D11DeviceContext1),
							 reinterpret_cast<void**>(&context1_));
		context_.device()->QueryInterface(__uuidof(ID3D11Device1),
						  reinterpret_cast<void**>(&device1_));
		context_.device()->QueryInterface(__uuidof(ID3D11Device3),
						  reinterpret_cast<void**>(&device3_));
	}
	// `tiledResourcesSupported_` stays false on purpose: the executor has no tile-mapping path
	// (`BindTile` says so), so nothing would consume a probed capability. Probing it would only
	// make the report claim something the commands cannot deliver.
	tiledResourcesSupported_ = false;
	vertexBindings_.resize(std::max<std::uint32_t>(capabilities_.maxVertexBuffers, 16));
}

CommandExecutor::~CommandExecutor()
{
	releaseAll();
}

void CommandExecutor::releaseAll() noexcept
{
	release(streamOutputBuffer_);
	release(device3_);
	release(device1_);
	release(context1_);
	for (auto& entry : buffers_) {
		release(entry.second.buffer);
	}
	for (auto& entry : textures_) {
		releaseTexture(entry.second);
	}
	for (auto& entry : images_) {
		releaseTexture(entry.second);
	}
	for (auto& entry : samplers_) {
		release(entry.second.state);
	}
	// A framebuffer holds views owned by its images; releasing them here would double-release.
	for (auto& entry : framebuffers_) {
		entry.second.renderTargets.clear();
		entry.second.depthStencil = nullptr;
	}
	for (auto& entry : pipelines_) {
		releasePipeline(entry.second);
	}
	for (auto& entry : computePipelines_) {
		releasePipeline(entry.second);
	}
	for (auto& entry : fences_) {
		release(entry.second.query);
	}
	for (auto& entry : queryPools_) {
		for (ID3D11Query*& query : entry.second.queries) {
			release(query);
		}
		release(entry.second.disjoint);
	}
	for (auto& entry : states_.blend) {
		release(entry.second);
	}
	for (auto& entry : states_.depthStencil) {
		release(entry.second);
	}
	for (auto& entry : states_.rasterizer) {
		release(entry.second);
	}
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
	states_.blend.clear();
	states_.depthStencil.clear();
	states_.rasterizer.clear();
	vertexBindings_.assign(vertexBindings_.size(), VertexBindingState {});
	indexBinding_ = IndexBindingState {};
	boundPipeline_ = 0;
	boundFramebuffer_ = Kld::DefaultFramebuffer;
	streamOutputActive_ = false;
	streamOutputOffset_ = 0;
	streamOutputQueryPool_ = 0;
	timestampDisjointOpen_ = false;
	timestampDisjointPool_ = 0;
	frameActive_ = false;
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

Kld::HalStatus CommandExecutor::process(std::span<const Kld::GfxOp> commands)
{
	if (context_.device() == nullptr || context_.deviceContext() == nullptr) {
		return fail(Kld::HalStatusCode::InitializationFailed, "the D3D11 device is not usable");
	}
	if (commands.empty()) {
		return Kld::HalOk;
	}

	KLD_DISPATCH_RUN(commands, KLD_OPCODE_LIST);
	KALDI_D3D_HANDLER(CreateBufferObject, createBuffer)
	KALDI_D3D_HANDLER_PAYLOAD(DestroyBufferObject, opDestroy, destroyBuffer)
	KALDI_D3D_HANDLER(CreateVertexArrayObject, createVertexArray)
	KALDI_D3D_HANDLER(CreateTexture1D, createTexture1D)
	KALDI_D3D_HANDLER(CreateTexture2D, createTexture2D)
	KALDI_D3D_HANDLER(CreateCompressedTexture2D, createCompressedTexture2D)
	KALDI_D3D_HANDLER(CreateTexture2DFromDecodeTarget, createTextureFromDecodeTarget)
	KALDI_D3D_HANDLER(CreateTexture3D, createTexture3D)
	KALDI_D3D_HANDLER_PAYLOAD(DestroyTexture, opDestroy, destroyTexture)
	KALDI_D3D_HANDLER(CreateSampler, createSampler)
	KALDI_D3D_HANDLER_PAYLOAD(DestroySampler, opDestroy, destroySampler)
	KALDI_D3D_HANDLER(CreateImage2D, createImage2D)
	KALDI_D3D_HANDLER(DestroyImage, destroyImage)
	KALDI_D3D_HANDLER(CreateFramebuffer, createFramebuffer)
	KALDI_D3D_HANDLER(DestroyFramebuffer, destroyFramebuffer)
	KALDI_D3D_HANDLER(BindFramebuffer, bindFramebuffer)
	KALDI_D3D_HANDLER(BeginFrame, beginFrame)
	KALDI_D3D_HANDLER(EndFrame, endFrame)
	KALDI_D3D_HANDLER(ClearColorAttachment, clearColorAttachment)
	KALDI_D3D_HANDLER(ClearDepthStencilAttachment, clearDepthStencilAttachment)
	KALDI_D3D_HANDLER(Present, present)
	KALDI_D3D_HANDLER(CreatePipeline, createPipeline)
	KALDI_D3D_HANDLER(DestroyPipeline, destroyPipeline)
	KALDI_D3D_HANDLER(BindPipeline, bindPipeline)
	KALDI_D3D_HANDLER(BindTexture, bindTexture)
	KALDI_D3D_HANDLER(BindSampler, bindSampler)
	KALDI_D3D_HANDLER(BindUniformBuffer, bindUniformBuffer)
	KALDI_D3D_HANDLER(BindVertexBuffer, bindVertexBuffer)
	KALDI_D3D_HANDLER(BindIndexBuffer, bindIndexBuffer)
	KALDI_D3D_HANDLER(DrawTriangles, drawTriangles)
	KALDI_D3D_HANDLER(DrawIndexedTriangles, drawIndexedTriangles)
	KALDI_D3D_HANDLER(DrawLines, drawLines)
	KALDI_D3D_HANDLER(DrawIndexedLines, drawIndexedLines)
	KALDI_D3D_HANDLER(ResizeBufferObject, resizeBuffer)
	KALDI_D3D_HANDLER(UpdateBufferObject, updateBuffer)
	KALDI_D3D_HANDLER(MapBufferObject, mapBuffer)
	KALDI_D3D_HANDLER(ResizeTexture2D, resizeTexture2D)
	KALDI_D3D_HANDLER(UpdateTexture2D, updateTexture2D)
	KALDI_D3D_HANDLER(UpdateCompressedTexture2D, updateCompressedTexture2D)
	KALDI_D3D_HANDLER(BlitTexture2D, blitTexture2D)
	KALDI_D3D_HANDLER(GenerateTextureMipmaps, generateTextureMipmaps)
	KALDI_D3D_HANDLER(ResizeImage2D, resizeImage2D)
	KALDI_D3D_HANDLER(UpdateImage2D, updateImage2D)
	KALDI_D3D_HANDLER(BlitImage2D, blitImage2D)
	KALDI_D3D_HANDLER(SetViewport, setViewport)
	KALDI_D3D_HANDLER(SetScissor, setScissor)
	KALDI_D3D_HANDLER(SetBlendState, setBlendState)
	KALDI_D3D_HANDLER(SetDepthStencilState, setDepthStencilState)
	KALDI_D3D_HANDLER(SetRasterizerState, setRasterizerState)
	KALDI_D3D_HANDLER(TransitionResource, transitionResource)
	KALDI_D3D_HANDLER(BufferBarrier, bufferBarrier)
	KALDI_D3D_HANDLER(ImageBarrier, imageBarrier)
	KALDI_D3D_HANDLER(CreateFence, createFence)
	KALDI_D3D_HANDLER(DestroyFence, destroyFence)
	KALDI_D3D_HANDLER(SignalFence, signalFence)
	KALDI_D3D_HANDLER(WaitFence, waitFence)
	KALDI_D3D_HANDLER(CreateComputePipeline, createComputePipeline)
	KALDI_D3D_HANDLER(DestroyComputePipeline, destroyComputePipeline)
	KALDI_D3D_HANDLER(BindComputePipeline, bindComputePipeline)
	KALDI_D3D_HANDLER(DispatchCompute, dispatchCompute)
	KALDI_D3D_HANDLER(DispatchComputeIndirect, dispatchComputeIndirect)
	KALDI_D3D_HANDLER(DrawIndirect, drawIndirect)
	KALDI_D3D_HANDLER(DrawIndexedIndirect, drawIndexedIndirect)
	KALDI_D3D_HANDLER(CreateQueryPool, createQueryPool)
	KALDI_D3D_HANDLER(DestroyQueryPool, destroyQueryPool)
	KALDI_D3D_HANDLER(ResetQueryPool, resetQueryPool)
	KALDI_D3D_HANDLER(BeginQuery, beginQuery)
	KALDI_D3D_HANDLER(EndQuery, endQuery)
	KALDI_D3D_HANDLER(WriteTimestamp, writeTimestamp)
	KALDI_D3D_HANDLER(DebugLabelBegin, debugLabelBegin)
	KALDI_D3D_HANDLER(DebugLabelEnd, debugLabelEnd)
	KALDI_D3D_HANDLER(DebugMarker, debugMarker)
	KALDI_D3D_HANDLER(CopyBuffer, copyBuffer)
	KALDI_D3D_HANDLER(CopyBufferToImage2D, copyBufferToImage2D)
	KALDI_D3D_HANDLER(CopyImage2DToBuffer, copyImage2DToBuffer)
	KALDI_D3D_HANDLER(CopyImage2D, copyImage2D)
	KALDI_D3D_HANDLER(ReadBuffer, readBuffer)
	KALDI_D3D_HANDLER(ReadImage2D, readImage2D)
	KALDI_D3D_HANDLER(ReadQueryResults, readQueryResults)
	KALDI_D3D_HANDLER(CreateTextureCube, createTextureCube)
	KALDI_D3D_HANDLER(UpdateTextureCubeFace, updateTextureCubeFace)
	KALDI_D3D_HANDLER(CreateTexture2DArray, createTexture2DArray)
	KALDI_D3D_HANDLER(UpdateTexture2DArray, updateTexture2DArray)
	KALDI_D3D_HANDLER(CreateMultisampledImage2D, createMultisampledImage2D)
	KALDI_D3D_HANDLER(ResolveImage2D, resolveImage2D)
	KALDI_D3D_HANDLER(BindStorageBuffer, bindStorageBuffer)
	KALDI_D3D_HANDLER(BindStorageImage, bindStorageImage)
	KALDI_D3D_HANDLER(DrawTrianglesInstanced, drawTrianglesInstanced)
	KALDI_D3D_HANDLER(DrawIndexedTrianglesInstanced, drawIndexedTrianglesInstanced)
	KALDI_D3D_HANDLER(DrawLinesInstanced, drawLinesInstanced)
	KALDI_D3D_HANDLER(DrawIndexedLinesInstanced, drawIndexedLinesInstanced)
	KALDI_D3D_HANDLER(CreateSwapchain, createSwapchain)
	KALDI_D3D_HANDLER(DestroySwapchain, destroySwapchain)
	KALDI_D3D_HANDLER(ResizeSwapchain, resizeSwapchain)
	KALDI_D3D_HANDLER(AcquireSwapchainImage, acquireSwapchainImage)
	KALDI_D3D_HANDLER(PresentSwapchain, presentSwapchain)
	KALDI_D3D_HANDLER(BeginRenderPass, beginRenderPass)
	KALDI_D3D_HANDLER(EndRenderPass, endRenderPass)
	KALDI_D3D_HANDLER(NextSubpass, nextSubpass)
	KALDI_D3D_HANDLER(DrawPatches, drawPatches)
	KALDI_D3D_HANDLER(BindTile, bindTile)
	KALDI_D3D_HANDLER(DispatchMesh, dispatchMesh)
	KALDI_D3D_HANDLER(BeginStreamOutput, beginStreamOutput)
	KALDI_D3D_HANDLER(EndStreamOutput, endStreamOutput)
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

void CommandExecutor::renderTargetSize(std::uint32_t& width, std::uint32_t& height) const
{
	width = 0;
	height = 0;
	if (boundFramebuffer_ == Kld::DefaultFramebuffer) {
		width = context_.width();
		height = context_.height();
		return;
	}
	const auto found = framebuffers_.find(boundFramebuffer_);
	if (found != framebuffers_.end()) {
		width = found->second.width;
		height = found->second.height;
	}
}

ID3D11BlendState* CommandExecutor::blendStateFor(const D3D11_BLEND_DESC& desc)
{
	const auto found = states_.blend.find(desc);
	if (found != states_.blend.end()) {
		return found->second;
	}
	ID3D11BlendState* state = nullptr;
	if (FAILED(context_.device()->CreateBlendState(&desc, &state))) {
		return nullptr;
	}
	states_.blend.emplace(desc, state);
	return state;
}

ID3D11DepthStencilState* CommandExecutor::depthStencilStateFor(const D3D11_DEPTH_STENCIL_DESC& desc)
{
	const auto found = states_.depthStencil.find(desc);
	if (found != states_.depthStencil.end()) {
		return found->second;
	}
	ID3D11DepthStencilState* state = nullptr;
	if (FAILED(context_.device()->CreateDepthStencilState(&desc, &state))) {
		return nullptr;
	}
	states_.depthStencil.emplace(desc, state);
	return state;
}

ID3D11RasterizerState* CommandExecutor::rasterizerStateFor(const D3D11_RASTERIZER_DESC& desc)
{
	const auto found = states_.rasterizer.find(desc);
	if (found != states_.rasterizer.end()) {
		return found->second;
	}
	ID3D11RasterizerState* state = nullptr;
	if (FAILED(context_.device()->CreateRasterizerState(&desc, &state))) {
		return nullptr;
	}
	states_.rasterizer.emplace(desc, state);
	return state;
}

Kld::HalStatus CommandExecutor::setViewport(const Kld::OpSetViewport& op)
{
	std::uint32_t targetHeight = 0;
	std::uint32_t targetWidth = 0;
	renderTargetSize(targetWidth, targetHeight);
	// Kaldi's viewport follows the GL convention (origin bottom-left); D3D11's is top-left, so
	// the rectangle is flipped to keep the same image on screen.
	viewport_.TopLeftX = op.x;
	viewport_.TopLeftY = static_cast<float>(targetHeight) - (op.y + op.height);
	viewport_.Width = op.width;
	viewport_.Height = op.height;
	viewport_.MinDepth = op.minDepth;
	viewport_.MaxDepth = op.maxDepth;
	context_.deviceContext()->RSSetViewports(1, &viewport_);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setScissor(const Kld::OpSetScissor& op)
{
	std::uint32_t targetHeight = 0;
	std::uint32_t targetWidth = 0;
	renderTargetSize(targetWidth, targetHeight);
	// Same flip as the viewport, for the same reason.
	D3D11_RECT rect {};
	rect.left = static_cast<LONG>(op.x);
	rect.top = static_cast<LONG>(targetHeight) - static_cast<LONG>(op.y + op.height);
	rect.right = rect.left + static_cast<LONG>(op.width);
	rect.bottom = rect.top + static_cast<LONG>(op.height);
	context_.deviceContext()->RSSetScissorRects(1, &rect);
	// D3D11 has no "enable scissor test" call: the rasterizer state owns the flag.
	scissorEnabled_ = true;
	if (op.width == 0 || op.height == 0) {
		scissorEnabled_ = true;
	}
	rasterizerDesc_.ScissorEnable = TRUE;
	ID3D11RasterizerState* state = rasterizerStateFor(rasterizerDesc_);
	if (state != nullptr) {
		context_.deviceContext()->RSSetState(state);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setBlendState(const Kld::OpSetBlendState& op)
{
	const auto factor = [](Kld::BlendFactor value) {
		switch (value) {
			case Kld::BlendFactor::Zero: return D3D11_BLEND_ZERO;
			case Kld::BlendFactor::One: return D3D11_BLEND_ONE;
			case Kld::BlendFactor::SrcColor: return D3D11_BLEND_SRC_COLOR;
			case Kld::BlendFactor::OneMinusSrcColor: return D3D11_BLEND_INV_SRC_COLOR;
			case Kld::BlendFactor::DstColor: return D3D11_BLEND_DEST_COLOR;
			case Kld::BlendFactor::OneMinusDstColor: return D3D11_BLEND_INV_DEST_COLOR;
			case Kld::BlendFactor::SrcAlpha: return D3D11_BLEND_SRC_ALPHA;
			case Kld::BlendFactor::OneMinusSrcAlpha: return D3D11_BLEND_INV_SRC_ALPHA;
			case Kld::BlendFactor::DstAlpha: return D3D11_BLEND_DEST_ALPHA;
			case Kld::BlendFactor::OneMinusDstAlpha: return D3D11_BLEND_INV_DEST_ALPHA;
		}
		return D3D11_BLEND_ONE;
	};
	const auto operation = [](Kld::BlendOp value) {
		switch (value) {
			case Kld::BlendOp::Add: return D3D11_BLEND_OP_ADD;
			case Kld::BlendOp::Subtract: return D3D11_BLEND_OP_SUBTRACT;
			case Kld::BlendOp::ReverseSubtract: return D3D11_BLEND_OP_REV_SUBTRACT;
			case Kld::BlendOp::Min: return D3D11_BLEND_OP_MIN;
			case Kld::BlendOp::Max: return D3D11_BLEND_OP_MAX;
		}
		return D3D11_BLEND_OP_ADD;
	};
	D3D11_BLEND_DESC desc {};
	desc.AlphaToCoverageEnable = op.alphaToCoverage ? TRUE : FALSE;
	desc.IndependentBlendEnable = FALSE;
	D3D11_RENDER_TARGET_BLEND_DESC& target = desc.RenderTarget[0];
	target.BlendEnable = op.enabled ? TRUE : FALSE;
	target.SrcBlend = factor(op.srcColor);
	target.DestBlend = factor(op.dstColor);
	target.BlendOp = operation(op.colorOp);
	target.SrcBlendAlpha = factor(op.srcAlpha);
	target.DestBlendAlpha = factor(op.dstAlpha);
	target.BlendOpAlpha = operation(op.alphaOp);
	target.RenderTargetWriteMask = op.colorWriteMask & 0x0F;
	if (op.logicalOpEnabled) {
		// The logical operations are the 11.1 blend ops; a 11.0 device rejects them.
		if (featureLevel_ < D3D_FEATURE_LEVEL_11_1) {
			return failUnsupported("logical blend operations need feature level 11_1, and this "
					       "device reports a lower level");
		}
		switch (op.logicalOp) {
			case Kld::LogicalBlendOp::And: target.BlendOp = D3D11_1_BLEND_OP_AND; break;
			case Kld::LogicalBlendOp::Or: target.BlendOp = D3D11_1_BLEND_OP_OR; break;
			case Kld::LogicalBlendOp::Xor: target.BlendOp = D3D11_1_BLEND_OP_XOR; break;
			case Kld::LogicalBlendOp::NotAnd: target.BlendOp = D3D11_1_BLEND_OP_NAND; break;
			case Kld::LogicalBlendOp::NotOr: target.BlendOp = D3D11_1_BLEND_OP_NOR; break;
			case Kld::LogicalBlendOp::NotXor: target.BlendOp = D3D11_1_BLEND_OP_EQUIV; break;
		}
		target.BlendEnable = TRUE;
	}
	ID3D11BlendState* state = blendStateFor(desc);
	if (state == nullptr) {
		return fail(Kld::HalStatusCode::BackendError, "CreateBlendState failed");
	}
	const float blendConstant[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	context_.deviceContext()->OMSetBlendState(state, blendConstant, 0xFFFFFFFFu);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setDepthStencilState(const Kld::OpSetDepthStencilState& op)
{
	const auto compare = [](Kld::CompareOp value) {
		switch (value) {
			case Kld::CompareOp::Never: return D3D11_COMPARISON_NEVER;
			case Kld::CompareOp::Less: return D3D11_COMPARISON_LESS;
			case Kld::CompareOp::Equal: return D3D11_COMPARISON_EQUAL;
			case Kld::CompareOp::LessOrEqual: return D3D11_COMPARISON_LESS_EQUAL;
			case Kld::CompareOp::Greater: return D3D11_COMPARISON_GREATER;
			case Kld::CompareOp::NotEqual: return D3D11_COMPARISON_NOT_EQUAL;
			case Kld::CompareOp::GreaterOrEqual: return D3D11_COMPARISON_GREATER_EQUAL;
			case Kld::CompareOp::AlwaysPass: return D3D11_COMPARISON_ALWAYS;
		}
		return D3D11_COMPARISON_ALWAYS;
	};
	const auto stencil = [](Kld::StencilOp value) {
		switch (value) {
			case Kld::StencilOp::Keep: return D3D11_STENCIL_OP_KEEP;
			case Kld::StencilOp::Zero: return D3D11_STENCIL_OP_ZERO;
			case Kld::StencilOp::Replace: return D3D11_STENCIL_OP_REPLACE;
			case Kld::StencilOp::IncrementClamp: return D3D11_STENCIL_OP_INCR_SAT;
			case Kld::StencilOp::DecrementClamp: return D3D11_STENCIL_OP_DECR_SAT;
			case Kld::StencilOp::Invert: return D3D11_STENCIL_OP_INVERT;
			case Kld::StencilOp::IncrementWrap: return D3D11_STENCIL_OP_INCR;
			case Kld::StencilOp::DecrementWrap: return D3D11_STENCIL_OP_DECR;
		}
		return D3D11_STENCIL_OP_KEEP;
	};
	const auto face = [&stencil, &compare](const Kld::StencilFaceState& state,
					      D3D11_DEPTH_STENCILOP_DESC& out) {
		out.StencilFailOp = stencil(state.failOp);
		out.StencilDepthFailOp = stencil(state.depthFailOp);
		out.StencilPassOp = stencil(state.passOp);
		out.StencilFunc = compare(state.compareOp);
	};
	D3D11_DEPTH_STENCIL_DESC desc {};
	desc.DepthEnable = op.depthTestEnabled ? TRUE : FALSE;
	desc.DepthWriteMask = op.depthWriteEnabled ? D3D11_DEPTH_WRITE_MASK_ALL
						  : D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = compare(op.depthCompare);
	desc.StencilEnable = op.stencilTestEnabled ? TRUE : FALSE;
	desc.StencilReadMask = static_cast<UINT8>(op.front.compareMask & 0xFF);
	desc.StencilWriteMask = static_cast<UINT8>(op.front.writeMask & 0xFF);
	// D3D11 carries one read/write mask for both faces; the reference value is per draw
	// (`OMSetDepthStencilState`), which is why the front face's reference is used here.
	face(op.front, desc.FrontFace);
	face(op.back, desc.BackFace);
	ID3D11DepthStencilState* state = depthStencilStateFor(desc);
	if (state == nullptr) {
		return fail(Kld::HalStatusCode::BackendError, "CreateDepthStencilState failed");
	}
	context_.deviceContext()->OMSetDepthStencilState(state,
							 static_cast<UINT>(op.front.reference));
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setRasterizerState(const Kld::OpSetRasterizerState& op)
{
	D3D11_RASTERIZER_DESC desc {};
	switch (op.cullMode) {
		case Kld::CullMode::NoCulling: desc.CullMode = D3D11_CULL_NONE; break;
		case Kld::CullMode::Front: desc.CullMode = D3D11_CULL_FRONT; break;
		case Kld::CullMode::Back: desc.CullMode = D3D11_CULL_BACK; break;
		case Kld::CullMode::FrontAndBack: desc.CullMode = D3D11_CULL_FRONT; break;
	}
	if (op.cullMode == Kld::CullMode::FrontAndBack) {
		// D3D11 can cull front or back but not both; culling everything would draw nothing, and
		// silently picking one face would be a lie, so the request is refused.
		return failUnsupported("D3D11 cannot cull both faces at once");
	}
	desc.FillMode = D3D11_FILL_SOLID;
	switch (op.polygonMode) {
		case Kld::PolygonMode::Fill: desc.FillMode = D3D11_FILL_SOLID; break;
		case Kld::PolygonMode::Line: desc.FillMode = D3D11_FILL_WIREFRAME; break;
		case Kld::PolygonMode::Point: desc.FillMode = D3D11_FILL_SOLID; break;
	}
	if (op.polygonMode == Kld::PolygonMode::Point) {
		return failUnsupported("D3D11 has no point polygon mode; use a point-list topology");
	}
	desc.FrontCounterClockwise = op.frontFace == Kld::FrontFace::CounterClockwise ? TRUE : FALSE;
	desc.DepthBias = op.depthBiasEnabled ? static_cast<INT>(op.depthBiasConstantFactor) : 0;
	desc.DepthBiasClamp = op.depthBiasEnabled ? op.depthBiasClamp : 0.0f;
	desc.SlopeScaledDepthBias = op.depthBiasEnabled ? op.depthBiasSlopeFactor : 0.0f;
	desc.DepthClipEnable = op.depthClampEnabled ? FALSE : TRUE;
	desc.ScissorEnable = scissorEnabled_ ? TRUE : FALSE;
	desc.MultisampleEnable = FALSE;
	desc.AntialiasedLineEnable = FALSE;
	const bool wantsForcedSamples = op.forcedSampleCount != 0;
	const bool wantsConservative = op.conservativeRaster != Kld::ConservativeRasterMode::Off;
	if (op.shadingRate != Kld::ShadingRate::Default) {
		return failUnsupported("D3D11 has no variable-rate shading");
	}
	if (op.rasterizerOrderedViews) {
		return failUnsupported("D3D11 has no rasterizer-ordered views");
	}
	if (wantsConservative && op.conservativeRaster == Kld::ConservativeRasterMode::Underestimate) {
		return failUnsupported("Direct3D's conservative rasterisation only overestimates; there "
				       "is no underestimation mode");
	}
	if (wantsConservative) {
		// `ConservativeRaster` only exists in `D3D11_RASTERIZER_DESC2`, created through
		// `ID3D11Device3` (11.3). Anything older would silently ignore the request.
		if (device3_ == nullptr) {
			return failUnsupported("conservative rasterisation needs the Direct3D 11.3 device "
					       "interface (ID3D11Device3)");
		}
		D3D11_RASTERIZER_DESC2 extended {};
		extended.FillMode = desc.FillMode;
		extended.CullMode = desc.CullMode;
		extended.FrontCounterClockwise = desc.FrontCounterClockwise;
		extended.DepthBias = desc.DepthBias;
		extended.DepthBiasClamp = desc.DepthBiasClamp;
		extended.SlopeScaledDepthBias = desc.SlopeScaledDepthBias;
		extended.DepthClipEnable = desc.DepthClipEnable;
		extended.ScissorEnable = desc.ScissorEnable;
		extended.MultisampleEnable = desc.MultisampleEnable;
		extended.AntialiasedLineEnable = desc.AntialiasedLineEnable;
		extended.ForcedSampleCount = op.forcedSampleCount;
		extended.ConservativeRaster = D3D11_CONSERVATIVE_RASTERIZATION_MODE_ON;
		ID3D11RasterizerState2* state = nullptr;
		if (FAILED(device3_->CreateRasterizerState2(&extended, &state))) {
			return fail(Kld::HalStatusCode::BackendError, "CreateRasterizerState2 failed");
		}
		context_.deviceContext()->RSSetState(state);
		// The context holds its own reference while the state is bound.
		state->Release();
		rasterizerDesc_ = desc;
		return Kld::HalOk;
	}
	if (wantsForcedSamples) {
		// `ForcedSampleCount` is a `D3D11_RASTERIZER_DESC1` field: target-less rasterisation at
		// a sample count no render target provides.
		if (device1_ == nullptr) {
			return failUnsupported("ForcedSampleCount needs the Direct3D 11.1 device interface "
					       "(ID3D11Device1)");
		}
		D3D11_RASTERIZER_DESC1 extended {};
		extended.FillMode = desc.FillMode;
		extended.CullMode = desc.CullMode;
		extended.FrontCounterClockwise = desc.FrontCounterClockwise;
		extended.DepthBias = desc.DepthBias;
		extended.DepthBiasClamp = desc.DepthBiasClamp;
		extended.SlopeScaledDepthBias = desc.SlopeScaledDepthBias;
		extended.DepthClipEnable = desc.DepthClipEnable;
		extended.ScissorEnable = desc.ScissorEnable;
		extended.MultisampleEnable = desc.MultisampleEnable;
		extended.AntialiasedLineEnable = desc.AntialiasedLineEnable;
		extended.ForcedSampleCount = op.forcedSampleCount;
		ID3D11RasterizerState1* state = nullptr;
		if (FAILED(device1_->CreateRasterizerState1(&extended, &state))) {
			return fail(Kld::HalStatusCode::BackendError, "CreateRasterizerState1 failed");
		}
		context_.deviceContext()->RSSetState(state);
		state->Release();
		rasterizerDesc_ = desc;
		return Kld::HalOk;
	}
	rasterizerDesc_ = desc;
	ID3D11RasterizerState* state = rasterizerStateFor(desc);
	if (state == nullptr) {
		return fail(Kld::HalStatusCode::BackendError, "CreateRasterizerState failed");
	}
	context_.deviceContext()->RSSetState(state);
	return Kld::HalOk;
}

void CommandExecutor::applyRenderTargets()
{
	ID3D11DeviceContext* context = context_.deviceContext();
	if (boundFramebuffer_ == Kld::DefaultFramebuffer) {
		ID3D11RenderTargetView* view = context_.renderTargetView();
		context->OMSetRenderTargets(1, &view, context_.depthStencilView());
		return;
	}
	FramebufferObject* target = framebuffer(boundFramebuffer_);
	if (target == nullptr) {
		ID3D11RenderTargetView* view = context_.renderTargetView();
		context->OMSetRenderTargets(1, &view, context_.depthStencilView());
		return;
	}
	const UINT count = static_cast<UINT>(target->renderTargets.size());
	context->OMSetRenderTargets(count, count == 0 ? nullptr : target->renderTargets.data(),
				   target->depthStencil);
}

Kld::HalStatus CommandExecutor::bindFramebuffer(const Kld::OpBindFramebuffer& op)
{
	if (op.id != Kld::DefaultFramebuffer && framebuffer(op.id) == nullptr) {
		return failInvalidHandle("framebuffer", op.id);
	}
	boundFramebuffer_ = op.id;
	applyRenderTargets();
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::beginFrame(const Kld::OpBeginFrame& op)
{
	const Kld::HalStatus status = bindFramebuffer(Kld::OpBindFramebuffer { op.framebuffer });
	if (!status.ok()) {
		return status;
	}
	frameActive_ = true;
	++frameIndex_;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::endFrame(const Kld::OpEndFrame& op)
{
	if (op.framebuffer != Kld::DefaultFramebuffer && boundFramebuffer_ != op.framebuffer) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "EndFrame does not match the framebuffer BeginFrame selected");
	}
	frameActive_ = false;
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
		if (op.colorAttachmentIndex != 0 || context_.renderTargetView() == nullptr) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "the default framebuffer has one color attachment");
		}
		context_.deviceContext()->ClearRenderTargetView(context_.renderTargetView(), op.color);
		return Kld::HalOk;
	}
	FramebufferObject* target = framebuffer(op.framebuffer);
	if (target == nullptr || op.colorAttachmentIndex >= target->renderTargets.size()
	    || target->renderTargets[op.colorAttachmentIndex] == nullptr) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the framebuffer has no color attachment at that index");
	}
	context_.deviceContext()->ClearRenderTargetView(target->renderTargets[op.colorAttachmentIndex],
						       op.color);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::clearDepthStencilAttachment(
	const Kld::OpClearDepthStencilAttachment& op)
{
	Kld::HalStatus status = bindFramebuffer(Kld::OpBindFramebuffer { op.framebuffer });
	if (!status.ok()) {
		return status;
	}
	ID3D11DepthStencilView* view = context_.depthStencilView();
	if (op.framebuffer != Kld::DefaultFramebuffer) {
		FramebufferObject* target = framebuffer(op.framebuffer);
		view = target != nullptr ? target->depthStencil : nullptr;
	}
	if (view == nullptr) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the framebuffer has no depth/stencil attachment");
	}
	UINT flags = 0;
	if (op.clearDepth) {
		flags |= D3D11_CLEAR_DEPTH;
	}
	if (op.clearStencil) {
		flags |= D3D11_CLEAR_STENCIL;
	}
	context_.deviceContext()->ClearDepthStencilView(view, flags, op.depth,
						static_cast<UINT8>(op.stencil & 0xFF));
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::present(const Kld::OpPresent& op)
{
	if (op.framebuffer != Kld::DefaultFramebuffer) {
		return failUnsupported("Present only supports the backend-owned default framebuffer");
	}
	context_.deviceContext()->Flush();
	if (!context_.present()) {
		frameActive_ = false;
		return fail(Kld::HalStatusCode::SwapchainLost, "IDXGISwapChain::Present failed");
	}
	frameActive_ = false;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createSwapchain(const Kld::OpCreateSwapchain& op)
{
	if (op.id == Kld::DefaultSwapchain) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "DefaultSwapchain is reserved for the backend-owned path; use a nonzero id");
	}
	if (op.descriptor == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "CreateSwapchain requires a descriptor");
	}
	const Kld::SwapchainDescriptor& descriptor = *op.descriptor;
	if (isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "swapchain handle is already in use");
	}
	if (descriptor.nativeSurface != nullptr) {
		return failUnsupported("D3D11 presents through the context's own swap chain; pass a null "
				       "native surface");
	}
	if (descriptor.colorFormat == Kld::TextureFormat::INVALID) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the swapchain descriptor needs a color format");
	}
	for (std::uint32_t index = 0; index < descriptor.imageBindingCount; ++index) {
		const Kld::SwapchainImageBinding& binding = descriptor.imageBindings[index];
		if (binding.colorImage != 0 || binding.depthStencilImage != 0
		    || binding.framebuffer != 0) {
			return failUnsupported("D3D11 owns its back buffers; leave the swapchain image "
					       "bindings zero");
		}
	}
	SwapchainObject object;
	object.width = descriptor.width != 0 ? descriptor.width
					 : static_cast<std::uint16_t>(context_.width());
	object.height = descriptor.height != 0 ? descriptor.height
					  : static_cast<std::uint16_t>(context_.height());
	object.presentMode = descriptor.presentMode;
	if (object.width == 0 || object.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the swapchain extent is zero");
	}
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
		// The platform owns the real swap chain size; `resize()` is what changes it.
		if (op.width != 0 && op.height != 0 && !context_.resize(op.width, op.height)) {
			return fail(Kld::HalStatusCode::SwapchainLost, "IDXGISwapChain::ResizeBuffers failed");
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
			return failUnsupported("D3D11 owns its back buffers; leave the swapchain image "
					       "bindings zero");
		}
	}
	// An explicit D3D11 swapchain is a validated view of the context's own DXGI swap chain, so
	// resizing it resizes the real drawable and recreates the default target views.
	if (op.width != 0 && op.height != 0 && !context_.resize(op.width, op.height)) {
		return fail(Kld::HalStatusCode::SwapchainLost, "IDXGISwapChain::ResizeBuffers failed");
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
			    "D3D11 exposes one presentable back buffer, so the index must be 0");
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
		if (attachment.loadOp == Kld::AttachmentLoadOp::Clear) {
			const Kld::HalStatus cleared = clearColorAttachment(Kld::OpClearColorAttachment {
				descriptor->framebuffer, attachment.colorAttachmentIndex,
				{ attachment.clearColor[0], attachment.clearColor[1],
				  attachment.clearColor[2], attachment.clearColor[3] } });
			if (!cleared.ok()) {
				return cleared;
			}
		}
	}
	const Kld::RenderPassDepthStencilAttachment& depthStencil = descriptor->depthStencilAttachment;
	if (depthStencil.enabled) {
		const bool clearDepth = depthStencil.depthLoadOp == Kld::AttachmentLoadOp::Clear;
		const bool clearStencil = depthStencil.stencilLoadOp == Kld::AttachmentLoadOp::Clear;
		if (clearDepth || clearStencil) {
			const Kld::HalStatus cleared =
				clearDepthStencilAttachment(Kld::OpClearDepthStencilAttachment {
					descriptor->framebuffer, clearDepth, clearStencil,
					depthStencil.clearDepth, depthStencil.clearStencil });
			if (!cleared.ok()) {
				return cleared;
			}
		}
	}
	// The subpass list is copied now: `NextSubpass` needs it for as long as the pass is open,
	// and the caller's descriptor is not required to outlive this call.
	passPlan_.begin(*descriptor);
	if (passPlan_.hasSubpasses()) {
		applySubpassRenderTargets();
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::endRenderPass(const Kld::OpEndRenderPass&)
{
	if (passPlan_.hasSubpasses()) {
		passPlan_.reset();
		applyRenderTargets();
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::nextSubpass(const Kld::OpNextSubpass&)
{
	if (!passPlan_.next()) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "NextSubpass beyond the render pass's subpass list");
	}
	applySubpassRenderTargets();
	return Kld::HalOk;
}

void CommandExecutor::applySubpassRenderTargets()
{
	ID3D11DeviceContext* context = context_.deviceContext();
	FramebufferObject* target = boundFramebuffer_ == Kld::DefaultFramebuffer
		? nullptr : framebuffer(boundFramebuffer_);
	if (target == nullptr) {
		applyRenderTargets();
		return;
	}
	const std::span<const std::uint32_t> colors = passPlan_.colorAttachmentIndices();
	std::vector<ID3D11RenderTargetView*> views;
	views.reserve(colors.size());
	for (const std::uint32_t index : colors) {
		if (index < target->renderTargets.size()) {
			views.push_back(target->renderTargets[index]);
		}
	}
	ID3D11DepthStencilView* depth = passPlan_.usesDepthStencil() ? target->depthStencil : nullptr;
	context->OMSetRenderTargets(static_cast<UINT>(views.size()),
				    views.empty() ? nullptr : views.data(), depth);
}

Kld::HalStatus CommandExecutor::transitionResource(const Kld::OpTransitionResource& op)
{
	switch (op.kind) {
		case Kld::ResourceKind::Buffer:
			if (buffer(op.id) == nullptr) {
				return failInvalidHandle("buffer", op.id);
			}
			break;
		case Kld::ResourceKind::Texture:
			if (texture(op.id) == nullptr) {
				return failInvalidHandle("texture", op.id);
			}
			break;
		case Kld::ResourceKind::Image:
			if (image(op.id) == nullptr) {
				return failInvalidHandle("image", op.id);
			}
			break;
		case Kld::ResourceKind::Framebuffer:
			if (op.id != Kld::DefaultFramebuffer && framebuffer(op.id) == nullptr) {
				return failInvalidHandle("framebuffer", op.id);
			}
			break;
	}
	// D3D11 has no resource states: the driver tracks usage and inserts what it needs, so a
	// transition is validated and otherwise a no-op.
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bufferBarrier(const Kld::OpBufferBarrier& op)
{
	if (buffer(op.buffer) == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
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
	if (touchesUav && object->uav == nullptr) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			"the image was not created with STORAGE usage");
	}
	// D3D11 has no barrier API: the runtime tracks UAV, render-target and shader-resource
	// hazards and inserts the required barrier before the next draw or dispatch. The op is
	// validated (the image exists, and a UAV state names a storage image) and accepted, so one
	// recorded stream runs unchanged on D3D11 and D3D12.
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createFence(const Kld::OpCreateFence& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "fence handle is zero or already in use");
	}
	D3D11_QUERY_DESC desc {};
	desc.Query = D3D11_QUERY_EVENT;
	FenceObject object;
	object.value = op.initialValue;
	if (FAILED(context_.device()->CreateQuery(&desc, &object.query))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateQuery(EVENT) failed");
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
	release(found->second.query);
	fences_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::signalFence(const Kld::OpSignalFence& op)
{
	FenceObject* target = fence(op.id);
	if (target == nullptr) {
		return failInvalidHandle("fence", op.id);
	}
	// D3D11 has no timeline object: an event query *is* the signal, and the value is bookkeeping.
	context_.deviceContext()->End(target->query);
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
	if (!target->signalled || target->value < op.value) {
		// Nothing has signalled that value yet; a D3D11 event cannot wait for a future signal it
		// was never given, so the wait is refused rather than passed off as satisfied.
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "WaitFence needs a value that was signalled before it");
	}
	context_.deviceContext()->Flush();
	BOOL done = FALSE;
	while (context_.deviceContext()->GetData(target->query, &done, sizeof(done), 0) == S_FALSE) {
		context_.deviceContext()->Flush();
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
	D3D11_QUERY queryType = D3D11_QUERY_OCCLUSION;
	switch (op.type) {
		case Kld::QueryType::Occlusion: queryType = D3D11_QUERY_OCCLUSION; break;
		case Kld::QueryType::Timestamp: queryType = D3D11_QUERY_TIMESTAMP; break;
		case Kld::QueryType::TransformFeedbackPrimitives:
			queryType = D3D11_QUERY_SO_STATISTICS;
			break;
	}
	QueryPoolObject object;
	object.type = op.type;
	object.queries.resize(op.queryCount, nullptr);
	D3D11_QUERY_DESC desc {};
	desc.Query = queryType;
	for (ID3D11Query*& query : object.queries) {
		if (FAILED(context_.device()->CreateQuery(&desc, &query))) {
			for (ID3D11Query*& created : object.queries) {
				release(created);
			}
			return fail(Kld::HalStatusCode::AllocationFailed, "CreateQuery failed");
		}
	}
	if (op.type == Kld::QueryType::Timestamp) {
		D3D11_QUERY_DESC disjoint {};
		disjoint.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
		if (FAILED(context_.device()->CreateQuery(&disjoint, &object.disjoint))) {
			for (ID3D11Query*& created : object.queries) {
				release(created);
			}
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "CreateQuery(TIMESTAMP_DISJOINT) failed");
		}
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
	for (ID3D11Query*& query : found->second.queries) {
		release(query);
	}
	release(found->second.disjoint);
	queryPools_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resetQueryPool(const Kld::OpResetQueryPool& op)
{
	QueryPoolObject* pool = queryPool(op.id);
	if (pool == nullptr) {
		return failInvalidHandle("query pool", op.id);
	}
	if (op.firstQuery > pool->queries.size()
	    || op.queryCount > pool->queries.size() - op.firstQuery) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query range is outside the pool");
	}
	// A D3D11 query is reset by `Begin`; there is no separate reset entry point.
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
	if (op.query >= pool->queries.size()) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query index is outside the pool");
	}
	context_.deviceContext()->Begin(pool->queries[op.query]);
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
	if (op.query >= pool->queries.size()) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query index is outside the pool");
	}
	context_.deviceContext()->End(pool->queries[op.query]);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::writeTimestamp(const Kld::OpWriteTimestamp& op)
{
	QueryPoolObject* pool = queryPool(op.id);
	if (pool == nullptr || pool->type != Kld::QueryType::Timestamp) {
		return failInvalidHandle("timestamp query pool", op.id);
	}
	if (op.query >= pool->queries.size() || pool->disjoint == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query index is outside the pool");
	}
	// A timestamp is only meaningful inside a disjoint query, which also reports the clock
	// frequency and whether the GPU changed it mid-frame.
	if (!timestampDisjointOpen_) {
		context_.deviceContext()->Begin(pool->disjoint);
		timestampDisjointOpen_ = true;
		timestampDisjointPool_ = op.id;
	}
	context_.deviceContext()->End(pool->queries[op.query]);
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
	if (op.queryCount == 0 || op.firstQuery > pool->queries.size()
	    || op.queryCount > pool->queries.size() - op.firstQuery) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the query range is outside the pool");
	}
	ID3D11DeviceContext* context = context_.deviceContext();
	std::uint64_t frequency = 0;
	if (pool->type == Kld::QueryType::Timestamp && pool->disjoint != nullptr) {
		if (timestampDisjointOpen_ && timestampDisjointPool_ == op.queryPool) {
			context->End(pool->disjoint);
			timestampDisjointOpen_ = false;
			timestampDisjointPool_ = 0;
		}
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT data {};
		while (context->GetData(pool->disjoint, &data, sizeof(data), 0) == S_FALSE) {
			context->Flush();
		}
		if (data.Disjoint) {
			return fail(Kld::HalStatusCode::BackendError,
				    "the GPU clock changed during the timestamped range; the values are "
				    "not comparable");
		}
		frequency = data.Frequency;
	}
	std::vector<std::uint64_t> values(op.queryCount, 0);
	for (std::uint32_t index = 0; index < op.queryCount; ++index) {
		ID3D11Query* query = pool->queries[op.firstQuery + index];
		if (pool->type == Kld::QueryType::Occlusion) {
			std::uint64_t samples = 0;
			while (context->GetData(query, &samples, sizeof(samples), 0) == S_FALSE) {
				context->Flush();
			}
			values[index] = samples;
		} else if (pool->type == Kld::QueryType::TransformFeedbackPrimitives) {
			D3D11_QUERY_DATA_SO_STATISTICS statistics {};
			while (context->GetData(query, &statistics, sizeof(statistics), 0) == S_FALSE) {
				context->Flush();
			}
			values[index] = statistics.NumPrimitivesWritten;
		} else {
			std::uint64_t ticks = 0;
			while (context->GetData(query, &ticks, sizeof(ticks), 0) == S_FALSE) {
				context->Flush();
			}
			// The HAL promises relative values only; nanoseconds are the most useful unit a
			// caller can compare, and the frequency comes from the disjoint query.
			values[index] = frequency != 0 ? (ticks * 1000000000ull) / frequency : ticks;
		}
	}
	op.callback(values.data(), op.queryCount, op.userData);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugLabelBegin(const Kld::OpDebugLabelBegin&)
{
	// D3D11 has no annotation path without PIX; `HalCapabilities::supportsDebugLabels` is false
	// for this backend, so labels are accepted and dropped - the capability told the caller.
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugLabelEnd(const Kld::OpDebugLabelEnd&)
{
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugMarker(const Kld::OpDebugMarker&)
{
	return Kld::HalOk;
}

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
	const D3D11_BOX box { op.sourceOffset, 0, 0, op.sourceOffset + op.size, 1, 1 };
	context_.deviceContext()->CopySubresourceRegion(destination->buffer, 0, op.destinationOffset, 0,
							0, source->buffer, 0, &box);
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
	// D3D11 copies a buffer to a texture as tightly packed rows: there is no row-pitch parameter
	// (unlike Vulkan), so a pitch the API cannot express is refused instead of sheared.
	const std::uint32_t bytesPerTexel = destination->compressed ? 1u : 4u;
	const std::uint32_t naturalPitch = op.width * bytesPerTexel;
	if (op.bufferRowPitch != 0 && op.bufferRowPitch != naturalPitch) {
		return failUnsupported("D3D11 buffer-to-image copies take tightly packed rows; the "
				       "requested row pitch differs from the texel width");
	}
	const std::uint32_t rowPitch = op.bufferRowPitch != 0 ? op.bufferRowPitch : naturalPitch;
	const std::uint64_t needed = static_cast<std::uint64_t>(op.bufferOffset)
		+ static_cast<std::uint64_t>(rowPitch) * op.height;
	if (needed > source->size) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the copy range is outside the buffer");
	}
	const UINT subresource = D3D11CalcSubresource(static_cast<UINT>(op.mipLevel),
						      static_cast<UINT>(op.layer),
						      destination->levels);
	const D3D11_BOX box { op.x, op.y, 0, op.x + op.width, op.y + op.height, 1 };
	context_.deviceContext()->CopySubresourceRegion(destination->resource, subresource, op.x, op.y, 0,
							source->buffer, 0, &box);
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
	const std::uint32_t naturalPitch = op.width * 4u;
	if (op.bufferRowPitch != 0 && op.bufferRowPitch != naturalPitch) {
		return failUnsupported("D3D11 image-to-buffer copies take tightly packed rows; the "
				       "requested row pitch differs from the texel width");
	}
	const std::uint32_t rowPitch = op.bufferRowPitch != 0 ? op.bufferRowPitch : naturalPitch;
	const std::uint64_t needed = static_cast<std::uint64_t>(op.bufferOffset)
		+ static_cast<std::uint64_t>(rowPitch) * op.height;
	if (needed > destination->size) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the copy range is outside the buffer");
	}
	const UINT subresource = D3D11CalcSubresource(static_cast<UINT>(op.mipLevel),
						      static_cast<UINT>(op.layer), source->levels);
	const D3D11_BOX box { op.x, op.y, 0, op.x + op.width, op.y + op.height, 1 };
	context_.deviceContext()->CopySubresourceRegion(destination->buffer, 0, op.bufferOffset, 0, 0,
							source->resource, subresource, &box);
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
	const UINT sourceSubresource = D3D11CalcSubresource(static_cast<UINT>(op.sourceMipLevel),
							   static_cast<UINT>(op.sourceLayer),
							   source->levels);
	const UINT destinationSubresource = D3D11CalcSubresource(
		static_cast<UINT>(op.destinationMipLevel), static_cast<UINT>(op.destinationLayer),
		destination->levels);
	const D3D11_BOX box { op.sourceX, op.sourceY, 0, op.sourceX + op.width, op.sourceY + op.height, 1 };
	context_.deviceContext()->CopySubresourceRegion(destination->resource, destinationSubresource,
							op.destinationX, op.destinationY, 0,
							source->resource, sourceSubresource, &box);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::readbackTexture(const TextureObject& object, std::uint8_t mipLevel,
					       std::uint16_t layer, std::uint16_t x, std::uint16_t y,
					       std::uint16_t width, std::uint16_t height, void* destination,
					       std::uint32_t destinationSize, std::uint32_t* rowPitch)
{
	if (object.multisampled) {
		return failUnsupported("a multisampled resource has to be resolved before it can be read");
	}
	if (object.dsv != nullptr) {
		return failUnsupported("D3D11 depth/stencil readback needs a format conversion pass");
	}
	D3D11_TEXTURE2D_DESC desc {};
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(object.resource->QueryInterface(__uuidof(ID3D11Texture2D),
						   reinterpret_cast<void**>(&texture2D)))) {
		return failUnsupported("only 1D/2D/cube/array resources can be read back through this path");
	}
	texture2D->GetDesc(&desc);
	texture2D->Release();
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	desc.MiscFlags = 0;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	ID3D11Texture2D* staging = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&desc, nullptr, &staging)) || staging == nullptr) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture2D(staging) failed");
	}
	const UINT subresource = D3D11CalcSubresource(static_cast<UINT>(mipLevel),
						      static_cast<UINT>(layer), object.levels);
	const D3D11_BOX box { x, y, 0, x + width, y + height, 1 };
	context_.deviceContext()->CopySubresourceRegion(staging, subresource, 0, 0, 0, object.resource,
							subresource, &box);
	D3D11_MAPPED_SUBRESOURCE mapped {};
	Kld::HalStatus status = Kld::HalOk;
	if (FAILED(context_.deviceContext()->Map(staging, subresource, D3D11_MAP_READ, 0, &mapped))) {
		status = fail(Kld::HalStatusCode::BackendError, "Map(staging) failed");
	} else {
		const std::uint32_t bytesPerRow = width * 4u;
		if (rowPitch != nullptr) {
			*rowPitch = bytesPerRow;
		}
		if (static_cast<std::uint64_t>(bytesPerRow) * height > destinationSize) {
			status = fail(Kld::HalStatusCode::InvalidCommand,
				      "the readback destination is too small for the requested region");
		} else {
			auto* out = static_cast<std::uint8_t*>(destination);
			for (std::uint32_t row = 0; row < height; ++row) {
				std::memcpy(out + static_cast<std::size_t>(row) * bytesPerRow,
					    static_cast<const std::uint8_t*>(mapped.pData)
						    + static_cast<std::size_t>(row) * mapped.RowPitch,
					    bytesPerRow);
			}
		}
		context_.deviceContext()->Unmap(staging, subresource);
	}
	staging->Release();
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
	D3D11_BUFFER_DESC desc {};
	source->buffer->GetDesc(&desc);
	D3D11_BUFFER_DESC stagingDesc = desc;
	stagingDesc.Usage = D3D11_USAGE_STAGING;
	stagingDesc.BindFlags = 0;
	stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	stagingDesc.MiscFlags = 0;
	ID3D11Buffer* staging = nullptr;
	if (FAILED(context_.device()->CreateBuffer(&stagingDesc, nullptr, &staging)) || staging == nullptr) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateBuffer(staging) failed");
	}
	context_.deviceContext()->CopyResource(staging, source->buffer);
	D3D11_MAPPED_SUBRESOURCE mapped {};
	Kld::HalStatus status = Kld::HalOk;
	if (FAILED(context_.deviceContext()->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
		status = fail(Kld::HalStatusCode::BackendError, "Map(staging) failed");
	} else {
		op.callback(static_cast<const std::uint8_t*>(mapped.pData) + op.offset, op.size,
			    op.userData);
		context_.deviceContext()->Unmap(staging, 0);
	}
	staging->Release();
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

Kld::HalStatus CommandExecutor::bindTile(const Kld::OpBindTile& op)
{
	if (texture(op.texture) == nullptr) {
		return failInvalidHandle("texture", op.texture);
	}
	// A tiled resource's tile layout is defined by `GetResourceTiling`, and `UpdateTiles` maps it;
	// the HAL counts tiles in its own units, so a faithful implementation needs that conversion.
	// Until that exists the backend refuses instead of committing the wrong pages.
	return failUnsupported("the Direct3D 11 executor has no tile-mapping path yet, so a tiled "
			       "(sparse) resource cannot be populated through BindTile");
}

}
