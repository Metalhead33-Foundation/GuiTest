/**
 * @file LteGraphMaterial.cpp
 * @brief Runtime bridge wiring `SpirvAsm` node-graph modules into Lotte pipelines.
 */
#include <Lotte/GFX/LteGraphMaterial.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

static_assert(offsetof(FrameUniforms, shadowAtlas) == 944,
	"FrameUniforms::shadowAtlas offset must match SpirvAsm ForwardFrameUniforms");

/** @brief Canonical 6-attribute vertex layout matching `lambert.vert.hlsl` and `LteDeferredPass`. */
VertexLayout canonicalGraphLayout()
{
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
}

std::uint64_t mixHash(std::uint64_t hash, std::uint64_t value) noexcept
{
	hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
	return hash;
}

Kld::ShaderStage mergeStages(Kld::ShaderStage a, Kld::ShaderStage b) noexcept
{
	return static_cast<Kld::ShaderStage>(
		static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}

void addOrMergeUniform(std::vector<Kld::UniformBufferBindingLayout>& out,
					   std::uint32_t slot, std::uint32_t size, Kld::ShaderStage stage)
{
	for (auto& entry : out) {
		if (entry.slot == slot) {
			entry.size = std::max(entry.size, size);
			entry.stages = mergeStages(entry.stages, stage);
			return;
		}
	}
	out.push_back(Kld::UniformBufferBindingLayout { slot, size, stage });
}

Kld::TextureBindingType toKldTextureType(Spirv::Graph::PortType type) noexcept
{
	switch (type) {
	case Spirv::Graph::PortType::TextureCube:
		return Kld::TextureBindingType::TextureCube;
	case Spirv::Graph::PortType::Texture2DArray:
		return Kld::TextureBindingType::ArrayTexture2D;
	default:
		return Kld::TextureBindingType::Texture2D;
	}
}

void addOrMergeTexture(std::vector<Kld::SampledTextureBindingLayout>& out,
					   std::uint32_t slot, Kld::TextureBindingType type, Kld::ShaderStage stage)
{
	for (auto& entry : out) {
		if (entry.slot == slot) {
			entry.stages = mergeStages(entry.stages, stage);
			return;
		}
	}
	out.push_back(Kld::SampledTextureBindingLayout { slot, type, 1u, stage });
}

void addOrMergeStorageBuffer(std::vector<Kld::StorageBufferBindingLayout>& out,
							 std::uint32_t slot, Kld::ShaderStage stage)
{
	for (auto& entry : out) {
		if (entry.slot == slot) {
			entry.stages = mergeStages(entry.stages, stage);
			return;
		}
	}
	out.push_back(Kld::StorageBufferBindingLayout {
		slot, 0u, Kld::StorageAccess::ReadOnly, stage });
}

void addOrMergeSampler(std::vector<Kld::SamplerBindingLayout>& out,
					   std::uint32_t slot, Kld::ShaderStage stage)
{
	for (auto& entry : out) {
		if (entry.slot == slot) {
			entry.stages = mergeStages(entry.stages, stage);
			return;
		}
	}
	out.push_back(Kld::SamplerBindingLayout { slot, 1u, stage });
}

Spirv::Graph::CodeGenOptions defaultFragmentOptions() noexcept
{
	Spirv::Graph::CodeGenOptions opts;
	opts.stage = Spirv::Graph::Stage::Fragment;
	opts.textureDescriptorSet = 0u;
	opts.samplerDescriptorSet = 1u;
	opts.uniformDescriptorSet = 2u;
	opts.storageBufferDescriptorSet = 3u;
	opts.firstTextureSlot = 0u;
	opts.firstStorageBufferSlot = 2u; // avoids collision with vertex skinning (0) and instancing (1)
	opts.frameUniformBinding = 2u;    // avoids collision with b0 FrameUniforms
	opts.materialUniformBinding = 1u; // matches gbuffer.frag material slot
	opts.vertexFrameUniformBinding = 0u;
	opts.vertexObjectUniformBinding = 4u;
	return opts;
}

Spirv::Graph::CodeGenOptions defaultVertexOptions() noexcept
{
	Spirv::Graph::CodeGenOptions opts;
	opts.stage = Spirv::Graph::Stage::Vertex;
	opts.textureDescriptorSet = 0u;
	opts.samplerDescriptorSet = 1u;
	opts.uniformDescriptorSet = 2u;
	opts.firstTextureSlot = 0u;
	opts.frameUniformBinding = 2u;    // avoids collision with b0 FrameUniforms
	opts.materialUniformBinding = 3u; // avoids collision with fragment b1
	opts.vertexFrameUniformBinding = 0u;
	opts.vertexObjectUniformBinding = 4u;
	return opts;
}

} // namespace

