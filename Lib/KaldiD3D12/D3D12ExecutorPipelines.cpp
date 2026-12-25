/**
 * @file D3D12ExecutorPipelines.cpp
 * @brief Pipeline state objects, descriptor writes and draw handlers for the D3D12 executor.
 */
#include "D3D12AbiShim.hpp"
#include "D3D12CommandExecutor.hpp"
#include "D3D12Modern.hpp"
#include <D3DShaderCompiler.hpp>
#include <D3DSPirvShader.hpp>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace D3D12 {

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

/** @brief Shader profile for a stage, or null when D3D12 has no such stage here. */
const char* shaderProfile(Kld::ShaderStage stage) noexcept
{
	switch (stage) {
		case Kld::ShaderStage::Vertex: return "vs_5_1";
		case Kld::ShaderStage::Fragment: return "ps_5_1";
		case Kld::ShaderStage::Geometry: return "gs_5_1";
		case Kld::ShaderStage::TessControl: return "hs_5_1";
		case Kld::ShaderStage::TessEvaluation: return "ds_5_1";
		case Kld::ShaderStage::Compute: return "cs_5_1";
		case Kld::ShaderStage::Mesh: return "ms_6_5";
		case Kld::ShaderStage::Amplification: return "as_6_5";
	}
	return nullptr;
}

/** @brief Index into `PipelineObject::stages` for a Kaldi stage. */
std::size_t stageIndex(Kld::ShaderStage stage) noexcept
{
	return static_cast<std::size_t>(stage);
}

/** @brief DXGI format of an index element. */
DXGI_FORMAT indexFormat(Kld::IndexType type) noexcept
{
	return type == Kld::IndexType::Uint32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
}

/** @brief Topology for a draw, with patch lists expressed as their control-point count. */
D3D12_PRIMITIVE_TOPOLOGY topologyFor(bool lines, std::uint32_t patchControlPoints) noexcept
{
	if (patchControlPoints >= 1 && patchControlPoints <= 32) {
		return static_cast<D3D12_PRIMITIVE_TOPOLOGY>(
			D3D_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + (patchControlPoints - 1));
	}
	return lines ? D3D_PRIMITIVE_TOPOLOGY_LINELIST : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

/** @brief The matching topology *type* for the PSO. */
D3D12_PRIMITIVE_TOPOLOGY_TYPE topologyTypeFor(bool lines,
					      std::uint32_t patchControlPoints) noexcept
{
	if (patchControlPoints >= 1) {
		return D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
	}
	return lines ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
}

} // namespace

void CommandExecutor::releasePipeline(PipelineObject& object) noexcept
{
	for (auto& entry : object.variants) {
		retire(entry.second);
	}
	object.variants.clear();
	retire(object.computeState);
}

void CommandExecutor::releasePipelineNow(PipelineObject& object) noexcept
{
	for (auto& entry : object.variants) {
		releaseCom(entry.second);
	}
	object.variants.clear();
	releaseCom(object.computeState);
}

