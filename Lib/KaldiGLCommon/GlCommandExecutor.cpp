/**
 * @file GlCommandExecutor.cpp
 * @brief Core of the OpenGL command executor: lifetime, dispatch, state, frames.
 *
 * Resource handlers live in `GlExecutorResources.cpp`, pipeline/binding/draw
 * handlers in `GlExecutorPipelines.cpp`, and transfer/query handlers in
 * `GlExecutorTransfer.cpp`; this unit owns the dispatch itself because the
 * computed-goto structure requires every handler label in one function.
 */
#include "GlCommandExecutor.hpp"
#include "GlCapabilities.hpp"
#include "GlExecutorMapping.hpp"
#include <Kaldi/KldDispatch.hpp>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace KALDIGL_NS {

#if !KALDIGL_IS_GLES && !defined(GL_DEPTH_BITS)
// glad's desktop header is generated without the default-framebuffer bit-depth
// constants, although glGetIntegerv accepts them in every GL 3.0+ core profile.
// The values are the stable ones from the GL specification.
#define GL_DEPTH_BITS 0x0D56
#define GL_STENCIL_BITS 0x0D57
#endif

namespace {

/** @brief Maps a handler call onto one dispatch arm, aborting on failure. */
#define KALDI_GL_HANDLER_PAYLOAD(Name, payload, handler) \
	KLD_DISPATCH_ON(Name) \
	{ \
		lastOpcode_ = kldIp->opcode; \
		kldStatus = handler(kldIp->opt.payload); \
		if (kldStatus.ok()) { \
			++executedCommands_; \
			KLD_DISPATCH_NEXT(); \
		} else { \
			KLD_DISPATCH_ABORT(); \
		} \
	}

/** @brief Maps a handler whose payload member is named after the opcode. */
#define KALDI_GL_HANDLER(Name, handler) KALDI_GL_HANDLER_PAYLOAD(Name, op##Name, handler)

} // namespace

CommandExecutor::CommandExecutor(Context& context, const Kld::HalCapabilities& capabilities,
				 const ExecutorConfig& config)
	: context_(context)
	, capabilities_(capabilities)
	, config_(config)
{
	debugLabelsEnabled_ = config_.debugLabels && glPushDebugGroup != nullptr && glPopDebugGroup != nullptr;
	anisotropyEnabled_ = config_.maxAnisotropy > 0.0f && hasGlExtension("GL_EXT_texture_filter_anisotropic");
	// The three optional capabilities the newer commands need. Each is a context property, so it
	// is asked once here instead of on every command that depends on it.
#if KALDIGL_IS_GLES
	// `EXT_sparse_texture` is the ES spelling; the mesh-shader and conservative-raster NV
	// extensions are desktop-only, so they stay off.
	sparseTextureEnabled_ = detail::hasTexturePageCommitment()
		&& hasGlExtension("GL_EXT_sparse_texture");
#else
	sparseTextureEnabled_ = detail::hasTexturePageCommitment()
		&& hasGlExtension("GL_ARB_sparse_texture");
	meshShaderEnabled_ = glDrawMeshTasksNV != nullptr && hasGlExtension("GL_NV_mesh_shader");
	conservativeRasterEnabled_ = hasGlExtension("GL_NV_conservative_raster");
#endif
#if KALDIGL_IS_GLES
	timestampQueriesEnabled_ = glQueryCounterEXT != nullptr && glGetQueryObjectui64vEXT != nullptr;
#else
	timestampQueriesEnabled_ = glQueryCounter != nullptr && glGetQueryObjectui64v != nullptr;
#endif
	maxTextureUnits_ = static_cast<GLint>(capabilities_.maxSampledTextureBindings);
	maxImageUnits_ = static_cast<GLint>(capabilities_.maxStorageImageBindings);
	vertexBindings_.resize(std::max<std::size_t>(capabilities_.maxVertexBuffers, 16));

	glGenFramebuffers(1, &scratchReadFramebuffer_);
	glGenFramebuffers(1, &scratchDrawFramebuffer_);
	glGenVertexArrays(1, &defaultVertexArray_);
	if (scratchReadFramebuffer_ == 0 || scratchDrawFramebuffer_ == 0 || defaultVertexArray_ == 0) {
		throw std::runtime_error("GlCommandExecutor: internal scratch GL objects could not be created");
	}
	glBindVertexArray(defaultVertexArray_);
}

CommandExecutor::~CommandExecutor()
{
	releaseAll();
}