GraphBindingStorage::GraphBindingStorage(const GraphBindingStorage& other)
	: sampledTextures(other.sampledTextures)
	, samplers(other.samplers)
	, uniformBuffers(other.uniformBuffers)
	, storageBuffers(other.storageBuffers)
	, binding(other.binding)
{
	rebuildPointers();
}

GraphBindingStorage& GraphBindingStorage::operator=(const GraphBindingStorage& other)
{
	if (this != &other) {
		sampledTextures = other.sampledTextures;
		samplers = other.samplers;
		uniformBuffers = other.uniformBuffers;
		storageBuffers = other.storageBuffers;
		binding = other.binding;
		rebuildPointers();
	}
	return *this;
}

GraphBindingStorage::GraphBindingStorage(GraphBindingStorage&& other) noexcept
	: sampledTextures(std::move(other.sampledTextures))
	, samplers(std::move(other.samplers))
	, uniformBuffers(std::move(other.uniformBuffers))
	, storageBuffers(std::move(other.storageBuffers))
	, binding(other.binding)
{
	rebuildPointers();
}

GraphBindingStorage& GraphBindingStorage::operator=(GraphBindingStorage&& other) noexcept
{
	if (this != &other) {
		sampledTextures = std::move(other.sampledTextures);
		samplers = std::move(other.samplers);
		uniformBuffers = std::move(other.uniformBuffers);
		storageBuffers = std::move(other.storageBuffers);
		binding = other.binding;
		rebuildPointers();
	}
	return *this;
}

void GraphBindingStorage::rebuildPointers() noexcept
{
	binding.sampledTextures = sampledTextures.empty() ? nullptr : sampledTextures.data();
	binding.sampledTextureCount = static_cast<std::uint32_t>(sampledTextures.size());
	binding.samplers = samplers.empty() ? nullptr : samplers.data();
	binding.samplerCount = static_cast<std::uint32_t>(samplers.size());
	binding.uniformBuffers = uniformBuffers.empty() ? nullptr : uniformBuffers.data();
	binding.uniformBufferCount = static_cast<std::uint32_t>(uniformBuffers.size());
	binding.storageBuffers = storageBuffers.empty() ? nullptr : storageBuffers.data();
	binding.storageBufferCount = static_cast<std::uint32_t>(storageBuffers.size());
	binding.storageImages = nullptr;
	binding.storageImageCount = 0u;
}