Kld::HalStatus CommandExecutor::ensureMipPipeline()
{
	if (mipPipeline_ != nullptr) {
		return Kld::HalOk;
	}
	static constexpr char kMipShader[] = R"HLSL(
RWTexture2D<float4> source : register(u0, space3);
RWTexture2D<float4> destination : register(u1, space3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	uint dw, dh, sw, sh;
	destination.GetDimensions(dw, dh);
	source.GetDimensions(sw, sh);
	if (id.x >= dw || id.y >= dh) return;
	uint2 base = uint2(floor(float2(id.x, id.y) * float2(sw, sh) / float2(dw, dh)));
	base = min(base, uint2(sw - 1, sh - 1));
	const uint2 x1 = min(base + uint2(1, 0), uint2(sw - 1, sh - 1));
	const uint2 y1 = min(base + uint2(0, 1), uint2(sw - 1, sh - 1));
	const uint2 xy = min(base + uint2(1, 1), uint2(sw - 1, sh - 1));
	float4 color = source[base];
	color += source[x1];
	color += source[y1];
	color += source[xy];
	destination[id.xy] = color * 0.25;
}
)HLSL";
	D3D::HlslCompileOptions options;
	options.profile = "cs_5_1";
	options.preferDxil = true;
	const D3D::CompiledShader compiled = D3D::compileHlsl(kMipShader, options);
	if (!compiled.ok) {
		return fail(Kld::HalStatusCode::ShaderCreationFailed,
			    std::string("mip generation shader: ") + compiled.log);
	}
	D3D12_COMPUTE_PIPELINE_STATE_DESC desc {};
	desc.pRootSignature = rootSignature_;
	desc.CS.pShaderBytecode = compiled.bytecode.data();
	desc.CS.BytecodeLength = compiled.bytecode.size();
	desc.NodeMask = 0;
	desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
	if (FAILED(context_.device()->CreateComputePipelineState(&desc, IID_PPV_ARGS(&mipPipeline_)))) {
		mipPipeline_ = nullptr;
		return fail(Kld::HalStatusCode::PipelineCreationFailed,
			    "CreateComputePipelineState for mip generation failed");
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::buildGraphicsPipeline(PipelineObject& object,
						      const Kld::OpCreatePipeline& op)
{
	if (op.shaderBinaries == nullptr || op.shaderBinaryCount == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a graphics pipeline needs at least one shader binary");
	}
	for (std::uint32_t index = 0; index < op.shaderBinaryCount; ++index) {
		const Kld::ShaderBinaryDescriptor& binary = op.shaderBinaries[index];
		if (binary.spirv == nullptr || binary.wordCount == 0) {
			return fail(Kld::HalStatusCode::InvalidCommand, "a shader binary has no SPIR-V words");
		}
		const char* profile = shaderProfile(binary.stage);
		if (profile == nullptr) {
			return fail(Kld::HalStatusCode::InvalidCommand, "the shader stage is unknown");
		}
		if ((binary.stage == Kld::ShaderStage::Mesh
		     || binary.stage == Kld::ShaderStage::Amplification)
		    && meshShaderTier_ == 0) {
			return failUnsupported("this device does not report mesh-shader support "
					       "(D3D12_FEATURE_D3D12_OPTIONS7::MeshShaderTier)");
		}
		D3D::HlslOptions hlslOptions = D3D::direct3D12Options();
		if (binary.stage == Kld::ShaderStage::Mesh
		    || binary.stage == Kld::ShaderStage::Amplification) {
			hlslOptions.shaderModel = 65;
		}
		std::string hlsl;
		try {
			hlsl = D3D::spirvToHlsl(binary, hlslOptions);
		} catch (const std::exception& error) {
			return fail(Kld::HalStatusCode::ShaderCreationFailed, error.what());
		}
		D3D::HlslCompileOptions options;
		options.profile = profile;
		options.preferDxil = true;
		const D3D::CompiledShader compiled = D3D::compileHlsl(hlsl, options);
		if (!compiled.ok) {
			return fail(Kld::HalStatusCode::ShaderCreationFailed, compiled.log);
		}
		const std::size_t stageSlot = stageIndex(binary.stage);
		if (stageSlot >= object.stages.size()) {
			return fail(Kld::HalStatusCode::InvalidCommand, "the shader stage is out of range");
		}
		object.stages[stageSlot] = compiled.bytecode;
		object.hasStage[stageSlot] = true;
	}
	const bool hasMesh = object.hasStage[stageIndex(Kld::ShaderStage::Mesh)];
	const bool hasAmplification =
		object.hasStage[stageIndex(Kld::ShaderStage::Amplification)];
	if (hasAmplification && !hasMesh) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "an amplification shader requires a mesh shader in the same pipeline");
	}
	if (hasMesh) {
		if (object.hasStage[stageIndex(Kld::ShaderStage::Vertex)]
		    || object.hasStage[stageIndex(Kld::ShaderStage::Geometry)]
		    || object.hasStage[stageIndex(Kld::ShaderStage::TessControl)]
		    || object.hasStage[stageIndex(Kld::ShaderStage::TessEvaluation)]) {
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "a mesh pipeline cannot mix the mesh stage with vertex, geometry, "
				    "hull or domain stages");
		}
		object.mesh = true;
	} else if (!object.hasStage[stageIndex(Kld::ShaderStage::Vertex)]) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a graphics pipeline needs a vertex shader or a mesh shader");
	}
	if (!object.mesh && op.vertexInput != nullptr && !op.vertexInput->descriptors.empty()) {
		object.inputLayout = makeInputLayout(*op.vertexInput);
	}
	if (op.patchControlPoints > 32) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a patch has at most 32 control points");
	}
	object.patchControlPoints = op.patchControlPoints;
	// Direct3D 12 declares the capture in the pipeline state object, so the varying list and the
	// buffer stride are carried from the create command into every PSO built from it.
	if (op.streamOutputVaryingCount > 0) {
		if (op.streamOutputVaryings == nullptr) {
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "a stream-output pipeline needs its varying list");
		}
		object.streamOutputVaryings.reserve(op.streamOutputVaryingCount);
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
			StreamOutputEntry entry;
			entry.semantic = source.semantic;
			entry.semanticIndex = source.semanticIndex;
			entry.startComponent = source.startComponent;
			entry.componentCount = source.componentCount;
			object.streamOutputVaryings.push_back(entry);
			derivedStride += source.componentCount * 4u;
		}
		object.streamOutputStride =
			op.streamOutputStride != 0 ? op.streamOutputStride : derivedStride;
	}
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
		hlsl = D3D::spirvToHlsl(*op.shader, D3D::direct3D12Options());
	} catch (const std::exception& error) {
		return fail(Kld::HalStatusCode::ShaderCreationFailed, error.what());
	}
	D3D::HlslCompileOptions options;
	options.profile = "cs_5_1";
	options.preferDxil = true;
	const D3D::CompiledShader compiled = D3D::compileHlsl(hlsl, options);
	if (!compiled.ok) {
		return fail(Kld::HalStatusCode::ShaderCreationFailed, compiled.log);
	}
	object.stages[stageIndex(Kld::ShaderStage::Compute)] = compiled.bytecode;
	object.hasStage[stageIndex(Kld::ShaderStage::Compute)] = true;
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
	// re-applies it through the same three handlers the dynamic ops use, and the PSO key is
	// specialised for it.
	if (op.state != nullptr) {
		object.fixedState = *op.state;
		object.hasFixedState = true;
	}
	pipelines_.emplace(op.id, std::move(object));
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createComputePipeline(const Kld::OpCreateComputePipeline& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "pipeline handle is zero or already in use");
	}
	PipelineObject object;
	Kld::HalStatus status = buildComputePipeline(object, op);
	if (!status.ok()) {
		releasePipeline(object);
		return status;
	}
	D3D12_COMPUTE_PIPELINE_STATE_DESC desc {};
	desc.pRootSignature = rootSignature_;
	const std::size_t computeSlot = stageIndex(Kld::ShaderStage::Compute);
	desc.CS.pShaderBytecode = object.stages[computeSlot].data();
	desc.CS.BytecodeLength = object.stages[computeSlot].size();
	desc.NodeMask = 0;
	desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
	status = SUCCEEDED(context_.device()->CreateComputePipelineState(
			   &desc, IID_PPV_ARGS(&object.computeState)))
		? Kld::HalOk
		: fail(Kld::HalStatusCode::PipelineCreationFailed, "CreateComputePipelineState failed");
	if (!status.ok()) {
		releasePipeline(object);
		return status;
	}
	computePipelines_.emplace(op.id, std::move(object));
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
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	slot().list->SetPipelineState(object->computeState);
	slot().list->SetComputeRootSignature(rootSignature_);
	for (std::uint32_t kind = 0; kind < 4; ++kind) {
		slot().list->SetComputeRootDescriptorTable(kind, rangeStartGpu(frameSlot_, kind));
	}
	return Kld::HalOk;
}

