/**
 * @file D3D11ExecutorPipelines.cpp
 * @brief Pipeline creation, resource binding and draw handlers for the D3D11 executor.
 */
#include "D3D11CommandExecutor.hpp"
#include "D3D11Util.hpp"
#include <D3DShaderCompiler.hpp>
#include <D3DSPirvShader.hpp>
#include <algorithm>
#include <cstring>

namespace D3D11 {

namespace {

/** @brief Releases a COM pointer and nulls it. */
template <typename T>
void releaseCom(T*& object) noexcept
{
	if (object != nullptr) {
		object->Release();
		object = nullptr;
	}
}

/** @brief DXGI format of an index buffer element. */
DXGI_FORMAT indexFormat(Kld::IndexType type) noexcept
{
	return type == Kld::IndexType::Uint32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
}

/**
 * @brief Shader profile for a Kaldi stage, or null when D3D11 has no such stage.
 *
 * The template argument is the Shader Model the *HLSL translation* targets; the profiles are the
 * D3D11 ones, which cap the model at 5.0.
 */
const char* shaderProfile(Kld::ShaderStage stage) noexcept
{
	switch (stage) {
		case Kld::ShaderStage::Vertex: return "vs_5_0";
		case Kld::ShaderStage::Fragment: return "ps_5_0";
		case Kld::ShaderStage::Geometry: return "gs_5_0";
		case Kld::ShaderStage::TessControl: return "hs_5_0";
		case Kld::ShaderStage::TessEvaluation: return "ds_5_0";
		case Kld::ShaderStage::Compute: return "cs_5_0";
		case Kld::ShaderStage::Mesh:
		case Kld::ShaderStage::Amplification: return nullptr;
	}
	return nullptr;
}

/** @brief The patches topology for @p controlPoints, or `TRIANGLELIST` for 0. */
D3D11_PRIMITIVE_TOPOLOGY patchTopology(std::uint32_t controlPoints) noexcept
{
	if (controlPoints < 1 || controlPoints > 32) {
		return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
	}
	return static_cast<D3D11_PRIMITIVE_TOPOLOGY>(
		D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + (controlPoints - 1));
}

} // namespace

void CommandExecutor::releasePipeline(PipelineObject& object) noexcept
{
	releaseCom(object.inputLayout);
	releaseCom(object.domainShader);
	releaseCom(object.hullShader);
	releaseCom(object.geometryShader);
	releaseCom(object.pixelShader);
	releaseCom(object.vertexShader);
	releaseCom(object.computeShader);
}

Kld::HalStatus CommandExecutor::buildGraphicsPipeline(PipelineObject& object,
						       const Kld::OpCreatePipeline& op)
{
	if (op.shaderBinaries == nullptr || op.shaderBinaryCount == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a graphics pipeline needs at least one shader binary");
	}
	std::vector<std::uint8_t> vertexBytecode;
	std::vector<std::uint8_t> geometryBytecode;
	for (std::uint32_t index = 0; index < op.shaderBinaryCount; ++index) {
		const Kld::ShaderBinaryDescriptor& binary = op.shaderBinaries[index];
		if (binary.spirv == nullptr || binary.wordCount == 0) {
			return fail(Kld::HalStatusCode::InvalidCommand, "a shader binary has no SPIR-V words");
		}
		const char* profile = shaderProfile(binary.stage);
		if (profile == nullptr) {
			return failUnsupported("Direct3D 11 has no mesh or amplification shader stage");
		}
		std::string hlsl;
		try {
			hlsl = D3D::spirvToHlsl(binary, D3D::direct3D11Options());
		} catch (const std::exception& error) {
			return fail(Kld::HalStatusCode::ShaderCreationFailed, error.what());
		}
		D3D::HlslCompileOptions options;
		options.profile = profile;
		options.entryPoint = "main";
		const D3D::CompiledShader compiled = D3D::compileHlsl(hlsl, options);
		if (!compiled.ok) {
			return fail(Kld::HalStatusCode::ShaderCreationFailed, compiled.log);
		}
		ID3D11Device* device = context_.device();
		const auto* bytes = compiled.bytecode.data();
		const SIZE_T size = compiled.bytecode.size();
		switch (binary.stage) {
			case Kld::ShaderStage::Vertex:
				if (FAILED(device->CreateVertexShader(bytes, size, nullptr,
								     &object.vertexShader))) {
					return fail(Kld::HalStatusCode::ShaderCreationFailed,
						    "CreateVertexShader failed");
				}
				vertexBytecode = compiled.bytecode;
				break;
			case Kld::ShaderStage::Fragment:
				if (FAILED(device->CreatePixelShader(bytes, size, nullptr,
								    &object.pixelShader))) {
					return fail(Kld::HalStatusCode::ShaderCreationFailed,
						    "CreatePixelShader failed");
				}
				break;
			case Kld::ShaderStage::Geometry:
				if (FAILED(device->CreateGeometryShader(bytes, size, nullptr,
								       &object.geometryShader))) {
					return fail(Kld::HalStatusCode::ShaderCreationFailed,
						    "CreateGeometryShader failed");
				}
				geometryBytecode = compiled.bytecode;
				break;
			case Kld::ShaderStage::TessControl:
				if (FAILED(device->CreateHullShader(bytes, size, nullptr,
								   &object.hullShader))) {
					return fail(Kld::HalStatusCode::ShaderCreationFailed,
						    "CreateHullShader failed");
				}
				break;
			case Kld::ShaderStage::TessEvaluation:
				if (FAILED(device->CreateDomainShader(bytes, size, nullptr,
								     &object.domainShader))) {
					return fail(Kld::HalStatusCode::ShaderCreationFailed,
						    "CreateDomainShader failed");
				}
				break;
			default:
				break;
		}
	}
	if (object.vertexShader == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a graphics pipeline needs a vertex shader");
	}
	// Transform feedback: Direct3D declares the captured varyings when the geometry stage is
	// created, so a pipeline that captures anything gets a stream-output declaration (over its own
	// geometry stage, or over a pass-through one when it has none).
	if (op.streamOutputVaryingCount > 0) {
		if (op.streamOutputVaryings == nullptr) {
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "a stream-output pipeline needs its varying list");
		}
		std::vector<D3D11_SO_DECLARATION_ENTRY> entries(op.streamOutputVaryingCount);
		std::uint32_t derivedStride = 0;
		for (std::uint32_t varying = 0; varying < op.streamOutputVaryingCount; ++varying) {
			const Kld::StreamOutputVarying& source = op.streamOutputVaryings[varying];
			if (source.semantic == nullptr) {
				return fail(Kld::HalStatusCode::InvalidCommand,
					    "a stream-output varying has no semantic name");
			}
			if (source.componentCount < 1 || source.componentCount > 4
			    || source.startComponent + source.componentCount > 4) {
				return fail(Kld::HalStatusCode::InvalidCommand,
					    "a stream-output varying must capture one to four components, inside the "
					    "semantic");
			}
			D3D11_SO_DECLARATION_ENTRY& entry = entries[varying];
			entry.Stream = 0;
			entry.SemanticName = source.semantic;
			entry.SemanticIndex = source.semanticIndex;
			entry.StartComponent = static_cast<BYTE>(source.startComponent);
			entry.ComponentCount = static_cast<BYTE>(source.componentCount);
			entry.OutputSlot = 0;
			derivedStride += source.componentCount * 4u;
		}
		const UINT stride = op.streamOutputStride != 0 ? op.streamOutputStride : derivedStride;
		releaseCom(object.geometryShader);
		const UINT strides[1] = { stride };
		const BYTE* code = geometryBytecode.empty() ? nullptr : geometryBytecode.data();
		if (FAILED(context_.device()->CreateGeometryShaderWithStreamOutput(
				code, geometryBytecode.size(), entries.data(), op.streamOutputVaryingCount,
				strides, 1, 0, nullptr, &object.geometryShader))) {
			return fail(Kld::HalStatusCode::PipelineCreationFailed,
				    "CreateGeometryShaderWithStreamOutput failed (a varying must match a shader "
				    "output semantic)");
		}
		object.streamOutput = true;
		object.streamOutputStride = stride;
	}
	if (op.vertexInput != nullptr && !op.vertexInput->descriptors.empty()) {
		InputLayout layout = makeInputLayout(*op.vertexInput);
		if (FAILED(context_.device()->CreateInputLayout(layout.elements().data(),
								static_cast<UINT>(layout.elements().size()),
								vertexBytecode.data(), vertexBytecode.size(),
								&object.inputLayout))) {
			return fail(Kld::HalStatusCode::PipelineCreationFailed,
				    "CreateInputLayout failed (a vertex attribute format has no DXGI "
				    "equivalent, or a semantic does not match the shader)");
		}
	}
	if (op.patchControlPoints > 32) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a patch has at most 32 control points");
	}
	object.patchControlPoints = op.patchControlPoints;
	object.compute = false;
	object.name = op.name != nullptr ? op.name : "";
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::buildComputePipeline(PipelineObject& object,
						     const Kld::OpCreateComputePipeline& op)
{
	if (op.shader == nullptr || op.shader->spirv == nullptr || op.shader->wordCount == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a compute pipeline needs a SPIR-V shader");
	}
	if (op.shader->stage != Kld::ShaderStage::Compute) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a compute pipeline needs a compute shader binary");
	}
	std::string hlsl;
	try {
		hlsl = D3D::spirvToHlsl(*op.shader, D3D::direct3D11Options());
	} catch (const std::exception& error) {
		return fail(Kld::HalStatusCode::ShaderCreationFailed, error.what());
	}
	D3D::HlslCompileOptions options;
	options.profile = "cs_5_0";
	const D3D::CompiledShader compiled = D3D::compileHlsl(hlsl, options);
	if (!compiled.ok) {
		return fail(Kld::HalStatusCode::ShaderCreationFailed, compiled.log);
	}
	if (FAILED(context_.device()->CreateComputeShader(compiled.bytecode.data(),
							 compiled.bytecode.size(), nullptr,
							 &object.computeShader))) {
		return fail(Kld::HalStatusCode::ShaderCreationFailed, "CreateComputeShader failed");
	}
	object.compute = true;
	object.name = op.name != nullptr ? op.name : "";
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createPipeline(const Kld::OpCreatePipeline& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "pipeline handle is zero or already in use");
	}
	PipelineObject object;
	const Kld::HalStatus status = buildGraphicsPipeline(object, op);
	if (!status.ok()) {
		releasePipeline(object);
		return status;
	}
	// Fixed-function state the pipeline carries (`OpCreatePipeline::state`): `bindPipeline`
	// re-applies it through the same three handlers the dynamic ops use.
	if (op.state != nullptr) {
		object.fixedState = *op.state;
		object.hasFixedState = true;
	}
	pipelines_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createComputePipeline(const Kld::OpCreateComputePipeline& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "pipeline handle is zero or already in use");
	}
	PipelineObject object;
	const Kld::HalStatus status = buildComputePipeline(object, op);
	if (!status.ok()) {
		releasePipeline(object);
		return status;
	}
	computePipelines_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyPipeline(const Kld::OpDestroyPipeline& op)
{
	const auto found = pipelines_.find(op.id);
	if (found == pipelines_.end()) {
		return failInvalidHandle("pipeline", op.id);
	}
	if (boundPipeline_ == op.id) {
		boundPipeline_ = 0;
	}
	releasePipeline(found->second);
	pipelines_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyComputePipeline(const Kld::OpDestroyComputePipeline& op)
{
	const auto found = computePipelines_.find(op.id);
	if (found == computePipelines_.end()) {
		return failInvalidHandle("compute pipeline", op.id);
	}
	releasePipeline(found->second);
	computePipelines_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindPipeline(const Kld::OpBindPipeline& op)
{
	PipelineObject* object = pipeline(op.id);
	if (object == nullptr) {
		return failInvalidHandle("pipeline", op.id);
	}
	boundPipeline_ = op.id;
	ID3D11DeviceContext* context = context_.deviceContext();
	context->IASetInputLayout(object->inputLayout);
	context->VSSetShader(object->vertexShader, nullptr, 0);
	context->PSSetShader(object->pixelShader, nullptr, 0);
	context->GSSetShader(object->geometryShader, nullptr, 0);
	context->HSSetShader(object->hullShader, nullptr, 0);
	context->DSSetShader(object->domainShader, nullptr, 0);
	context->CSSetShader(nullptr, nullptr, 0);
	// A pipeline created with fixed state (`OpCreatePipeline::state`) applies it here, exactly as
	// the three `OpSet*State` handlers would - "as if recorded right before the bind". A later
	// state op still overrides the matching part.
	if (object->hasFixedState) {
		const Kld::GraphicsPipelineState& fixed = object->fixedState;
		if (Kld::HalStatus state = setBlendState(fixed.blend); !state.ok()) {
			return state;
		}
		if (Kld::HalStatus state = setDepthStencilState(fixed.depthStencil); !state.ok()) {
			return state;
		}
		if (Kld::HalStatus state = setRasterizerState(fixed.rasterizer); !state.ok()) {
			return state;
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindComputePipeline(const Kld::OpBindComputePipeline& op)
{
	PipelineObject* object = computePipeline(op.id);
	if (object == nullptr) {
		return failInvalidHandle("compute pipeline", op.id);
	}
	boundPipeline_ = 0;
	context_.deviceContext()->CSSetShader(object->computeShader, nullptr, 0);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindTexture(const Kld::OpBindTexture& op)
{
	if (capabilities_.maxSampledTextureBindings != 0
	    && op.slot >= capabilities_.maxSampledTextureBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "texture slot exceeds the probed limit");
	}
	TextureObject* object = texture(op.texture);
	if (object == nullptr) {
		// An image's colour output is sampled by a post pass; D3D11 keeps one SRV for both uses.
		object = image(op.texture);
	}
	if (object == nullptr) {
		return failInvalidHandle("texture", op.texture);
	}
	if (object->srv == nullptr) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the resource has no shader-resource view; a depth image is not sampleable");
	}
	if (op.type == Kld::TextureBindingType::ArrayTexture2D && !object->arrayTexture) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the texture was not created as a 2D array");
	}
	if (object->arrayTexture && op.type != Kld::TextureBindingType::ArrayTexture2D) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a 2D array texture must be bound as ArrayTexture2D");
	}
	ID3D11DeviceContext* context = context_.deviceContext();
	context->PSSetShaderResources(op.slot, 1, &object->srv);
	context->VSSetShaderResources(op.slot, 1, &object->srv);
	context->CSSetShaderResources(op.slot, 1, &object->srv);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindSampler(const Kld::OpBindSampler& op)
{
	if (capabilities_.maxSamplerBindings != 0 && op.slot >= capabilities_.maxSamplerBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand, "sampler slot exceeds the probed limit");
	}
	SamplerObject* object = sampler(op.sampler);
	if (object == nullptr) {
		return failInvalidHandle("sampler", op.sampler);
	}
	ID3D11DeviceContext* context = context_.deviceContext();
	context->PSSetSamplers(op.slot, 1, &object->state);
	context->VSSetSamplers(op.slot, 1, &object->state);
	context->CSSetSamplers(op.slot, 1, &object->state);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindUniformBuffer(const Kld::OpBindUniformBuffer& op)
{
	if (capabilities_.maxUniformBufferBindings != 0
	    && op.slot >= capabilities_.maxUniformBufferBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "uniform buffer slot exceeds the probed limit");
	}
	BufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	ID3D11DeviceContext* context = context_.deviceContext();
	if (op.offset == 0) {
		context->PSSetConstantBuffers(op.slot, 1, &object->buffer);
		context->VSSetConstantBuffers(op.slot, 1, &object->buffer);
		context->CSSetConstantBuffers(op.slot, 1, &object->buffer);
		return Kld::HalOk;
	}
	// A byte offset into a constant buffer is the 11.1 "constant-buffer offsetting" feature: it is
	// expressed in 256-byte constants, so the offset has to be a multiple of 16 and the range a
	// whole number of registers.
	if (context1_ == nullptr) {
		return failUnsupported("binding a constant buffer at a byte offset needs the "
				       "Direct3D 11.1 context interface (ID3D11DeviceContext1)");
	}
	if ((op.offset % 16u) != 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a constant buffer offset must be a multiple of 16 bytes");
	}
	const UINT firstConstant = op.offset / 16u;
	const UINT numConstants = (op.size != 0 ? op.size : object->size - op.offset) / 16u;
	context1_->PSSetConstantBuffers1(op.slot, 1, &object->buffer, &firstConstant, &numConstants);
	context1_->VSSetConstantBuffers1(op.slot, 1, &object->buffer, &firstConstant, &numConstants);
	context1_->CSSetConstantBuffers1(op.slot, 1, &object->buffer, &firstConstant, &numConstants);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindStorageBuffer(const Kld::OpBindStorageBuffer& op)
{
	if (capabilities_.maxStorageBufferBindings != 0
	    && op.slot >= capabilities_.maxStorageBufferBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "storage buffer slot exceeds the probed limit");
	}
	BufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	D3D11_BUFFER_DESC desc {};
	object->buffer->GetDesc(&desc);
	if ((desc.BindFlags & D3D11_BIND_UNORDERED_ACCESS) == 0) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the buffer was not created with BUFFER_USAGE_STORAGE");
	}
	D3D11_UNORDERED_ACCESS_VIEW_DESC view {};
	view.Format = DXGI_FORMAT_R32_TYPELESS;
	view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	view.Buffer.FirstElement = op.offset / 4u;
	view.Buffer.NumElements = (op.size != 0 ? op.size : object->size - op.offset) / 4u;
	view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
	ID3D11UnorderedAccessView* uav = nullptr;
	if (FAILED(context_.device()->CreateUnorderedAccessView(object->buffer, &view, &uav))) {
		return fail(Kld::HalStatusCode::BackendError, "CreateUnorderedAccessView failed");
	}
	context_.deviceContext()->CSSetUnorderedAccessViews(op.slot, 1, &uav, nullptr);
	// The view is created per bind because the range is dynamic; it is released as soon as the
	// command returns, and D3D11 keeps the binding alive for the draws that follow.
	uav->Release();
	return Kld::HalOk;
}

namespace {

/** @brief Returns (and caches) the UAV of one array layer, or of the whole array when layered. */
ID3D11UnorderedAccessView* arrayUav(ID3D11Device* device, TextureObject& object,
		std::uint8_t mipLevel, std::uint16_t layer, bool layered) noexcept
{
	const std::uint32_t key = (std::uint32_t(layered ? 1 : 0) << 24)
		| (std::uint32_t(mipLevel) << 16) | std::uint32_t(layer);
	for (const auto& entry : object.layerUavs) {
		if (entry.first == key) {
			return entry.second;
		}
	}
	const std::uint32_t first = layered ? 0u
		: std::min<std::uint32_t>(layer, object.layers > 0 ? object.layers - 1 : 0);
	D3D11_UNORDERED_ACCESS_VIEW_DESC desc {};
	desc.Format = object.format;
	desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
	desc.Texture2DArray.MipSlice = mipLevel;
	desc.Texture2DArray.FirstArraySlice = first;
	desc.Texture2DArray.ArraySize = layered ? object.layers : 1u;
	ID3D11UnorderedAccessView* view = nullptr;
	if (FAILED(device->CreateUnorderedAccessView(object.resource, &desc, &view))) {
		return nullptr;
	}
	object.layerUavs.emplace_back(key, view);
	return view;
}

} // namespace

Kld::HalStatus CommandExecutor::bindStorageImage(const Kld::OpBindStorageImage& op)
{
	if (capabilities_.maxStorageImageBindings != 0
	    && op.slot >= capabilities_.maxStorageImageBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand, "image slot exceeds the probed limit");
	}
	TextureObject* object = image(op.image);
	if (object == nullptr) {
		// An array texture is a texture, not an image: a compute kernel writes it through its
		// storage usage, so the lookup falls through to the texture table.
		object = texture(op.image);
	}
	if (object == nullptr) {
		return failInvalidHandle("image", op.image);
	}
	ID3D11DeviceContext* context = context_.deviceContext();
	if (object->arrayTexture) {
		if (!object->storage) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "the array texture was not created with STORAGE usage");
		}
		ID3D11UnorderedAccessView* view = arrayUav(context_.device(), *object, op.mipLevel,
							   op.layer, op.layered);
		if (view == nullptr) {
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "CreateUnorderedAccessView (array slice) failed");
		}
		context->CSSetUnorderedAccessViews(op.slot, 1, &view, nullptr);
		return Kld::HalOk;
	}
	if (object->threeDimensional) {
		if (!object->storage) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "the 3D texture was not created with STORAGE usage");
		}
		if (op.mipLevel == 0 && object->uav != nullptr) {
			context->CSSetUnorderedAccessViews(op.slot, 1, &object->uav, nullptr);
			return Kld::HalOk;
		}
		if (op.mipLevel >= object->levels) {
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "the 3D storage image mip level is outside the chain");
		}
		D3D11_UNORDERED_ACCESS_VIEW_DESC viewDesc {};
		viewDesc.Format = object->format;
		viewDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
		viewDesc.Texture3D.MipSlice = op.mipLevel;
		viewDesc.Texture3D.FirstWSlice = 0;
		viewDesc.Texture3D.WSize = std::max(1u, object->depth >> op.mipLevel);
		ID3D11UnorderedAccessView* view = nullptr;
		if (FAILED(context_.device()->CreateUnorderedAccessView(object->resource, &viewDesc,
				&view))) {
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "CreateUnorderedAccessView (3D mip) failed");
		}
		context->CSSetUnorderedAccessViews(op.slot, 1, &view, nullptr);
		view->Release();
		return Kld::HalOk;
	}
	if (object->uav == nullptr) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the image was not created with STORAGE usage");
	}
	context->CSSetUnorderedAccessViews(op.slot, 1, &object->uav, nullptr);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindVertexBuffer(const Kld::OpBindVertexBuffer& op)
{
	if (op.binding >= vertexBindings_.size()) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "vertex buffer binding index is out of range");
	}
	BufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	VertexBindingState& state = vertexBindings_[op.binding];
	state.buffer = op.buffer;
	state.offset = op.offset;
	state.stride = op.stride;
	state.divisor = op.instanceDivisor;
	state.valid = true;
	const UINT stride = op.stride;
	const UINT offset = op.offset;
	context_.deviceContext()->IASetVertexBuffers(op.binding, 1, &object->buffer, &stride, &offset);
	if (op.binding != 0) {
		// D3D11 splits a vertex stream across slots by stride only; Kaldi's per-binding model maps
		// onto it as long as each binding is one buffer, which is what this does.
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindIndexBuffer(const Kld::OpBindIndexBuffer& op)
{
	BufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	indexBinding_.buffer = op.buffer;
	indexBinding_.offset = op.offset;
	indexBinding_.type = op.type;
	indexBinding_.valid = true;
	context_.deviceContext()->IASetIndexBuffer(object->buffer, indexFormat(op.type), op.offset);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawPrimitives(std::uint32_t vertexCount, std::uint32_t vertexOffset,
					       std::uint32_t indexCount, std::uint32_t indexOffset,
					       std::uint32_t instances, std::uint32_t firstInstance,
					       bool indexed, D3D11_PRIMITIVE_TOPOLOGY topology)
{
	if (boundPipeline_ == 0 || pipeline(boundPipeline_) == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	if (instances == 0) {
		instances = 1;
	}
	context_.deviceContext()->IASetPrimitiveTopology(topology);
	if (indexed) {
		if (!indexBinding_.valid) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "an indexed draw needs a bound index buffer");
		}
		const std::uint32_t indexSize = indexBinding_.type == Kld::IndexType::Uint32 ? 4u : 2u;
		if ((indexOffset % indexSize) != 0) {
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "the index offset is not a multiple of the index size");
		}
		if (indexCount == 0) {
			return Kld::HalOk;
		}
		const UINT startIndex = indexOffset / indexSize;
		const INT baseVertex = static_cast<INT>(vertexOffset);
		if (instances == 1 && firstInstance == 0) {
			context_.deviceContext()->DrawIndexedInstanced(indexCount, 1, startIndex, baseVertex, 0);
		} else {
			context_.deviceContext()->DrawIndexedInstanced(indexCount, instances, startIndex,
							       baseVertex, firstInstance);
		}
		return Kld::HalOk;
	}
	if (vertexCount == 0) {
		return Kld::HalOk;
	}
	if (instances == 1 && firstInstance == 0) {
		context_.deviceContext()->Draw(vertexCount, vertexOffset);
	} else {
		context_.deviceContext()->DrawInstanced(vertexCount, instances, vertexOffset, firstInstance);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawTriangles(const Kld::OpDrawTriangles& op)
{
	return drawPrimitives(op.vertexCount, op.vertexOffset, 0, 0, 1, 0, false,
			      D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

Kld::HalStatus CommandExecutor::drawIndexedTriangles(const Kld::OpDrawIndexedTriangles& op)
{
	return drawPrimitives(0, op.vertexOffset, op.indexCount, op.indexOffset, 1, 0, true,
			      D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

Kld::HalStatus CommandExecutor::drawLines(const Kld::OpDrawLines& op)
{
	return drawPrimitives(op.vertexCount, op.vertexOffset, 0, 0, 1, 0, false,
			      D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
}

Kld::HalStatus CommandExecutor::drawIndexedLines(const Kld::OpDrawIndexedLines& op)
{
	return drawPrimitives(0, op.vertexOffset, op.indexCount, op.indexOffset, 1, 0, true,
			      D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
}

Kld::HalStatus CommandExecutor::drawTrianglesInstanced(const Kld::OpDrawTrianglesInstanced& op)
{
	return drawPrimitives(op.vertexCount, op.vertexOffset, 0, 0, op.instanceCount,
			      op.firstInstance, false, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

Kld::HalStatus CommandExecutor::drawIndexedTrianglesInstanced(
	const Kld::OpDrawIndexedTrianglesInstanced& op)
{
	return drawPrimitives(0, op.vertexOffset, op.indexCount, op.indexOffset, op.instanceCount,
			      op.firstInstance, true, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

Kld::HalStatus CommandExecutor::drawLinesInstanced(const Kld::OpDrawLinesInstanced& op)
{
	return drawPrimitives(op.vertexCount, op.vertexOffset, 0, 0, op.instanceCount,
			      op.firstInstance, false, D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
}

Kld::HalStatus CommandExecutor::drawIndexedLinesInstanced(
	const Kld::OpDrawIndexedLinesInstanced& op)
{
	return drawPrimitives(0, op.vertexOffset, op.indexCount, op.indexOffset, op.instanceCount,
			      op.firstInstance, true, D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
}

Kld::HalStatus CommandExecutor::drawIndirect(const Kld::OpDrawIndirect& op)
{
	if (boundPipeline_ == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	BufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	if (op.drawCount == 0) {
		return Kld::HalOk;
	}
	context_.deviceContext()->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	// A D3D11 indirect argument buffer is an *array* of the four-word command structure, which is
	// exactly what the HAL describes; the stride is fixed by the API.
	for (std::uint32_t index = 0; index < op.drawCount; ++index) {
		const std::uint32_t offset = op.offset + index * (op.stride != 0 ? op.stride : 16u);
		context_.deviceContext()->DrawInstancedIndirect(object->buffer, offset);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawIndexedIndirect(const Kld::OpDrawIndexedIndirect& op)
{
	if (boundPipeline_ == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	BufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	if (!indexBinding_.valid) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "an indexed indirect draw needs a bound index buffer");
	}
	if (op.drawCount == 0) {
		return Kld::HalOk;
	}
	context_.deviceContext()->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	for (std::uint32_t index = 0; index < op.drawCount; ++index) {
		const std::uint32_t offset = op.offset + index * (op.stride != 0 ? op.stride : 20u);
		context_.deviceContext()->DrawIndexedInstancedIndirect(object->buffer, offset);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawPatches(const Kld::OpDrawPatches& op)
{
	const PipelineObject* object = boundPipeline_ != 0 ? pipeline(boundPipeline_) : nullptr;
	if (object == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	std::uint32_t controlPoints = op.controlPoints != 0 ? op.controlPoints
							   : object->patchControlPoints;
	if (controlPoints == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a patch draw needs a control-point count: set it on the draw or on the "
			    "pipeline");
	}
	if (controlPoints > 32) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a patch has at most 32 control points");
	}
	if (object->patchControlPoints != 0 && op.controlPoints != 0
	    && op.controlPoints != object->patchControlPoints) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the draw's control-point count disagrees with the pipeline's");
	}
	if (op.indexBuffer != 0 && (!indexBinding_.valid || indexBinding_.buffer != op.indexBuffer)) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "an indexed patch draw needs OpBindIndexBuffer to have bound the same buffer");
	}
	const std::uint64_t vertices =
		static_cast<std::uint64_t>(op.patchCount) * static_cast<std::uint64_t>(controlPoints);
	if (op.indexBuffer == 0) {
		const std::uint64_t first =
			static_cast<std::uint64_t>(op.firstPatch) * controlPoints + op.baseVertex;
		if (first + vertices > 0xFFFFFFFFull) {
			return fail(Kld::HalStatusCode::InvalidCommand, "the patch range is too large");
		}
		return drawPrimitives(static_cast<std::uint32_t>(vertices),
				      static_cast<std::uint32_t>(first), 0, 0, 1, 0, false,
				      patchTopology(controlPoints));
	}
	const std::uint32_t indexSize = indexBinding_.type == Kld::IndexType::Uint32 ? 4u : 2u;
	const std::uint64_t indexOffset =
		static_cast<std::uint64_t>(indexBinding_.offset) + op.firstIndex * indexSize;
	if (indexOffset > 0xFFFFFFFFull || vertices > 0xFFFFFFFFull) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the patch range is too large");
	}
	return drawPrimitives(0, static_cast<std::uint32_t>(op.baseVertex),
			      static_cast<std::uint32_t>(vertices),
			      static_cast<std::uint32_t>(indexOffset), 1, 0, true,
			      patchTopology(controlPoints));
}

Kld::HalStatus CommandExecutor::dispatchMesh(const Kld::OpDispatchMesh&)
{
	return failUnsupported("Direct3D 11 has no mesh or amplification shader stage");
}

Kld::HalStatus CommandExecutor::beginStreamOutput(const Kld::OpBeginStreamOutput& op)
{
	if (streamOutputActive_) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "transform feedback is already active; end it before starting another");
	}
	PipelineObject* object = boundPipeline_ != 0 ? pipeline(boundPipeline_) : nullptr;
	if (object == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	if (!object->streamOutput) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the bound pipeline was created without `streamOutputVaryings`, so it captures "
			    "nothing; declare the list at CreatePipeline");
	}
	BufferObject* target = buffer(op.buffer);
	if (target == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	if (op.offset > target->size) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the stream-out range starts outside the buffer");
	}
	ID3D11Query* queryObject = nullptr;
	if (op.query != 0) {
		QueryPoolObject* pool = queryPool(op.query);
		if (pool == nullptr) {
			return failInvalidHandle("query pool", op.query);
		}
		if (pool->type != Kld::QueryType::TransformFeedbackPrimitives
		    || pool->queries.empty()) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "the stream-out query must come from a TransformFeedbackPrimitives pool");
		}
		queryObject = pool->queries[0];
	}
	ID3D11Buffer* targetBuffer = target->buffer;
	const UINT offset = op.offset;
	context_.deviceContext()->SOSetTargets(1, &targetBuffer, &offset);
	if (queryObject != nullptr) {
		// The counter has to run for the whole session, so it is opened with the targets.
		context_.deviceContext()->Begin(queryObject);
	}
	streamOutputActive_ = true;
	streamOutputBuffer_ = targetBuffer;
	streamOutputOffset_ = op.offset;
	streamOutputQueryPool_ = op.query;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::endStreamOutput(const Kld::OpEndStreamOutput& op)
{
	if (!streamOutputActive_) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "EndStreamOutput without a matching BeginStreamOutput");
	}
	if (op.query != 0 && op.query != streamOutputQueryPool_) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "EndStreamOutput names a query pool the begin command did not open");
	}
	if (streamOutputQueryPool_ != 0) {
		QueryPoolObject* pool = queryPool(streamOutputQueryPool_);
		if (pool != nullptr && !pool->queries.empty()) {
			context_.deviceContext()->End(pool->queries[0]);
		}
	}
	context_.deviceContext()->SOSetTargets(0, nullptr, nullptr);
	streamOutputActive_ = false;
	streamOutputBuffer_ = nullptr;
	streamOutputOffset_ = 0;
	streamOutputQueryPool_ = 0;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::dispatchCompute(const Kld::OpDispatchCompute& op)
{
	if (computePipelines_.empty()) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no compute pipeline is bound");
	}
	context_.deviceContext()->Dispatch(op.groupCountX, op.groupCountY, op.groupCountZ);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::dispatchComputeIndirect(const Kld::OpDispatchComputeIndirect& op)
{
	BufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	if (computePipelines_.empty()) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no compute pipeline is bound");
	}
	context_.deviceContext()->DispatchIndirect(object->buffer, op.offset);
	return Kld::HalOk;
}

}