GraphBindingStorage buildGraphBindingLayout(
	const Spirv::Graph::GeneratedLayout& fragmentLayout,
	const Spirv::Graph::GeneratedLayout* vertexLayout,
	bool pairWithLambertVert,
	bool instanced)
{
	GraphBindingStorage storage;

	// Vertex bindings.
	if (vertexLayout != nullptr) {
		if (vertexLayout->usesVertexFrameUniforms) {
			addOrMergeUniform(storage.uniformBuffers, vertexLayout->vertexFrameUniformBinding,
							  static_cast<std::uint32_t>(sizeof(FrameUniforms)),
							  Kld::ShaderStage::Vertex);
		}
		if (vertexLayout->usesVertexObjectUniforms) {
			addOrMergeUniform(storage.uniformBuffers, vertexLayout->vertexObjectUniformBinding,
							  static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
							  Kld::ShaderStage::Vertex);
		}
		if (vertexLayout->usesFrameUniforms) {
			addOrMergeUniform(storage.uniformBuffers, vertexLayout->frameUniformBinding,
							  16u, Kld::ShaderStage::Vertex);
		}
		if (vertexLayout->materialUniformBytes > 0u) {
			addOrMergeUniform(storage.uniformBuffers, vertexLayout->materialUniformBinding,
							  vertexLayout->materialUniformBytes, Kld::ShaderStage::Vertex);
		}
		for (const auto& tex : vertexLayout->textures) {
			addOrMergeTexture(storage.sampledTextures, tex.textureBinding,
							  toKldTextureType(tex.resourceType), Kld::ShaderStage::Vertex);
			addOrMergeSampler(storage.samplers, tex.samplerBinding,
							  Kld::ShaderStage::Vertex);
		}
		for (const auto& buf : vertexLayout->storageBuffers) {
			addOrMergeStorageBuffer(storage.storageBuffers, buf.binding,
									Kld::ShaderStage::Vertex);
		}
	} else if (pairWithLambertVert) {
		addOrMergeUniform(storage.uniformBuffers, 0u,
						  static_cast<std::uint32_t>(sizeof(FrameUniforms)),
						  Kld::ShaderStage::Vertex);
		addOrMergeUniform(storage.uniformBuffers, 4u,
						  static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
						  Kld::ShaderStage::Vertex);
		if (instanced) {
			addOrMergeStorageBuffer(storage.storageBuffers, 1u, Kld::ShaderStage::Vertex);
		}
	}

	// Fragment bindings (strictly only what survived dead-node pruning).
	for (const auto& tex : fragmentLayout.textures) {
		addOrMergeTexture(storage.sampledTextures, tex.textureBinding,
						  toKldTextureType(tex.resourceType), Kld::ShaderStage::Fragment);
		addOrMergeSampler(storage.samplers, tex.samplerBinding,
						  Kld::ShaderStage::Fragment);
	}
	for (const auto& buf : fragmentLayout.storageBuffers) {
		addOrMergeStorageBuffer(storage.storageBuffers, buf.binding,
								Kld::ShaderStage::Fragment);
	}
	if (fragmentLayout.usesForwardFrameUniforms) {
		addOrMergeUniform(storage.uniformBuffers, fragmentLayout.vertexFrameUniformBinding,
						  static_cast<std::uint32_t>(sizeof(FrameUniforms)),
						  Kld::ShaderStage::Fragment);
	}
	if (fragmentLayout.usesFrameUniforms) {
		addOrMergeUniform(storage.uniformBuffers, fragmentLayout.frameUniformBinding,
						  16u, Kld::ShaderStage::Fragment);
	}
	if (fragmentLayout.materialUniformBytes > 0u) {
		addOrMergeUniform(storage.uniformBuffers, fragmentLayout.materialUniformBinding,
						  fragmentLayout.materialUniformBytes, Kld::ShaderStage::Fragment);
	}

	// Deterministic slot ordering for stable pipeline keys and reflection inspection.
	std::sort(storage.uniformBuffers.begin(), storage.uniformBuffers.end(),
			  [](const auto& a, const auto& b) { return a.slot < b.slot; });
	std::sort(storage.sampledTextures.begin(), storage.sampledTextures.end(),
			  [](const auto& a, const auto& b) { return a.slot < b.slot; });
	std::sort(storage.samplers.begin(), storage.samplers.end(),
			  [](const auto& a, const auto& b) { return a.slot < b.slot; });
	std::sort(storage.storageBuffers.begin(), storage.storageBuffers.end(),
			  [](const auto& a, const auto& b) { return a.slot < b.slot; });

	storage.rebuildPointers();
	return storage;
}