void CommandExecutor::currentAttachmentFormats(PipelineKey& key)
{
	key.colorFormats = {};
	key.depthFormat = DXGI_FORMAT_UNKNOWN;
	key.samples = 1;
	if (boundFramebuffer_ == Kld::DefaultFramebuffer) {
		key.colorFormats[0] = context_.isOffscreen() ? DXGI_FORMAT_UNKNOWN
							     : context_.config().colorFormat;
		return;
	}
	FramebufferObject* target = framebuffer(boundFramebuffer_);
	if (target == nullptr) {
		return;
	}
	for (std::size_t index = 0; index < target->colorFormats.size() && index < 8; ++index) {
		key.colorFormats[index] = target->colorFormats[index];
	}
	key.depthFormat = target->depthFormat;
	key.samples = target->samples == 0 ? 1 : target->samples;
}

Kld::HalStatus CommandExecutor::buildMeshPso(PipelineObject& object, const PipelineKey& key,
					     ID3D12PipelineState*& pso)
{
	if (meshShaderTier_ == 0) {
		return failUnsupported("this device does not report mesh-shader support "
				       "(D3D12_FEATURE_D3D12_OPTIONS7::MeshShaderTier)");
	}
	const auto stage = [&object](Kld::ShaderStage stageName) {
		D3D12_SHADER_BYTECODE bytecode {};
		const std::size_t index = stageIndex(stageName);
		if (index < object.stages.size() && object.hasStage[index]) {
			bytecode.pShaderBytecode = object.stages[index].data();
			bytecode.BytecodeLength = object.stages[index].size();
		}
		return bytecode;
	};
	D3D12_DEPTH_STENCIL_DESC depthStencil = key.depthStencil;
	depthStencil.DepthEnable = key.depthFormat == DXGI_FORMAT_UNKNOWN
		? FALSE : depthStencil.DepthEnable;
	depthStencil.StencilEnable = key.depthFormat == DXGI_FORMAT_UNKNOWN
		? FALSE : depthStencil.StencilEnable;
	modern::RenderTargetFormatArray renderTargets {};
	UINT colorCount = 0;
	for (std::size_t index = 0; index < key.colorFormats.size(); ++index) {
		renderTargets.RTFormats[index] = key.colorFormats[index];
		if (key.colorFormats[index] != DXGI_FORMAT_UNKNOWN) {
			colorCount = static_cast<UINT>(index) + 1;
		}
	}
	renderTargets.NumRenderTargets = colorCount;
	const DXGI_SAMPLE_DESC sampleDesc { key.samples == 0 ? 1u : key.samples, 0 };
	const D3D12_RASTERIZER_DESC rasterizer = key.rasterizer;
	const D3D12_BLEND_DESC blend = key.blend;
	const UINT sampleMask = 0xFFFFFFFFu;
	const UINT nodeMask = 0;
	const D3D12_PIPELINE_STATE_FLAGS flags = D3D12_PIPELINE_STATE_FLAG_NONE;
	ID3D12RootSignature* rootSignature = rootSignature_;
	std::vector<std::uint8_t> stream;
	modern::appendSubobject(stream, modern::SubobjectType::RootSignature, rootSignature);
	if (object.hasStage[stageIndex(Kld::ShaderStage::Amplification)]) {
		const D3D12_SHADER_BYTECODE as = stage(Kld::ShaderStage::Amplification);
		modern::appendSubobject(stream, modern::SubobjectType::AS, as);
	}
	const D3D12_SHADER_BYTECODE ms = stage(Kld::ShaderStage::Mesh);
	modern::appendSubobject(stream, modern::SubobjectType::MS, ms);
	if (object.hasStage[stageIndex(Kld::ShaderStage::Fragment)]) {
		const D3D12_SHADER_BYTECODE ps = stage(Kld::ShaderStage::Fragment);
		modern::appendSubobject(stream, modern::SubobjectType::PS, ps);
	}
	modern::appendSubobject(stream, modern::SubobjectType::Blend, blend);
	modern::appendSubobject(stream, modern::SubobjectType::SampleMask, sampleMask);
	modern::appendSubobject(stream, modern::SubobjectType::Rasterizer, rasterizer);
	modern::appendSubobject(stream, modern::SubobjectType::DepthStencil, depthStencil);
	modern::appendSubobject(stream, modern::SubobjectType::RenderTargetFormats, renderTargets);
	const DXGI_FORMAT depthFormat = key.depthFormat;
	modern::appendSubobject(stream, modern::SubobjectType::DepthStencilFormat, depthFormat);
	modern::appendSubobject(stream, modern::SubobjectType::SampleDesc, sampleDesc);
	modern::appendSubobject(stream, modern::SubobjectType::NodeMask, nodeMask);
	modern::appendSubobject(stream, modern::SubobjectType::Flags, flags);
	const modern::PipelineStateStreamDesc streamDesc {
		stream.size(), stream.empty() ? nullptr : stream.data()
	};
	const HRESULT created = modern::createPipelineState(context_.device(), &streamDesc,
							    IID_PPV_ARGS(&pso));
	if (FAILED(created)) {
		pso = nullptr;
		std::string message = "CreatePipelineState(mesh) failed (HRESULT 0x";
		char text[16] = {};
		std::snprintf(text, sizeof(text), "%08lx",
			      static_cast<unsigned long>(created) & 0xFFFFFFFFul);
		message += text;
		message += ")";
		return fail(Kld::HalStatusCode::PipelineCreationFailed, message);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::buildPso(PipelineObject& object, const PipelineKey& key,
					  ID3D12PipelineState*& pso)
{
	if (object.mesh) {
		return buildMeshPso(object, key, pso);
	}
	D3D12_GRAPHICS_PIPELINE_STATE_DESC desc {};
	desc.pRootSignature = rootSignature_;
	const auto stage = [&object](Kld::ShaderStage stage) {
		D3D12_SHADER_BYTECODE bytecode {};
		const std::size_t index = stageIndex(stage);
		if (index < object.stages.size() && object.hasStage[index]) {
			bytecode.pShaderBytecode = object.stages[index].data();
			bytecode.BytecodeLength = object.stages[index].size();
		}
		return bytecode;
	};
	desc.VS = stage(Kld::ShaderStage::Vertex);
	desc.PS = stage(Kld::ShaderStage::Fragment);
	desc.DS = stage(Kld::ShaderStage::TessEvaluation);
	desc.HS = stage(Kld::ShaderStage::TessControl);
	desc.GS = stage(Kld::ShaderStage::Geometry);
	if (!object.inputLayout.elements().empty()) {
		desc.InputLayout.pInputElementDescs = object.inputLayout.elements().data();
		desc.InputLayout.NumElements =
			static_cast<UINT>(object.inputLayout.elements().size());
	}
	desc.BlendState = key.blend;
	desc.RasterizerState = key.rasterizer;
	desc.DepthStencilState = key.depthStencil;
	// A depth target that is absent must not be tested, whatever the state says: a PSO with
	desc.DepthStencilState.DepthEnable = key.depthFormat == DXGI_FORMAT_UNKNOWN
		? FALSE : desc.DepthStencilState.DepthEnable;
	desc.DepthStencilState.StencilEnable = key.depthFormat == DXGI_FORMAT_UNKNOWN
		? FALSE : desc.DepthStencilState.StencilEnable;
	desc.PrimitiveTopologyType = topologyTypeFor(key.lines != 0, key.patchControlPoints);
	desc.SampleDesc.Count = key.samples == 0 ? 1 : key.samples;
	desc.SampleMask = 0xFFFFFFFFu;
	desc.DSVFormat = key.depthFormat;
	// The stream-output declaration is part of the PSO; the semantic names live in the pipeline
	// object, which outlives this call.
	std::vector<D3D12_SO_DECLARATION_ENTRY> streamOutputEntries;
	if (!object.streamOutputVaryings.empty()) {
		streamOutputEntries.resize(object.streamOutputVaryings.size());
		for (std::size_t varying = 0; varying < object.streamOutputVaryings.size(); ++varying) {
			D3D12_SO_DECLARATION_ENTRY& entry = streamOutputEntries[varying];
			entry.Stream = 0;
			entry.SemanticName = object.streamOutputVaryings[varying].semantic.c_str();
			entry.SemanticIndex = object.streamOutputVaryings[varying].semanticIndex;
			entry.StartComponent = static_cast<BYTE>(
				object.streamOutputVaryings[varying].startComponent);
			entry.ComponentCount = static_cast<BYTE>(
				object.streamOutputVaryings[varying].componentCount);
			entry.OutputSlot = 0;
		}
		desc.StreamOutput.pSODeclaration = streamOutputEntries.data();
		desc.StreamOutput.NumEntries = static_cast<UINT>(streamOutputEntries.size());
		desc.StreamOutput.pBufferStrides = &object.streamOutputStride;
		desc.StreamOutput.NumStrides = 1;
		desc.StreamOutput.RasterizedStream = 0;
	}
	desc.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
	desc.NodeMask = 0;
	desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
	UINT colorCount = 0;
	for (std::size_t index = 0; index < key.colorFormats.size(); ++index) {
		desc.RTVFormats[index] = key.colorFormats[index];
		if (key.colorFormats[index] != DXGI_FORMAT_UNKNOWN) {
			colorCount = static_cast<UINT>(index) + 1;
		}
	}
	desc.NumRenderTargets = colorCount;
	const HRESULT created = context_.device()->CreateGraphicsPipelineState(&desc,
							 IID_PPV_ARGS(&pso));
	if (FAILED(created)) {
		pso = nullptr;
		std::string message = "CreateGraphicsPipelineState failed (HRESULT 0x";
		char text[16] = {};
		std::snprintf(text, sizeof(text), "%08lx",
			      static_cast<unsigned long>(created) & 0xFFFFFFFFul);
		message += text;
		message += ", rt0=";
		message += std::to_string(static_cast<int>(desc.RTVFormats[0]));
		message += ", dsv=";
		message += std::to_string(static_cast<int>(desc.DSVFormat));
		message += ", samples=";
		message += std::to_string(desc.SampleDesc.Count);
		message += ", vselements=";
		message += std::to_string(desc.InputLayout.NumElements);
		message += ")";
		return fail(Kld::HalStatusCode::PipelineCreationFailed, message);
	}
	return Kld::HalOk;
}

D3D12_CPU_DESCRIPTOR_HANDLE CommandExecutor::descriptorAt(std::uint32_t kind,
							 std::uint32_t slotIndex,
							 const char* what)
{
	const std::uint32_t capacity = kind == 0 ? DescriptorRingSizes::sampledTextures
		: kind == 1 ? DescriptorRingSizes::samplers
		: kind == 2 ? DescriptorRingSizes::uniformBuffers
			    : DescriptorRingSizes::storageImages;
	D3D12_CPU_DESCRIPTOR_HANDLE handle {};
	if (slotIndex >= capacity) {
		fail(Kld::HalStatusCode::InvalidCommand,
		     std::string("the ") + what + " slot exceeds the " + std::to_string(capacity)
			     + " descriptors this backend reserves for that kind per frame");
		return handle;
	}
	handle = rangeStart(frameSlot_, kind);
	const UINT size = kind == 1 ? descriptorSizes_[1] : descriptorSizes_[0];
	handle.ptr += static_cast<SIZE_T>(slotIndex) * size;
	slot().used[kind] = std::max(slot().used[kind], slotIndex + 1);
	return handle;
}

Kld::HalStatus CommandExecutor::bindTexture(const Kld::OpBindTexture& op)
{
	if (capabilities_.maxSampledTextureBindings != 0
	    && op.slot >= capabilities_.maxSampledTextureBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture slot exceeds the probed limit");
	}
	TextureObject* object = texture(op.texture);
	if (object == nullptr) {
		object = image(op.texture);
	}
	if (object == nullptr) {
		return failInvalidHandle("texture", op.texture);
	}
	if (!object->sampleable) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a depth image has no sampleable view in this backend");
	}
	Kld::HalStatus status = transitionTexture(*object,
						  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
							  | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	if (!status.ok()) {
		return status;
	}
	const D3D12_CPU_DESCRIPTOR_HANDLE handle = descriptorAt(0, op.slot, "sampled texture");
	if (handle.ptr == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no sampled texture descriptor available");
	}
	if (op.type == Kld::TextureBindingType::ArrayTexture2D && !object->arrayTexture) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the texture was not created as a 2D array");
	}
	if (object->arrayTexture && op.type != Kld::TextureBindingType::ArrayTexture2D) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a 2D array texture must be bound as ArrayTexture2D");
	}
	if (object->cube || object->arrayTexture) {
		D3D12_SHADER_RESOURCE_VIEW_DESC view {};
		view.Format = object->format;
		view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		if (object->cube) {
			view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
			view.TextureCube.MostDetailedMip = 0;
			view.TextureCube.MipLevels = object->levels;
		} else {
			view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
			view.Texture2DArray.MostDetailedMip = 0;
			view.Texture2DArray.MipLevels = object->levels;
			view.Texture2DArray.FirstArraySlice = 0;
			view.Texture2DArray.ArraySize = object->layers;
			view.Texture2DArray.PlaneSlice = 0;
		}
		context_.device()->CreateShaderResourceView(object->resource, &view, handle);
	} else {
		context_.device()->CreateShaderResourceView(object->resource, nullptr, handle);
	}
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
	const D3D12_CPU_DESCRIPTOR_HANDLE handle = descriptorAt(1, op.slot, "sampler");
	if (handle.ptr == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no sampler descriptor available");
	}
	context_.device()->CreateSampler(&object->desc, handle);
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
	if ((op.offset % 256u) != 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "D3D12 constant buffer offsets are 256-byte aligned");
	}
	const std::uint32_t size = op.size != 0 ? op.size
						: object->size - std::min(op.offset, object->size);
	if (op.offset > object->size || size > object->size - op.offset) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the constant range is outside the buffer");
	}
	const D3D12_CPU_DESCRIPTOR_HANDLE handle = descriptorAt(2, op.slot, "constant buffer");
	if (handle.ptr == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no constant buffer descriptor available");
	}
	D3D12_CONSTANT_BUFFER_VIEW_DESC view {};
	view.BufferLocation = object->resource->GetGPUVirtualAddress() + op.offset;
	view.SizeInBytes = static_cast<UINT>(D3D::alignUp(size, 256));
	context_.device()->CreateConstantBufferView(&view, handle);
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
	if ((object->policy & Kld::BUFFER_USAGE_STORAGE) == 0) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the buffer was not created with BUFFER_USAGE_STORAGE");
	}
	Kld::HalStatus status = transitionBuffer(*object,
						  D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	if (!status.ok()) {
		return status;
	}
	const D3D12_CPU_DESCRIPTOR_HANDLE handle = descriptorAt(3, op.slot, "storage buffer");
	if (handle.ptr == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no storage descriptor available");
	}
	D3D12_UNORDERED_ACCESS_VIEW_DESC view {};
	view.Format = DXGI_FORMAT_R32_TYPELESS;
	view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
	view.Buffer.FirstElement = op.offset / 4u;
	view.Buffer.NumElements = (op.size != 0 ? op.size : object->size - op.offset) / 4u;
	view.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
	context_.device()->CreateUnorderedAccessView(object->resource, nullptr, &view, handle);
	return Kld::HalOk;
}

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
	if (!object->storage) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the image was not created with STORAGE usage");
	}
	Kld::HalStatus status = transitionTexture(*object, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	if (!status.ok()) {
		return status;
	}
	const D3D12_CPU_DESCRIPTOR_HANDLE handle = descriptorAt(3, op.slot, "storage image");
	if (handle.ptr == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no storage descriptor available");
	}
	D3D12_UNORDERED_ACCESS_VIEW_DESC view {};
	view.Format = object->format;
	if (object->threeDimensional) {
		if (op.mipLevel >= object->levels) {
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "the 3D storage image mip level is outside the chain");
		}
		view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
		view.Texture3D.MipSlice = op.mipLevel;
		view.Texture3D.FirstWSlice = 0;
		view.Texture3D.WSize = std::max(1u, object->depth >> op.mipLevel);
	} else if (object->arrayTexture) {
		view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
		view.Texture2DArray.MipSlice = op.mipLevel;
		view.Texture2DArray.FirstArraySlice = op.layered ? 0u
			: std::min<std::uint32_t>(op.layer,
				object->layers > 0 ? object->layers - 1 : 0);
		view.Texture2DArray.ArraySize = op.layered ? object->layers : 1u;
		view.Texture2DArray.PlaneSlice = 0;
	} else {
		view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
		view.Texture2D.MipSlice = op.mipLevel;
		view.Texture2D.PlaneSlice = 0;
	}
	context_.device()->CreateUnorderedAccessView(object->resource, nullptr, &view, handle);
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
	state.valid = true;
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
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::prepareDraw(PipelineObject*& object, bool lines,
					    std::uint32_t patchControlPoints)
{
	object = pipeline(boundPipeline_);
	if (object == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	if (object->mesh) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a mesh pipeline is drawn with DispatchMesh, not a vertex/index draw");
	}
	Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	// A submit between two draws resets the list, which also forgets the render targets; they are
	// established again here so every draw rasterises into the framebuffer the stream bound.
	const Kld::HalStatus targets = applyRenderTargets();
	if (!targets.ok()) {
		return targets;
	}
	PipelineKey key = drawState_;
	currentAttachmentFormats(key);
	key.lines = lines ? 1u : 0u;
	key.patchControlPoints = patchControlPoints;
	ID3D12PipelineState*& pso = object->variants[key];
	if (pso == nullptr) {
		status = buildPso(*object, key, pso);
		if (!status.ok()) {
			return status;
		}
	}
	ID3D12GraphicsCommandList* list = slot().list;
	list->SetGraphicsRootSignature(rootSignature_);
	// Every bind writes into its kind's fixed range, so the four tables always point at the slot's
	// range bases; setting them per draw is what makes a rebind visible without tracking dirt.
	for (std::uint32_t kind = 0; kind < 4; ++kind) {
		const D3D12_GPU_DESCRIPTOR_HANDLE base = rangeStartGpu(frameSlot_, kind);
		list->SetGraphicsRootDescriptorTable(kind, base);
		tableHandles_[kind] = base;
	}
	list->SetPipelineState(pso);
	if (variableShadingRateTier_ != 0) {
		const std::uint32_t combiners[2] = {
			static_cast<std::uint32_t>(modern::ShadingRateCombiner::Passthrough),
			static_cast<std::uint32_t>(modern::ShadingRateCombiner::Passthrough)
		};
		const HRESULT rateResult = modern::setShadingRate(list, shadingRate_, combiners);
		if (FAILED(rateResult)) {
			return failUnsupported("the command list does not expose "
					       "ID3D12GraphicsCommandList5::RSSetShadingRate");
		}
	}
	list->IASetPrimitiveTopology(topologyFor(lines, patchControlPoints));
	list->RSSetViewports(1, &viewport_);
	list->RSSetScissorRects(1, &scissor_);
	// Vertex and index bindings are tracked by the executor (as in the GL and D3D11 backends), so
	// they are applied here rather than at bind time.
	for (std::size_t binding = 0; binding < vertexBindings_.size(); ++binding) {
		const VertexBindingState& state = vertexBindings_[binding];
		if (!state.valid) {
			continue;
		}
		BufferObject* bufferObject = buffer(state.buffer);
		if (bufferObject == nullptr) {
			continue;
		}
		D3D12_VERTEX_BUFFER_VIEW view {};
		view.BufferLocation = bufferObject->resource->GetGPUVirtualAddress() + state.offset;
		view.SizeInBytes = bufferObject->size - std::min(state.offset, bufferObject->size);
		view.StrideInBytes = state.stride;
		list->IASetVertexBuffers(static_cast<UINT>(binding), 1, &view);
	}
	if (indexBinding_.valid) {
		if (BufferObject* indexObject = buffer(indexBinding_.buffer)) {
			D3D12_INDEX_BUFFER_VIEW view {};
			view.BufferLocation = indexObject->resource->GetGPUVirtualAddress()
				+ indexBinding_.offset;
			view.SizeInBytes = indexObject->size
				- std::min(indexBinding_.offset, indexObject->size);
			view.Format = indexFormat(indexBinding_.type);
			list->IASetIndexBuffer(&view);
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawPrimitives(std::uint32_t vertexCount,
					       std::uint32_t vertexOffset,
					       std::uint32_t indexCount, std::uint32_t indexOffset,
					       std::uint32_t instances, std::uint32_t firstInstance,
					       bool indexed, bool lines,
					       std::uint32_t patchControlPoints)
{
	PipelineObject* object = nullptr;
	const Kld::HalStatus status = prepareDraw(object, lines, patchControlPoints);
	if (!status.ok()) {
		return status;
	}
	if (instances == 0) {
		instances = 1;
	}
	if (indexed) {
		if (!indexBinding_.valid) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "an indexed draw needs a bound index buffer");
		}
		if (indexCount == 0) {
			return Kld::HalOk;
		}
		const std::uint32_t indexSize = indexBinding_.type == Kld::IndexType::Uint32 ? 4u : 2u;
		if ((indexOffset % indexSize) != 0) {
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "the index offset is not a multiple of the index size");
		}
		slot().list->DrawIndexedInstanced(indexCount, instances, indexOffset / indexSize,
						  static_cast<INT>(vertexOffset), firstInstance);
		return Kld::HalOk;
	}
	if (vertexCount == 0) {
		return Kld::HalOk;
	}
	slot().list->DrawInstanced(vertexCount, instances, vertexOffset, firstInstance);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawTriangles(const Kld::OpDrawTriangles& op)
{
	return drawPrimitives(op.vertexCount, op.vertexOffset, 0, 0, 1, 0, false, false, 0);
}

Kld::HalStatus CommandExecutor::drawIndexedTriangles(const Kld::OpDrawIndexedTriangles& op)
{
	return drawPrimitives(0, op.vertexOffset, op.indexCount, op.indexOffset, 1, 0, true, false,
			      0);
}

Kld::HalStatus CommandExecutor::drawLines(const Kld::OpDrawLines& op)
{
	return drawPrimitives(op.vertexCount, op.vertexOffset, 0, 0, 1, 0, false, true, 0);
}

Kld::HalStatus CommandExecutor::drawIndexedLines(const Kld::OpDrawIndexedLines& op)
{
	return drawPrimitives(0, op.vertexOffset, op.indexCount, op.indexOffset, 1, 0, true, true, 0);
}

Kld::HalStatus CommandExecutor::drawTrianglesInstanced(const Kld::OpDrawTrianglesInstanced& op)
{
	return drawPrimitives(op.vertexCount, op.vertexOffset, 0, 0, op.instanceCount,
			      op.firstInstance, false, false, 0);
}

Kld::HalStatus CommandExecutor::drawIndexedTrianglesInstanced(
	const Kld::OpDrawIndexedTrianglesInstanced& op)
{
	return drawPrimitives(0, op.vertexOffset, op.indexCount, op.indexOffset, op.instanceCount,
			      op.firstInstance, true, false, 0);
}

Kld::HalStatus CommandExecutor::drawLinesInstanced(const Kld::OpDrawLinesInstanced& op)
{
	return drawPrimitives(op.vertexCount, op.vertexOffset, 0, 0, op.instanceCount,
			      op.firstInstance, false, true, 0);
}

Kld::HalStatus CommandExecutor::drawIndexedLinesInstanced(
	const Kld::OpDrawIndexedLinesInstanced& op)
{
	return drawPrimitives(0, op.vertexOffset, op.indexCount, op.indexOffset, op.instanceCount,
			      op.firstInstance, true, true, 0);
}

Kld::HalStatus CommandExecutor::drawPatches(const Kld::OpDrawPatches& op)
{
	PipelineObject* object = pipeline(boundPipeline_);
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
	if (vertices > 0xFFFFFFFFull) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the patch range is too large");
	}
	if (op.indexBuffer == 0) {
		const std::uint64_t first = static_cast<std::uint64_t>(op.firstPatch) * controlPoints
			+ static_cast<std::uint64_t>(op.baseVertex);
		if (first + vertices > 0xFFFFFFFFull) {
			return fail(Kld::HalStatusCode::InvalidCommand, "the patch range is too large");
		}
		return drawPrimitives(static_cast<std::uint32_t>(vertices),
				      static_cast<std::uint32_t>(first), 0, 0, 1, 0, false, false,
				      controlPoints);
	}
	const std::uint32_t indexSize = indexBinding_.type == Kld::IndexType::Uint32 ? 4u : 2u;
	const std::uint64_t indexOffset = static_cast<std::uint64_t>(indexBinding_.offset)
		+ static_cast<std::uint64_t>(op.firstIndex) * indexSize;
	if (indexOffset > 0xFFFFFFFFull) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the patch range is too large");
	}
	return drawPrimitives(0, static_cast<std::uint32_t>(op.baseVertex),
			      static_cast<std::uint32_t>(vertices), static_cast<std::uint32_t>(indexOffset),
			      1, 0, true, false, controlPoints);
}