void CommandExecutor::releaseAll() noexcept
{
	if (glDeleteTextures == nullptr) {
		return;
	}
	for (auto& entry : buffers_) {
		glDeleteBuffers(1, &entry.second.name);
	}
	for (auto& entry : textures_) {
		glDeleteTextures(1, &entry.second.name);
	}
	for (auto& entry : images_) {
		glDeleteTextures(1, &entry.second.name);
	}
	for (auto& entry : samplers_) {
		glDeleteSamplers(1, &entry.second.name);
	}
	for (auto& entry : framebuffers_) {
		glDeleteFramebuffers(1, &entry.second.name);
	}
	const auto releasePipeline = [](GlPipelineObject& object) {
		if (object.vao != 0) {
			glDeleteVertexArrays(1, &object.vao);
			object.vao = 0;
		}
		if (object.program != 0) {
			glDeleteProgram(object.program);
			object.program = 0;
		}
	};
	for (auto& entry : pipelines_) {
		releasePipeline(entry.second);
	}
	for (auto& entry : computePipelines_) {
		releasePipeline(entry.second);
	}
	for (auto& entry : vertexArrays_) {
		glDeleteVertexArrays(1, &entry.second.name);
	}
	for (auto& entry : fences_) {
		if (entry.second.sync != nullptr) {
			glDeleteSync(entry.second.sync);
		}
	}
	for (auto& entry : queryPools_) {
		if (!entry.second.queries.empty()) {
			glDeleteQueries(static_cast<GLsizei>(entry.second.queries.size()),
					entry.second.queries.data());
		}
	}
	buffers_.clear();
	textures_.clear();
	images_.clear();
	samplers_.clear();
	framebuffers_.clear();
	pipelines_.clear();
	computePipelines_.clear();
	vertexArrays_.clear();
	fences_.clear();
	queryPools_.clear();
	vertexBindings_.assign(vertexBindings_.size(), VertexBindingState{});
	activeVertexBindingCount_ = 0u;
	indexBinding_ = IndexBindingState{};
	streamOutputActive_ = false;
	streamOutputQueryPool_ = 0;
	currentProgram_ = 0;
	currentVertexArray_ = 0;
	boundPipeline_ = 0;
	boundComputePipeline_ = 0;
	boundFramebuffer_ = Kld::DefaultFramebuffer;
	debugLabelDepth_ = 0;
	frameActive_ = false;
	resetStateCache();
	for (GLuint* framebuffer : { &scratchReadFramebuffer_, &scratchDrawFramebuffer_ }) {
		if (*framebuffer != 0) {
			glDeleteFramebuffers(1, framebuffer);
			*framebuffer = 0;
		}
	}
	if (defaultVertexArray_ != 0) {
		glDeleteVertexArrays(1, &defaultVertexArray_);
		defaultVertexArray_ = 0;
	}
}

std::string CommandExecutor::formatBreadcrumb() const
{
	std::string result;
	for (std::size_t i = 0; i < debugBreadcrumbStack_.size(); ++i) {
		if (i > 0) {
			result.push_back('/');
		}
		result += debugBreadcrumbStack_[i];
	}
	if (!lastMarker_.empty()) {
		if (!result.empty()) {
			result += " | ";
		}
		result += lastMarker_;
	}
	const char* opName = Kld::opcodeName(lastOpcode_);
	if (opName != nullptr) {
		if (!result.empty()) {
			result += " | ";
		}
		result += "op=";
		result += opName;
	}
	return result;
}

Kld::HalStatus CommandExecutor::fail(Kld::HalStatusCode code, std::string message)
{
	lastBreadcrumb_ = formatBreadcrumb();
	message_ = std::move(message);
	if (!lastBreadcrumb_.empty()) {
		message_ += " [breadcrumb: ";
		message_ += lastBreadcrumb_;
		message_ += "]";
	}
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
	return buffers_.find(id) != buffers_.end() || textures_.find(id) != textures_.end()
		|| images_.find(id) != images_.end() || samplers_.find(id) != samplers_.end()
		|| framebuffers_.find(id) != framebuffers_.end() || pipelines_.find(id) != pipelines_.end()
		|| computePipelines_.find(id) != computePipelines_.end() || fences_.find(id) != fences_.end()
		|| queryPools_.find(id) != queryPools_.end() || vertexArrays_.find(id) != vertexArrays_.end()
		|| swapchains_.find(id) != swapchains_.end();
}

GlBufferObject* CommandExecutor::buffer(Kld::HandleId id)
{
	const auto found = buffers_.find(id);
	return found == buffers_.end() ? nullptr : &found->second;
}

GlTextureObject* CommandExecutor::texture(Kld::HandleId id)
{
	const auto found = textures_.find(id);
	return found == textures_.end() ? nullptr : &found->second;
}

GlTextureObject* CommandExecutor::image(Kld::HandleId id)
{
	const auto found = images_.find(id);
	return found == images_.end() ? nullptr : &found->second;
}

GlSamplerObject* CommandExecutor::sampler(Kld::HandleId id)
{
	const auto found = samplers_.find(id);
	return found == samplers_.end() ? nullptr : &found->second;
}

GlFramebufferObject* CommandExecutor::framebuffer(Kld::HandleId id)
{
	const auto found = framebuffers_.find(id);
	return found == framebuffers_.end() ? nullptr : &found->second;
}

GlPipelineObject* CommandExecutor::pipeline(Kld::HandleId id)
{
	const auto found = pipelines_.find(id);
	return found == pipelines_.end() ? nullptr : &found->second;
}

GlPipelineObject* CommandExecutor::computePipeline(Kld::HandleId id)
{
	const auto found = computePipelines_.find(id);
	return found == computePipelines_.end() ? nullptr : &found->second;
}

GlFenceObject* CommandExecutor::fence(Kld::HandleId id)
{
	const auto found = fences_.find(id);
	return found == fences_.end() ? nullptr : &found->second;
}

GlQueryPoolObject* CommandExecutor::queryPool(Kld::HandleId id)
{
	const auto found = queryPools_.find(id);
	return found == queryPools_.end() ? nullptr : &found->second;
}