std::shared_ptr<const CompiledGraphMaterial> GraphMaterialCache::compile(
	const Spirv::Graph::Graph& fragmentGraph,
	const Spirv::Graph::Graph* vertexGraph,
	const Spirv::Graph::CodeGenOptions* fragmentOptions,
	const Spirv::Graph::CodeGenOptions* vertexOptions,
	bool instanced)
{
	Spirv::Graph::CodeGenOptions fragOpts =
		fragmentOptions != nullptr ? *fragmentOptions : defaultFragmentOptions();
	fragOpts.stage = Spirv::Graph::Stage::Fragment;

	Spirv::Graph::CodeGenOptions vertOpts =
		vertexOptions != nullptr ? *vertexOptions : defaultVertexOptions();
	vertOpts.stage = Spirv::Graph::Stage::Vertex;

	std::uint64_t combinedHash = Spirv::Graph::computeTopologyHash(fragmentGraph, fragOpts);
	combinedHash = mixHash(combinedHash, (vertexGraph != nullptr ? 1u : 0u) | (instanced ? 2u : 0u));
	if (vertexGraph != nullptr) {
		combinedHash = mixHash(combinedHash,
							   Spirv::Graph::computeTopologyHash(*vertexGraph, vertOpts));
	}

	if (const auto found = entries_.find(combinedHash); found != entries_.end()) {
		return found->second;
	}

	auto compiled = std::make_shared<CompiledGraphMaterial>();
	compiled->topologyHash = combinedHash;

	const Spirv::Graph::CodeGenResult fragResult =
		Spirv::Graph::generate(fragmentGraph, fragOpts);
	++compileCount_;
	if (!fragResult.ok) {
		compiled->diagnostic = fragResult.diagnostic;
		return compiled;
	}
	compiled->fragmentLayout = fragResult.layout;

	ShaderBinary vertBinary;
	if (vertexGraph != nullptr) {
		const Spirv::Graph::CodeGenResult vertResult =
			Spirv::Graph::generate(*vertexGraph, vertOpts);
		if (!vertResult.ok) {
			compiled->diagnostic = vertResult.diagnostic;
			return compiled;
		}
		compiled->vertexLayout = vertResult.layout;
		vertBinary = ShaderBinary(Kld::ShaderStage::Vertex, vertResult.words);
	} else {
		const EmbeddedShader& vert =
			embeddedShader(instanced ? "lambert_instanced.vert" : "lambert.vert");
		vertBinary = ShaderBinary(vert.stage, vert.wordSpan());
	}

	ShaderBinary fragBinary(Kld::ShaderStage::Fragment, fragResult.words);
	const VertexLayout vertexLayout = canonicalGraphLayout();
	const std::span<const Kld::AttributeDescriptor> attrs = vertexLayout.attributes();
	compiled->pipeline = Pipeline(
		{ std::move(vertBinary), std::move(fragBinary) },
		std::vector<Kld::AttributeDescriptor>(attrs.begin(), attrs.end()),
		vertexLayout.stride());
	compiled->bindings = buildGraphBindingLayout(
		compiled->fragmentLayout,
		compiled->vertexLayout.has_value() ? &*compiled->vertexLayout : nullptr,
		vertexGraph == nullptr,
		instanced && vertexGraph == nullptr);

	entries_.emplace(combinedHash, compiled);
	return compiled;
}

Kld::HandleId GraphMaterialCache::acquirePipeline(
	ResourceFactory& factory,
	MaterialPipelineCache& pipelineCache,
	const CompiledGraphMaterial& compiled,
	const Material::RenderState& state,
	Kld::FrontFace frontFace,
	const char* debugName) const
{
	if (!compiled.ok()) {
		throw std::logic_error("GraphMaterialCache::acquirePipeline: compiled material is invalid");
	}
	return pipelineCache.acquire(factory, debugName, compiled.pipeline, state, frontFace,
								 compiled.bindings.layout());
}

std::vector<glm::fvec4> GraphMaterialInstance::packMaterialUniforms() const
{
	if (!compiled || !compiled->ok()) {
		return {};
	}
	const auto& uniforms = compiled->fragmentLayout.uniforms;
	std::vector<glm::fvec4> packed;
	packed.reserve(uniforms.size());
	for (const auto& entry : uniforms) {
		if (const auto it = uniformOverrides.find(entry.paramIndex);
			it != uniformOverrides.end()) {
			packed.push_back(it->second);
			continue;
		}
		const auto def = [&entry](std::size_t idx) -> float {
			return idx < entry.defaultValue.size() ? entry.defaultValue[idx] : 0.0f;
		};
		packed.emplace_back(def(0), def(1), def(2), def(3));
	}
	return packed;
}

Kld::HandleId GraphMaterialInstance::textureFor(
	std::uint32_t paramIndex, Kld::HandleId fallback) const noexcept
{
	if (const auto it = textureOverrides.find(paramIndex);
		it != textureOverrides.end() && it->second != 0) {
		return it->second;
	}
	return fallback;
}

Kld::HandleId GraphMaterialInstance::samplerFor(
	std::uint32_t paramIndex, Kld::HandleId fallback) const noexcept
{
	if (const auto it = samplerOverrides.find(paramIndex);
		it != samplerOverrides.end() && it->second != 0) {
		return it->second;
	}
	return fallback;
}

std::pair<Kld::HandleId, std::uint32_t> GraphMaterialInstance::storageBufferFor(
	std::uint32_t paramIndex, Kld::HandleId fallbackHandle,
	std::uint32_t fallbackBytes) const noexcept
{
	if (const auto it = storageBufferOverrides.find(paramIndex);
		it != storageBufferOverrides.end() && it->second.first != 0) {
		return it->second;
	}
	return { fallbackHandle, fallbackBytes };
}

} // namespace Gfx
} // namespace Lotte