Kld::HalStatus CommandExecutor::dispatchMesh(const Kld::OpDispatchMesh& op)
{
	if (meshShaderTier_ == 0) {
		return failUnsupported("this device does not report mesh-shader support "
				       "(D3D12_FEATURE_D3D12_OPTIONS7::MeshShaderTier)");
	}
	PipelineObject* object = pipeline(boundPipeline_);
	if (object == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	if (!object->mesh) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "DispatchMesh requires a pipeline created with a mesh shader");
	}
	Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	const Kld::HalStatus targets = applyRenderTargets();
	if (!targets.ok()) {
		return targets;
	}
	PipelineKey key = drawState_;
	currentAttachmentFormats(key);
	key.lines = 0;
	key.patchControlPoints = 0;
	ID3D12PipelineState*& pso = object->variants[key];
	if (pso == nullptr) {
		status = buildPso(*object, key, pso);
		if (!status.ok()) {
			return status;
		}
	}
	ID3D12GraphicsCommandList* list = slot().list;
	list->SetGraphicsRootSignature(rootSignature_);
	for (std::uint32_t kind = 0; kind < 4; ++kind) {
		const D3D12_GPU_DESCRIPTOR_HANDLE base = rangeStartGpu(frameSlot_, kind);
		list->SetGraphicsRootDescriptorTable(kind, base);
		tableHandles_[kind] = base;
	}
	list->SetPipelineState(pso);
	list->RSSetViewports(1, &viewport_);
	list->RSSetScissorRects(1, &scissor_);
	if (variableShadingRateTier_ != 0) {
		const std::uint32_t combiners[2] = {
			static_cast<std::uint32_t>(modern::ShadingRateCombiner::Passthrough),
			static_cast<std::uint32_t>(modern::ShadingRateCombiner::Passthrough)
		};
		const HRESULT rateResult = modern::setShadingRate(list, shadingRate_, combiners);
		if (FAILED(rateResult)) {
			return failUnsupported("the command list does not expose "
					       "ID3D12GraphicsCommandList5::RSSetShadingRate");
		}
	}
	const HRESULT result = modern::dispatchMesh(list, op.groupCountX, op.groupCountY,
						    op.groupCountZ);
	if (FAILED(result)) {
		return failUnsupported("the command list does not expose "
				       "ID3D12GraphicsCommandList6::DispatchMesh");
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::beginStreamOutput(const Kld::OpBeginStreamOutput& op)
{
	if (streamOutputActive_) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "transform feedback is already active; end it before starting another");
	}
	PipelineObject* object = pipeline(boundPipeline_);
	if (object == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	if (object->streamOutputVaryings.empty()) {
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
	QueryPoolObject* queryObject = nullptr;
	if (op.query != 0) {
		queryObject = queryPool(op.query);
		if (queryObject == nullptr) {
			return failInvalidHandle("query pool", op.query);
		}
		if (queryObject->type != Kld::QueryType::TransformFeedbackPrimitives
		    || queryObject->count == 0) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "the stream-out query must come from a TransformFeedbackPrimitives pool");
		}
	}
	Kld::HalStatus status = transitionBuffer(*target, D3D12_RESOURCE_STATE_STREAM_OUT);
	if (!status.ok()) {
		return status;
	}
	status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	// Direct3D 12 has no offsets array: the range start belongs to the view's buffer location.
	D3D12_STREAM_OUTPUT_BUFFER_VIEW view {};
	view.BufferLocation = target->resource->GetGPUVirtualAddress() + op.offset;
	view.SizeInBytes = target->size - op.offset;
	view.BufferFilledSizeLocation = 0;
	slot().list->SOSetTargets(0, 1, &view);
	if (queryObject != nullptr) {
		slot().list->BeginQuery(queryObject->heap, D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0, 0);
	}
	streamOutputActive_ = true;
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
	const Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	if (streamOutputQueryPool_ != 0) {
		if (QueryPoolObject* queryObject = queryPool(streamOutputQueryPool_)) {
			slot().list->EndQuery(queryObject->heap,
					      D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0, 0);
		}
	}
	slot().list->SOSetTargets(0, 0, nullptr);
	streamOutputActive_ = false;
	streamOutputQueryPool_ = 0;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::dispatchCompute(const Kld::OpDispatchCompute& op)
{
	Kld::HalStatus status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	slot().list->Dispatch(op.groupCountX, op.groupCountY, op.groupCountZ);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::dispatchComputeIndirect(const Kld::OpDispatchComputeIndirect& op)
{
	BufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	Kld::HalStatus status = transitionBuffer(*object, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
	if (!status.ok()) {
		return status;
	}
	D3D12_INDIRECT_ARGUMENT_DESC argument {};
	argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
	D3D12_COMMAND_SIGNATURE_DESC signature {};
	signature.ByteStride = 12;
	signature.NumArgumentDescs = 1;
	signature.pArgumentDescs = &argument;
	ID3D12CommandSignature* commandSignature = nullptr;
	if (FAILED(context_.device()->CreateCommandSignature(&signature, nullptr,
							     IID_PPV_ARGS(&commandSignature)))) {
		return fail(Kld::HalStatusCode::BackendError, "CreateCommandSignature failed");
	}
	slot().list->ExecuteIndirect(commandSignature, 1, object->resource, op.offset, nullptr, 0);
	commandSignature->Release();
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawIndirect(const Kld::OpDrawIndirect& op)
{
	PipelineObject* object = nullptr;
	Kld::HalStatus status = prepareDraw(object, false, 0);
	if (!status.ok()) {
		return status;
	}
	BufferObject* arguments = buffer(op.buffer);
	if (arguments == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	status = transitionBuffer(*arguments, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
	if (!status.ok()) {
		return status;
	}
	D3D12_INDIRECT_ARGUMENT_DESC argument {};
	argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
	D3D12_COMMAND_SIGNATURE_DESC signature {};
	signature.ByteStride = op.stride != 0 ? op.stride : 16u;
	signature.NumArgumentDescs = 1;
	signature.pArgumentDescs = &argument;
	ID3D12CommandSignature* commandSignature = nullptr;
	if (FAILED(context_.device()->CreateCommandSignature(&signature, nullptr,
							     IID_PPV_ARGS(&commandSignature)))) {
		return fail(Kld::HalStatusCode::BackendError, "CreateCommandSignature failed");
	}
	const std::uint32_t count = std::max<std::uint32_t>(op.drawCount, 1);
	slot().list->ExecuteIndirect(commandSignature, count, arguments->resource, op.offset, nullptr,
				     0);
	commandSignature->Release();
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawIndexedIndirect(const Kld::OpDrawIndexedIndirect& op)
{
	PipelineObject* object = nullptr;
	Kld::HalStatus status = prepareDraw(object, false, 0);
	if (!status.ok()) {
		return status;
	}
	if (!indexBinding_.valid) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "an indexed indirect draw needs a bound index buffer");
	}
	BufferObject* arguments = buffer(op.buffer);
	if (arguments == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	status = transitionBuffer(*arguments, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
	if (!status.ok()) {
		return status;
	}
	D3D12_INDIRECT_ARGUMENT_DESC argument {};
	argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
	D3D12_COMMAND_SIGNATURE_DESC signature {};
	signature.ByteStride = op.stride != 0 ? op.stride : 20u;
	signature.NumArgumentDescs = 1;
	signature.pArgumentDescs = &argument;
	ID3D12CommandSignature* commandSignature = nullptr;
	if (FAILED(context_.device()->CreateCommandSignature(&signature, nullptr,
							     IID_PPV_ARGS(&commandSignature)))) {
		return fail(Kld::HalStatusCode::BackendError, "CreateCommandSignature failed");
	}
	const std::uint32_t count = std::max<std::uint32_t>(op.drawCount, 1);
	slot().list->ExecuteIndirect(commandSignature, count, arguments->resource, op.offset, nullptr,
				     0);
	commandSignature->Release();
	return Kld::HalOk;
}

}