GLuint CommandExecutor::textureName(Kld::HandleId id) const
{
	const auto found = textures_.find(id);
	return found == textures_.end() ? 0 : found->second.name;
}

GLuint CommandExecutor::imageName(Kld::HandleId id) const
{
	const auto found = images_.find(id);
	return found == images_.end() ? 0 : found->second.name;
}

GLbitfield CommandExecutor::barrierBits(std::uint32_t destinationStages,
					std::uint32_t destinationAccess) const
{
	return detail::memoryBarrierBits(destinationStages, destinationAccess);
}

Kld::HalStatus CommandExecutor::process(std::span<const Kld::GfxOp> commands)
{
	if (glGetIntegerv == nullptr) {
		return fail(Kld::HalStatusCode::InitializationFailed, "GL entry points are not loaded");
	}
	if (commands.empty()) {
		return Kld::HalOk;
	}
	context_.makeCurrent();

	KLD_DISPATCH_RUN(commands, KLD_OPCODE_LIST);
	KALDI_GL_HANDLER(CreateBufferObject, createBuffer)
	KALDI_GL_HANDLER_PAYLOAD(DestroyBufferObject, opDestroy, destroyBuffer)
	KALDI_GL_HANDLER(CreateVertexArrayObject, createVertexArray)
	KALDI_GL_HANDLER(CreateTexture1D, createTexture1D)
	KALDI_GL_HANDLER(CreateTexture2D, createTexture2D)
	KALDI_GL_HANDLER(CreateCompressedTexture2D, createCompressedTexture2D)
	KALDI_GL_HANDLER(CreateTexture2DFromDecodeTarget, createTextureFromDecodeTarget)
	KALDI_GL_HANDLER(CreateTexture3D, createTexture3D)
	KALDI_GL_HANDLER_PAYLOAD(DestroyTexture, opDestroy, destroyTexture)
	KALDI_GL_HANDLER(CreateSampler, createSampler)
	KALDI_GL_HANDLER_PAYLOAD(DestroySampler, opDestroy, destroySampler)
	KALDI_GL_HANDLER(CreateImage2D, createImage2D)
	KALDI_GL_HANDLER(DestroyImage, destroyImage)
	KALDI_GL_HANDLER(CreateFramebuffer, createFramebuffer)
	KALDI_GL_HANDLER(DestroyFramebuffer, destroyFramebuffer)
	KALDI_GL_HANDLER(BindFramebuffer, bindFramebuffer)
	KALDI_GL_HANDLER(BeginFrame, beginFrame)
	KALDI_GL_HANDLER(EndFrame, endFrame)
	KALDI_GL_HANDLER(ClearColorAttachment, clearColorAttachment)
	KALDI_GL_HANDLER(ClearDepthStencilAttachment, clearDepthStencilAttachment)
	KALDI_GL_HANDLER(Present, present)
	KALDI_GL_HANDLER(CreatePipeline, createPipeline)
	KALDI_GL_HANDLER(DestroyPipeline, destroyPipeline)
	KALDI_GL_HANDLER(BindPipeline, bindPipeline)
	KALDI_GL_HANDLER(BindTexture, bindTexture)
	KALDI_GL_HANDLER(BindSampler, bindSampler)
	KALDI_GL_HANDLER(BindUniformBuffer, bindUniformBuffer)
	KALDI_GL_HANDLER(BindVertexBuffer, bindVertexBuffer)
	KALDI_GL_HANDLER(BindIndexBuffer, bindIndexBuffer)
	KALDI_GL_HANDLER(DrawTriangles, drawTriangles)
	KALDI_GL_HANDLER(DrawIndexedTriangles, drawIndexedTriangles)
	KALDI_GL_HANDLER(DrawLines, drawLines)
	KALDI_GL_HANDLER(DrawIndexedLines, drawIndexedLines)
	KALDI_GL_HANDLER(ResizeBufferObject, resizeBuffer)
	KALDI_GL_HANDLER(UpdateBufferObject, updateBuffer)
	KALDI_GL_HANDLER(MapBufferObject, mapBuffer)
	KALDI_GL_HANDLER(ResizeTexture2D, resizeTexture2D)
	KALDI_GL_HANDLER(UpdateTexture2D, updateTexture2D)
	KALDI_GL_HANDLER(UpdateCompressedTexture2D, updateCompressedTexture2D)
	KALDI_GL_HANDLER(BlitTexture2D, blitTexture2D)
	KALDI_GL_HANDLER(GenerateTextureMipmaps, generateTextureMipmaps)
	KALDI_GL_HANDLER(ResizeImage2D, resizeImage2D)
	KALDI_GL_HANDLER(UpdateImage2D, updateImage2D)
	KALDI_GL_HANDLER(BlitImage2D, blitImage2D)
	KALDI_GL_HANDLER(SetViewport, setViewport)
	KALDI_GL_HANDLER(SetScissor, setScissor)
	KALDI_GL_HANDLER(SetBlendState, setBlendState)
	KALDI_GL_HANDLER(SetDepthStencilState, setDepthStencilState)
	KALDI_GL_HANDLER(SetRasterizerState, setRasterizerState)
	KALDI_GL_HANDLER(TransitionResource, transitionResource)
	KALDI_GL_HANDLER(BufferBarrier, bufferBarrier)
	KALDI_GL_HANDLER(ImageBarrier, imageBarrier)
	KALDI_GL_HANDLER(CreateFence, createFence)
	KALDI_GL_HANDLER(DestroyFence, destroyFence)
	KALDI_GL_HANDLER(SignalFence, signalFence)
	KALDI_GL_HANDLER(WaitFence, waitFence)
	KALDI_GL_HANDLER(CreateComputePipeline, createComputePipeline)
	KALDI_GL_HANDLER(DestroyComputePipeline, destroyComputePipeline)
	KALDI_GL_HANDLER(BindComputePipeline, bindComputePipeline)
	KALDI_GL_HANDLER(DispatchCompute, dispatchCompute)
	KALDI_GL_HANDLER(DispatchComputeIndirect, dispatchComputeIndirect)
	KALDI_GL_HANDLER(DrawIndirect, drawIndirect)
	KALDI_GL_HANDLER(DrawIndexedIndirect, drawIndexedIndirect)
	KALDI_GL_HANDLER(CreateQueryPool, createQueryPool)
	KALDI_GL_HANDLER(DestroyQueryPool, destroyQueryPool)
	KALDI_GL_HANDLER(ResetQueryPool, resetQueryPool)
	KALDI_GL_HANDLER(BeginQuery, beginQuery)
	KALDI_GL_HANDLER(EndQuery, endQuery)
	KALDI_GL_HANDLER(WriteTimestamp, writeTimestamp)
	KALDI_GL_HANDLER(DebugLabelBegin, debugLabelBegin)
	KALDI_GL_HANDLER(DebugLabelEnd, debugLabelEnd)
	KALDI_GL_HANDLER(DebugMarker, debugMarker)
	KALDI_GL_HANDLER(CopyBuffer, copyBuffer)
	KALDI_GL_HANDLER(CopyBufferToImage2D, copyBufferToImage2D)
	KALDI_GL_HANDLER(CopyImage2DToBuffer, copyImage2DToBuffer)
	KALDI_GL_HANDLER(CopyImage2D, copyImage2D)
	KALDI_GL_HANDLER(ReadBuffer, readBuffer)
	KALDI_GL_HANDLER(ReadImage2D, readImage2D)
	KALDI_GL_HANDLER(ReadQueryResults, readQueryResults)
	KALDI_GL_HANDLER(CreateTextureCube, createTextureCube)
	KALDI_GL_HANDLER(UpdateTextureCubeFace, updateTextureCubeFace)
	KALDI_GL_HANDLER(CreateTexture2DArray, createTexture2DArray)
	KALDI_GL_HANDLER(UpdateTexture2DArray, updateTexture2DArray)
	KALDI_GL_HANDLER(CreateMultisampledImage2D, createMultisampledImage2D)
	KALDI_GL_HANDLER(ResolveImage2D, resolveImage2D)
	KALDI_GL_HANDLER(BindStorageBuffer, bindStorageBuffer)
	KALDI_GL_HANDLER(BindStorageImage, bindStorageImage)
	KALDI_GL_HANDLER(DrawTrianglesInstanced, drawTrianglesInstanced)
	KALDI_GL_HANDLER(DrawIndexedTrianglesInstanced, drawIndexedTrianglesInstanced)
	KALDI_GL_HANDLER(DrawLinesInstanced, drawLinesInstanced)
	KALDI_GL_HANDLER(DrawIndexedLinesInstanced, drawIndexedLinesInstanced)
	KALDI_GL_HANDLER(CreateSwapchain, createSwapchain)
	KALDI_GL_HANDLER(DestroySwapchain, destroySwapchain)
	KALDI_GL_HANDLER(ResizeSwapchain, resizeSwapchain)
	KALDI_GL_HANDLER(AcquireSwapchainImage, acquireSwapchainImage)
	KALDI_GL_HANDLER(PresentSwapchain, presentSwapchain)
	KALDI_GL_HANDLER(BeginRenderPass, beginRenderPass)
	KALDI_GL_HANDLER(EndRenderPass, endRenderPass)
	KALDI_GL_HANDLER(NextSubpass, nextSubpass)
	KALDI_GL_HANDLER(DrawPatches, drawPatches)
	KALDI_GL_HANDLER(BindTile, bindTile)
	KALDI_GL_HANDLER(DispatchMesh, dispatchMesh)
	KALDI_GL_HANDLER(BeginStreamOutput, beginStreamOutput)
	KALDI_GL_HANDLER(EndStreamOutput, endStreamOutput)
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

Kld::HalStatus CommandExecutor::setViewport(const Kld::OpSetViewport& op)
{
	if (hasCachedViewport_ && std::memcmp(&cachedViewport_, &op, sizeof(op)) == 0) {
		return Kld::HalOk;
	}
	glViewport(static_cast<GLint>(op.x), static_cast<GLint>(op.y),
		   static_cast<GLsizei>(op.width), static_cast<GLsizei>(op.height));
	glDepthRangef(op.minDepth, op.maxDepth);
	cachedViewport_ = op;
	hasCachedViewport_ = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setScissor(const Kld::OpSetScissor& op)
{
	// Kaldi has no separate "enable scissor test" command, so using a scissor
	// rectangle implies the test is on.
	if (!scissorEnabled_) {
		glEnable(GL_SCISSOR_TEST);
		scissorEnabled_ = true;
	}
	if (hasCachedScissor_ && std::memcmp(&cachedScissor_, &op, sizeof(op)) == 0) {
		return Kld::HalOk;
	}
	glScissor(op.x, op.y, static_cast<GLsizei>(op.width), static_cast<GLsizei>(op.height));
	cachedScissor_ = op;
	hasCachedScissor_ = true;
	return Kld::HalOk;
}

void CommandExecutor::activateTextureUnit(GLuint unit) noexcept
{
	if (!hasActiveTextureUnit_ || activeTextureUnit_ != unit) {
		glActiveTexture(GL_TEXTURE0 + unit);
		activeTextureUnit_ = unit;
		hasActiveTextureUnit_ = true;
	}
}

void CommandExecutor::resetStateCache() noexcept
{
	hasActiveTextureUnit_ = false;
	boundTextures_.fill(CachedTextureBinding {});
	boundSamplers_.fill(0u);
	boundUbos_.fill(CachedBufferRange {});
	boundSsbos_.fill(CachedBufferRange {});
	boundIndexBufferVao_ = 0;
	boundIndexBufferName_ = 0;
	hasBoundFramebuffer_ = false;
	hasCachedViewport_ = false;
	cachedViewport_ = Kld::OpSetViewport {};
	hasCachedScissor_ = false;
	scissorEnabled_ = false;
	cachedScissor_ = Kld::OpSetScissor {};
	hasCachedBlend_ = false;
	cachedBlend_ = Kld::OpSetBlendState {};
	hasCachedDepthStencil_ = false;
	cachedDepthStencil_ = Kld::OpSetDepthStencilState {};
	hasCachedRasterizer_ = false;
	cachedRasterizer_ = Kld::OpSetRasterizerState {};
	pendingBarrierMask_ = 0;
}

Kld::HalStatus CommandExecutor::setBlendState(const Kld::OpSetBlendState& op)
{
	if (hasCachedBlend_ && std::memcmp(&cachedBlend_, &op, sizeof(op)) == 0) {
		return Kld::HalOk;
	}
	if (op.enabled) {
		glEnable(GL_BLEND);
	} else {
		glDisable(GL_BLEND);
	}
	glBlendFuncSeparate(detail::blendFactor(op.srcColor), detail::blendFactor(op.dstColor),
			    detail::blendFactor(op.srcAlpha), detail::blendFactor(op.dstAlpha));
	glBlendEquationSeparate(detail::blendOp(op.colorOp), detail::blendOp(op.alphaOp));
	glColorMask((op.colorWriteMask & Kld::COLOR_WRITE_RED) != 0,
		    (op.colorWriteMask & Kld::COLOR_WRITE_GREEN) != 0,
		    (op.colorWriteMask & Kld::COLOR_WRITE_BLUE) != 0,
		    (op.colorWriteMask & Kld::COLOR_WRITE_ALPHA) != 0);
	// Alpha-to-coverage replaces the coverage mask with the fragment's alpha, which is what gives
	// a cut-out edge antialiasing without a multisample resolve pass.
	if (op.alphaToCoverage) {
		glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
	} else {
		glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
	}
#if KALDIGL_IS_GLES
	if (op.logicalOpEnabled) {
		return failUnsupported("OpenGL ES has no logical blending; use arithmetic blend state");
	}
#else
	// `GL_COLOR_LOGIC_OP` *replaces* the colour combine. The arithmetic fields above stay
	// meaningful for alpha, exactly as Direct3D's logical blend leaves alpha alone.
	if (op.logicalOpEnabled) {
		glEnable(GL_COLOR_LOGIC_OP);
		glLogicOp(detail::logicOp(op.logicalOp));
	} else {
		glDisable(GL_COLOR_LOGIC_OP);
	}
#endif
	cachedBlend_ = op;
	hasCachedBlend_ = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setDepthStencilState(const Kld::OpSetDepthStencilState& op)
{
	if (hasCachedDepthStencil_ && std::memcmp(&cachedDepthStencil_, &op, sizeof(op)) == 0) {
		return Kld::HalOk;
	}
	if (op.depthTestEnabled) {
		glEnable(GL_DEPTH_TEST);
	} else {
		glDisable(GL_DEPTH_TEST);
	}
	glDepthMask(op.depthWriteEnabled ? GL_TRUE : GL_FALSE);
	glDepthFunc(detail::compareOp(op.depthCompare));
	if (op.stencilTestEnabled) {
		glEnable(GL_STENCIL_TEST);
	} else {
		glDisable(GL_STENCIL_TEST);
	}
	const auto applyFace = [](GLenum face, const Kld::StencilFaceState& state) {
		glStencilFuncSeparate(face, detail::compareOp(state.compareOp),
				      static_cast<GLint>(state.reference),
				      static_cast<GLuint>(state.compareMask));
		glStencilMaskSeparate(face, static_cast<GLuint>(state.writeMask));
		glStencilOpSeparate(face, detail::stencilOp(state.failOp),
				    detail::stencilOp(state.depthFailOp),
				    detail::stencilOp(state.passOp));
	};
	applyFace(GL_FRONT, op.front);
	applyFace(GL_BACK, op.back);
	cachedDepthStencil_ = op;
	hasCachedDepthStencil_ = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::setRasterizerState(const Kld::OpSetRasterizerState& op)
{
	if (hasCachedRasterizer_ && std::memcmp(&cachedRasterizer_, &op, sizeof(op)) == 0) {
		return Kld::HalOk;
	}
	const GLenum face = detail::cullFace(op.cullMode);
	if (face == 0) {
		glDisable(GL_CULL_FACE);
	} else {
		glEnable(GL_CULL_FACE);
		glCullFace(face);
	}
	glFrontFace(detail::frontFace(op.frontFace));
#if !KALDIGL_IS_GLES
	switch (op.polygonMode) {
		case Kld::PolygonMode::Fill: glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); break;
		case Kld::PolygonMode::Line: glPolygonMode(GL_FRONT_AND_BACK, GL_LINE); break;
		case Kld::PolygonMode::Point: glPolygonMode(GL_FRONT_AND_BACK, GL_POINT); break;
	}
	if (op.depthClampEnabled) {
		glEnable(GL_DEPTH_CLAMP);
	} else {
		glDisable(GL_DEPTH_CLAMP);
	}
#else
	if (op.polygonMode != Kld::PolygonMode::Fill) {
		return failUnsupported("OpenGL ES has no glPolygonMode; only fill rasterisation is available");
	}
	if (op.depthClampEnabled) {
		return failUnsupported("OpenGL ES has no depth clamp");
	}
#endif
	// Conservative rasterisation only exists as an NV extension in this loader, and it only
	// overestimates: a pixel is covered if the triangle touches it. Underestimation is a separate
	// extension (`GL_NV_conservative_raster_underestimation`), so it is refused rather than
	// silently rasterising the wrong thing.
	switch (op.conservativeRaster) {
		case Kld::ConservativeRasterMode::Off:
			if (conservativeRasterEnabled_) {
				glDisable(detail::kConservativeRasterization);
			}
			break;
		case Kld::ConservativeRasterMode::Overestimate:
			if (!conservativeRasterEnabled_) {
				return failUnsupported(
					"conservative rasterisation needs GL_NV_conservative_raster");
			}
			glEnable(detail::kConservativeRasterization);
			break;
		case Kld::ConservativeRasterMode::Underestimate:
			return failUnsupported("GL_NV_conservative_raster can only overestimate; "
					       "underestimation needs "
					       "GL_NV_conservative_raster_underestimation");
	}
	// "UAV-only rendering" needs a rasterisation sample count that does not come from a render
	// target. GL has no forced sample count at all: the sample count is a property of the
	// framebuffer, so a non-zero value here cannot be honoured.
	if (op.forcedSampleCount != 0) {
		return failUnsupported("OpenGL takes the sample count from the framebuffer; there is no "
				       "forced sample count for target-less rasterisation");
	}
	// Per-draw shading rate is `NV_shading_rate_image`/`VK_KHR_fragment_shading_rate` territory;
	// the NV extension needs a shading-rate image bound and is not part of this loader.
	if (op.shadingRate != Kld::ShadingRate::Default) {
		return failUnsupported("per-draw shading rate needs an API this backend does not expose "
				       "(GL has no core equivalent of a variable-rate shading attachment)");
	}
	// Rasterizer-ordered views are a shader-declared guarantee in GL
	// (`ARB_fragment_shader_interlock`), not pipeline state a draw can switch on.
	if (op.rasterizerOrderedViews) {
		return failUnsupported("rasterizer-ordered views are declared by the fragment shader in "
				       "OpenGL (ARB_fragment_shader_interlock), not by draw state");
	}
	if (op.depthBiasEnabled) {
		glEnable(GL_POLYGON_OFFSET_FILL);
		// GL has one constant and one slope factor; Kaldi's depthBiasClamp has no
		// OpenGL equivalent and is ignored (documented).
		glPolygonOffset(op.depthBiasSlopeFactor, op.depthBiasConstantFactor);
	} else {
		glDisable(GL_POLYGON_OFFSET_FILL);
	}
	cachedRasterizer_ = op;
	hasCachedRasterizer_ = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindFramebuffer(const Kld::OpBindFramebuffer& op)
{
	if (hasBoundFramebuffer_ && boundFramebuffer_ == op.id) {
		return Kld::HalOk;
	}
	if (op.id == Kld::DefaultFramebuffer) {
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		boundFramebuffer_ = op.id;
		hasBoundFramebuffer_ = true;
		return Kld::HalOk;
	}
	GlFramebufferObject* target = framebuffer(op.id);
	if (target == nullptr) {
		return failInvalidHandle("framebuffer", op.id);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, target->name);
	boundFramebuffer_ = op.id;
	hasBoundFramebuffer_ = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::beginFrame(const Kld::OpBeginFrame& op)
{
	Kld::HalStatus status = bindFramebuffer(Kld::OpBindFramebuffer { op.framebuffer });
	if (!status.ok()) {
		return status;
	}
	resetStateCache();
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
	glClearBufferfv(GL_COLOR, static_cast<GLint>(op.colorAttachmentIndex), op.color);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::clearDepthStencilAttachment(
	const Kld::OpClearDepthStencilAttachment& op)
{
	Kld::HalStatus status = bindFramebuffer(Kld::OpBindFramebuffer { op.framebuffer });
	if (!status.ok()) {
		return status;
	}
	const GLint stencil = static_cast<GLint>(op.stencil);
	if (op.clearDepth && op.clearStencil) {
		glClearBufferfi(GL_DEPTH_STENCIL, 0, op.depth, stencil);
	} else if (op.clearDepth) {
		glClearBufferfv(GL_DEPTH, 0, &op.depth);
	} else if (op.clearStencil) {
		glClearBufferiv(GL_STENCIL, 0, &stencil);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::present(const Kld::OpPresent& op)
{
	if (op.framebuffer != Kld::DefaultFramebuffer) {
		return failUnsupported("Present only supports the backend-owned default framebuffer");
	}
	try {
		context_.swapBuffers();
	} catch (const std::exception& error) {
		frameActive_ = false;
		return fail(Kld::HalStatusCode::SwapchainLost, error.what());
	}
	frameActive_ = false;
	return Kld::HalOk;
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
	// GL has no resource states. The destination stage still needs visibility of
	// earlier writes, which is exactly what glMemoryBarrier provides.
	const GLbitfield bits = barrierBits(op.destinationStages, Kld::ACCESS_NONE);
	const GLbitfield needed = bits & ~pendingBarrierMask_;
	if (needed != 0) {
		glMemoryBarrier(needed);
		pendingBarrierMask_ |= needed;
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bufferBarrier(const Kld::OpBufferBarrier& op)
{
	if (buffer(op.buffer) == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	const GLbitfield bits = barrierBits(op.destinationStages, op.destinationAccess);
	const GLbitfield needed = bits & ~pendingBarrierMask_;
	if (needed != 0) {
		glMemoryBarrier(needed);
		pendingBarrierMask_ |= needed;
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::imageBarrier(const Kld::OpImageBarrier& op)
{
	if (image(op.image) == nullptr && texture(op.image) == nullptr) {
		return failInvalidHandle("image", op.image);
	}
	const GLbitfield bits = barrierBits(op.destinationStages, op.destinationAccess);
	const GLbitfield needed = bits & ~pendingBarrierMask_;
	if (needed != 0) {
		glMemoryBarrier(needed);
		pendingBarrierMask_ |= needed;
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugLabelBegin(const Kld::OpDebugLabelBegin& op)
{
	debugBreadcrumbStack_.emplace_back(op.name != nullptr ? op.name : "");
	if (!debugLabelsEnabled_) {
		return Kld::HalOk;
	}
	// GL debug groups carry a name, not a colour; op.color is intentionally unused.
	glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, op.name != nullptr ? op.name : "");
	++debugLabelDepth_;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugLabelEnd(const Kld::OpDebugLabelEnd&)
{
	if (!debugBreadcrumbStack_.empty()) {
		debugBreadcrumbStack_.pop_back();
	}
	if (debugLabelsEnabled_ && debugLabelDepth_ > 0) {
		glPopDebugGroup();
		--debugLabelDepth_;
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::debugMarker(const Kld::OpDebugMarker& op)
{
	lastMarker_ = op.name != nullptr ? op.name : "";
	if (!debugLabelsEnabled_) {
		return Kld::HalOk;
	}
	glDebugMessageInsert(GL_DEBUG_SOURCE_APPLICATION, GL_DEBUG_TYPE_MARKER, 0,
			     GL_DEBUG_SEVERITY_NOTIFICATION, -1,
			     op.name != nullptr ? op.name : "");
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
	if (isHandleInUse(op.id) || swapchains_.count(op.id) != 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "swapchain handle is already in use");
	}
	if (descriptor.nativeSurface != nullptr) {
		return failUnsupported("GL presents through the context's own drawable; pass a null "
				       "native surface");
	}
	if (descriptor.presentMode == Kld::PresentMode::Mailbox) {
		return failUnsupported("OpenGL has no mailbox present mode; use Fifo or Immediate "
				       "(the swap interval itself belongs to the platform layer)");
	}
	if (descriptor.colorFormat == Kld::TextureFormat::INVALID) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the swapchain descriptor needs a color format");
	}
	for (std::uint32_t index = 0; index < descriptor.imageBindingCount; ++index) {
		const Kld::SwapchainImageBinding& binding = descriptor.imageBindings[index];
		if (binding.colorImage != 0 || binding.depthStencilImage != 0
		    || binding.framebuffer != 0) {
			return failUnsupported("GL exposes a single backend-owned image; leave the "
					       "swapchain image bindings zero");
		}
	}
	GLint depthBits = 0;
	GLint stencilBits = 0;
	glGetIntegerv(GL_DEPTH_BITS, &depthBits);
	glGetIntegerv(GL_STENCIL_BITS, &stencilBits);
	const bool hasDepthStencil = depthBits > 0 || stencilBits > 0;
	if (descriptor.depthStencilFormat != Kld::TextureFormat::INVALID && !hasDepthStencil) {
		return failUnsupported("the drawable has no depth or stencil buffer; create the "
				       "context with one, or leave depthStencilFormat unset");
	}
	GlSwapchainObject object;
	object.width = descriptor.width;
	object.height = descriptor.height;
	if (object.width == 0 || object.height == 0) {
		GLint viewport[4] = { 0, 0, 0, 0 };
		glGetIntegerv(GL_VIEWPORT, viewport);
		if (object.width == 0 && viewport[2] > 0) {
			object.width = static_cast<std::uint16_t>(viewport[2]);
		}
		if (object.height == 0 && viewport[3] > 0) {
			object.height = static_cast<std::uint16_t>(viewport[3]);
		}
	}
	if (object.width == 0 || object.height == 0) {
		return fail(Kld::HalStatusCode::SwapchainLost,
			    "the swapchain extent is zero and the current viewport does not define one");
	}
	object.presentMode = descriptor.presentMode;
	object.depthStencil = hasDepthStencil;
	swapchains_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroySwapchain(const Kld::OpDestroySwapchain& op)
{
	if (op.id == Kld::DefaultSwapchain) {
		return Kld::HalOk; // The default target is backend-owned; nothing to destroy.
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
		// The platform owns the drawable size; there is nothing to recreate.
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
			return failUnsupported("GL exposes a single backend-owned image; leave the "
					       "swapchain image bindings zero");
		}
	}
	// Advisory only: the drawable keeps the size the window system gave it.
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
			    "GL exposes a single presentable image, so the index must be 0");
	}
	try {
		context_.swapBuffers();
	} catch (const std::exception& error) {
		found->second.acquired = false;
		frameActive_ = false;
		return fail(Kld::HalStatusCode::SwapchainLost, error.what());
	}
	found->second.acquired = false;
	frameActive_ = false;
	return Kld::HalOk;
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
			glClearBufferfv(GL_COLOR, static_cast<GLint>(attachment.colorAttachmentIndex),
					attachment.clearColor);
		}
	}
	const Kld::RenderPassDepthStencilAttachment& depthStencil = descriptor->depthStencilAttachment;
	if (depthStencil.enabled) {
		const bool clearDepth = depthStencil.depthLoadOp == Kld::AttachmentLoadOp::Clear;
		const bool clearStencil = depthStencil.stencilLoadOp == Kld::AttachmentLoadOp::Clear;
		const GLint stencil = static_cast<GLint>(depthStencil.clearStencil);
		if (clearDepth && clearStencil) {
			glClearBufferfi(GL_DEPTH_STENCIL, 0, depthStencil.clearDepth, stencil);
		} else if (clearDepth) {
			glClearBufferfv(GL_DEPTH, 0, &depthStencil.clearDepth);
		} else if (clearStencil) {
			glClearBufferiv(GL_STENCIL, 0, &stencil);
		}
	}
	// AttachmentStoreOp::DontCare is not acted on: GL cannot discard a window
	// system attachment, and for textures the write-back is deferred by the
	// driver anyway. Correctness is unaffected.
	passPlan_.begin(*descriptor);
	if (passPlan_.hasSubpasses()) {
		const Kld::HalStatus applied = applySubpassDrawBuffers();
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
		restoreFramebufferDrawBuffers();
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::nextSubpass(const Kld::OpNextSubpass&)
{
	if (!passPlan_.next()) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "NextSubpass beyond the render pass's subpass list");
	}
	return applySubpassDrawBuffers();
}

Kld::HalStatus CommandExecutor::applySubpassDrawBuffers()
{
	const std::span<const std::uint32_t> colors = passPlan_.colorAttachmentIndices();
	std::vector<GLenum> buffers;
	buffers.reserve(colors.size());
	for (const std::uint32_t index : colors) {
		buffers.push_back(GL_COLOR_ATTACHMENT0 + index);
	}
	if (buffers.empty()) {
		const GLenum none = GL_NONE;
		glDrawBuffers(1, &none);
	} else {
		glDrawBuffers(static_cast<GLsizei>(buffers.size()), buffers.data());
	}
	if (!passPlan_.inputAttachmentIndices().empty() && glMemoryBarrier != nullptr) {
		GLbitfield barrier = GL_TEXTURE_FETCH_BARRIER_BIT;
#ifdef GL_FRAMEBUFFER_BARRIER_BIT
		barrier |= GL_FRAMEBUFFER_BARRIER_BIT;
#endif
		glMemoryBarrier(barrier);
	}
	return Kld::HalOk;
}

void CommandExecutor::restoreFramebufferDrawBuffers()
{
	if (boundFramebuffer_ == Kld::DefaultFramebuffer) {
		const GLenum back = GL_BACK;
		glDrawBuffers(1, &back);
		return;
	}
	GlFramebufferObject* target = framebuffer(boundFramebuffer_);
	if (target == nullptr) {
		return;
	}
	std::vector<GLenum> buffers;
	for (const GlFramebufferAttachment& attachment : target->attachments) {
		if (attachment.role == Kld::FramebufferAttachmentRole::Color) {
			buffers.push_back(GL_COLOR_ATTACHMENT0 + attachment.index);
		}
	}
	if (buffers.empty()) {
		const GLenum none = GL_NONE;
		glDrawBuffers(1, &none);
	} else {
		glDrawBuffers(static_cast<GLsizei>(buffers.size()), buffers.data());
	}
}

}
