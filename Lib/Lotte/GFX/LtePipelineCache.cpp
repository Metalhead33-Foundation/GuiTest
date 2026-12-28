#include "LtePipelineCache.hpp"
#include <Lotte/Material/LteMaterialModel.hpp>
#include <cstring>
#include <functional>
#include <string_view>

namespace Lotte {
namespace Gfx {

namespace {

std::uint64_t mix(std::uint64_t hash, std::uint64_t value) noexcept
{
	hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
	return hash;
}

std::uint64_t hashString(std::string_view text) noexcept
{
	std::uint64_t hash = 1469598103934665603ull;
	for (const char character : text) {
		hash ^= static_cast<unsigned char>(character);
		hash *= 1099511628211ull;
	}
	return hash;
}

} // namespace

std::size_t PipelineKeyHash::operator()(const PipelineKey& key) const noexcept
{
	std::uint64_t hash = key.shaderHash;
	hash = mix(hash, key.vertexHash);
	hash = mix(hash, key.bindingHash);
	hash = mix(hash, key.patchControlPoints);
	hash = mix(hash, key.skinned ? 1u : 0u);
	return static_cast<std::size_t>(hash);
}

PipelineKey pipelineKeyFor(const Pipeline& pipeline, const Kld::PipelineBindingLayout* binding,
			   std::uint32_t patchControlPoints, bool skinned)
{
	PipelineKey key;
	key.patchControlPoints = patchControlPoints;
	key.skinned = skinned;
	for (const ShaderBinary& binary : pipeline.shaderBinaries()) {
		key.shaderHash = mix(key.shaderHash, binary.contentHash());
	}
	const Kld::VertexDescriptor vertex = pipeline.vertexInput();
	key.vertexHash = mix(key.vertexHash, vertex.stride);
	key.vertexHash = mix(key.vertexHash, vertex.instanceStride);
	for (const Kld::AttributeDescriptor& attribute : vertex.descriptors) {
		key.vertexHash = mix(key.vertexHash, hashString(attribute.SemanticName));
		key.vertexHash = mix(key.vertexHash, attribute.SemanticIndex);
		key.vertexHash = mix(key.vertexHash, static_cast<std::uint64_t>(attribute.type));
		key.vertexHash = mix(key.vertexHash, attribute.offset);
		key.vertexHash = mix(key.vertexHash, static_cast<std::uint64_t>(attribute.step));
	}
	if (binding != nullptr) {
		for (std::uint32_t i = 0; i < binding->uniformBufferCount; ++i) {
			const auto& entry = binding->uniformBuffers[i];
			key.bindingHash = mix(key.bindingHash, entry.slot);
			key.bindingHash = mix(key.bindingHash, entry.size);
			key.bindingHash = mix(key.bindingHash, static_cast<std::uint64_t>(entry.stages));
		}
		for (std::uint32_t i = 0; i < binding->sampledTextureCount; ++i) {
			const auto& entry = binding->sampledTextures[i];
			key.bindingHash = mix(key.bindingHash, entry.slot);
			key.bindingHash = mix(key.bindingHash, static_cast<std::uint64_t>(entry.type));
			key.bindingHash = mix(key.bindingHash, entry.count);
			key.bindingHash = mix(key.bindingHash, static_cast<std::uint64_t>(entry.stages));
		}
		for (std::uint32_t i = 0; i < binding->samplerCount; ++i) {
			const auto& entry = binding->samplers[i];
			key.bindingHash = mix(key.bindingHash, entry.slot);
			key.bindingHash = mix(key.bindingHash, entry.count);
			key.bindingHash = mix(key.bindingHash, static_cast<std::uint64_t>(entry.stages));
		}
		for (std::uint32_t i = 0; i < binding->storageBufferCount; ++i) {
			const auto& entry = binding->storageBuffers[i];
			key.bindingHash = mix(key.bindingHash, entry.slot);
			key.bindingHash = mix(key.bindingHash, entry.size);
			key.bindingHash = mix(key.bindingHash, static_cast<std::uint64_t>(entry.access));
			key.bindingHash = mix(key.bindingHash, static_cast<std::uint64_t>(entry.stages));
		}
		for (std::uint32_t i = 0; i < binding->storageImageCount; ++i) {
			const auto& entry = binding->storageImages[i];
			key.bindingHash = mix(key.bindingHash, entry.slot);
			key.bindingHash = mix(key.bindingHash, static_cast<std::uint64_t>(entry.access));
			key.bindingHash = mix(key.bindingHash, static_cast<std::uint64_t>(entry.stages));
			key.bindingHash = mix(key.bindingHash, entry.count);
		}
	}
	return key;
}

/**
 * @brief Owning copies of a binding layout's arrays.
 *
 * The create command keeps the layout pointer until submission, so the cache entry has to own
 * what the caller handed in for a temporary. Both pipeline caches store this block instead of
 * their own copy of the five arrays.
 */
struct BindingStorage {
	std::vector<Kld::SampledTextureBindingLayout> sampledTextures;
	std::vector<Kld::SamplerBindingLayout> samplers;
	std::vector<Kld::UniformBufferBindingLayout> uniformBuffers;
	std::vector<Kld::StorageBufferBindingLayout> storageBuffers;
	std::vector<Kld::StorageImageBindingLayout> storageImages;
	Kld::PipelineBindingLayout binding {};

	/// @brief Copies @p source into the arrays and repoints @ref binding at them.
	void copyFrom(const Kld::PipelineBindingLayout* source)
	{
		if (source == nullptr) return;
		const auto copyArray = [](const auto* from, std::uint32_t count, auto& to) {
			if (from != nullptr && count != 0) {
				to.assign(from, from + count);
			} else {
				to.clear();
			}
		};
		copyArray(source->sampledTextures, source->sampledTextureCount, sampledTextures);
		copyArray(source->samplers, source->samplerCount, samplers);
		copyArray(source->uniformBuffers, source->uniformBufferCount, uniformBuffers);
		copyArray(source->storageBuffers, source->storageBufferCount, storageBuffers);
		copyArray(source->storageImages, source->storageImageCount, storageImages);
		binding = *source;
		binding.sampledTextures = sampledTextures.empty() ? nullptr : sampledTextures.data();
		binding.sampledTextureCount = static_cast<std::uint32_t>(sampledTextures.size());
		binding.samplers = samplers.empty() ? nullptr : samplers.data();
		binding.samplerCount = static_cast<std::uint32_t>(samplers.size());
		binding.uniformBuffers = uniformBuffers.empty() ? nullptr : uniformBuffers.data();
		binding.uniformBufferCount = static_cast<std::uint32_t>(uniformBuffers.size());
		binding.storageBuffers = storageBuffers.empty() ? nullptr : storageBuffers.data();
		binding.storageBufferCount = static_cast<std::uint32_t>(storageBuffers.size());
		binding.storageImages = storageImages.empty() ? nullptr : storageImages.data();
		binding.storageImageCount = static_cast<std::uint32_t>(storageImages.size());
	}

	/// @brief The layout pointer the create command should see for @p source.
	[[nodiscard]] const Kld::PipelineBindingLayout* pointer(
			const Kld::PipelineBindingLayout* source) const noexcept
	{
		return source != nullptr ? &binding : nullptr;
	}
};

struct GraphicsPipelineCache::Entry {
	Pipeline source;
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	BindingStorage bindings;
	Lotte::Pipeline handle;
};

Kld::HandleId GraphicsPipelineCache::acquire(ResourceFactory& factory, const char* name,
					     const Pipeline& pipeline,
					     const Kld::PipelineBindingLayout* binding,
					     std::uint32_t patchControlPoints, bool skinned)
{
	const PipelineKey key = pipelineKeyFor(pipeline, binding, patchControlPoints, skinned);
	const auto found = entries_.find(key);
	if (found != entries_.end()) return found->second->handle.id();
	auto entry = std::make_shared<Entry>();
	entry->source = pipeline;
	entry->binaries = entry->source.shaderDescriptors();
	entry->vertexInput = entry->source.vertexInput();
	entry->bindings.copyFrom(binding);
	entry->handle = factory.createPipeline(
		name, entry->binaries.data(), static_cast<std::uint32_t>(entry->binaries.size()),
		&entry->vertexInput, entry->bindings.pointer(binding));
	// The create command keeps pointers into the entry until submission; let the factory
	// retain it so a cache that is cleared early cannot leave those pointers dangling.
	factory.retain(entry);
	const Kld::HandleId id = entry->handle.id();
	entries_.emplace(key, std::move(entry));
	return id;
}

Kld::GraphicsPipelineState pipelineStateFor(const Material::RenderState& state,
										 Kld::FrontFace frontFace)
{
	Kld::GraphicsPipelineState fixed {};
	fixed.rasterizer.cullMode = state.cull;
	fixed.rasterizer.frontFace = frontFace;
	fixed.rasterizer.polygonMode = state.wireframe ? Kld::PolygonMode::Line : Kld::PolygonMode::Fill;
	// `polygonOffset` is a material property (decals, z-fighting surfaces): `factor` is the
	// slope-scaled factor and `units` the constant, the OpenGL `glPolygonOffset(factor, units)`
	// reading the `.lss` directive documents. Before the one mapping existed the dynamic path
	// dropped both; the rasterizer operation has the fields, so they are mapped here.
	fixed.rasterizer.depthBiasEnabled = state.polygonOffset;
	fixed.rasterizer.depthBiasSlopeFactor = state.polygonOffsetFactor;
	fixed.rasterizer.depthBiasConstantFactor = state.polygonOffsetUnits;
	fixed.depthStencil.depthTestEnabled = state.depth.testEnabled;
	fixed.depthStencil.depthWriteEnabled = state.depth.writeEnabled;
	fixed.depthStencil.depthCompare = state.depth.compare;
	const auto mapStencilFace = [](const Material::StencilFaceState& source) noexcept {
		Kld::StencilFaceState face {};
		face.failOp = source.failOp;
		face.passOp = source.passOp;
		face.depthFailOp = source.depthFailOp;
		face.compareOp = source.compare;
		face.compareMask = source.compareMask;
		face.writeMask = source.writeMask;
		face.reference = source.reference;
		return face;
	};
	fixed.depthStencil.stencilTestEnabled = state.stencil.enabled;
	fixed.depthStencil.front = mapStencilFace(state.stencil.front);
	fixed.depthStencil.back = mapStencilFace(state.stencil.back);
	fixed.blend.enabled = state.blend.enabled;
	fixed.blend.srcColor = state.blend.srcColour;
	fixed.blend.dstColor = state.blend.dstColour;
	fixed.blend.colorOp = state.blend.colourOp;
	fixed.blend.srcAlpha = state.blend.srcAlpha;
	fixed.blend.dstAlpha = state.blend.dstAlpha;
	fixed.blend.alphaOp = state.blend.alphaOp;
	fixed.blend.colorWriteMask = state.colourWriteMask;
	fixed.blend.alphaToCoverage = state.blend.alphaToCoverage;
	fixed.blend.logicalOpEnabled = false;
	fixed.blend.logicalOp = Kld::LogicalBlendOp::And;
	return fixed;
}

void applyMaterialState(CommandBuffer& commands, const Material::RenderState& state,
			Kld::FrontFace frontFace)
{
	// The dynamic form of `pipelineStateFor`: one mapping feeds both the ops and the baked
	// pipeline, so the two paths cannot drift.
	const Kld::GraphicsPipelineState fixed = pipelineStateFor(state, frontFace);
	commands.push({ Kld::Opcode::SetRasterizerState,
		{ .opSetRasterizerState = fixed.rasterizer } });
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = fixed.depthStencil } });
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = fixed.blend } });
}

namespace {

/// @brief Folds a float's bit pattern into @p hash, so two states that differ only in a bias
///        factor hash apart.
std::uint64_t hashFloat(std::uint64_t hash, float value) noexcept
{
	std::uint32_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	return mix(hash, bits);
}

/// @brief Folds one stencil face into @p hash.
std::uint64_t hashStencilFace(std::uint64_t hash, const Kld::StencilFaceState& face) noexcept
{
	hash = mix(hash, static_cast<std::uint64_t>(face.failOp));
	hash = mix(hash, static_cast<std::uint64_t>(face.passOp));
	hash = mix(hash, static_cast<std::uint64_t>(face.depthFailOp));
	hash = mix(hash, static_cast<std::uint64_t>(face.compareOp));
	hash = mix(hash, face.reference);
	hash = mix(hash, face.compareMask);
	hash = mix(hash, face.writeMask);
	return hash;
}

} // namespace

std::uint64_t pipelineStateHash(const Kld::GraphicsPipelineState& state) noexcept
{
	std::uint64_t hash = 0x9e3779b97f4a7c15ull;
	const Kld::OpSetBlendState& blend = state.blend;
	hash = mix(hash, blend.enabled ? 1u : 0u);
	hash = mix(hash, static_cast<std::uint64_t>(blend.srcColor));
	hash = mix(hash, static_cast<std::uint64_t>(blend.dstColor));
	hash = mix(hash, static_cast<std::uint64_t>(blend.colorOp));
	hash = mix(hash, static_cast<std::uint64_t>(blend.srcAlpha));
	hash = mix(hash, static_cast<std::uint64_t>(blend.dstAlpha));
	hash = mix(hash, static_cast<std::uint64_t>(blend.alphaOp));
	hash = mix(hash, blend.colorWriteMask);
	hash = mix(hash, blend.alphaToCoverage ? 1u : 0u);
	hash = mix(hash, blend.logicalOpEnabled ? 1u : 0u);
	hash = mix(hash, static_cast<std::uint64_t>(blend.logicalOp));

	const Kld::OpSetDepthStencilState& depth = state.depthStencil;
	hash = mix(hash, depth.depthTestEnabled ? 1u : 0u);
	hash = mix(hash, depth.depthWriteEnabled ? 1u : 0u);
	hash = mix(hash, static_cast<std::uint64_t>(depth.depthCompare));
	hash = mix(hash, depth.stencilTestEnabled ? 1u : 0u);
	hash = hashStencilFace(hash, depth.front);
	hash = hashStencilFace(hash, depth.back);

	const Kld::OpSetRasterizerState& raster = state.rasterizer;
	hash = mix(hash, static_cast<std::uint64_t>(raster.cullMode));
	hash = mix(hash, static_cast<std::uint64_t>(raster.frontFace));
	hash = mix(hash, static_cast<std::uint64_t>(raster.polygonMode));
	hash = mix(hash, raster.depthClampEnabled ? 1u : 0u);
	hash = mix(hash, raster.depthBiasEnabled ? 1u : 0u);
	hash = hashFloat(hash, raster.depthBiasConstantFactor);
	hash = hashFloat(hash, raster.depthBiasClamp);
	hash = hashFloat(hash, raster.depthBiasSlopeFactor);
	hash = mix(hash, static_cast<std::uint64_t>(raster.conservativeRaster));
	hash = mix(hash, raster.forcedSampleCount);
	hash = mix(hash, static_cast<std::uint64_t>(raster.shadingRate));
	hash = mix(hash, raster.rasterizerOrderedViews ? 1u : 0u);
	return hash;
}

std::size_t MaterialPipelineKeyHash::operator()(const MaterialPipelineKey& key) const noexcept
{
	std::uint64_t hash = static_cast<std::uint64_t>(PipelineKeyHash {}(key.pipeline));
	hash = mix(hash, key.stateHash);
	return static_cast<std::size_t>(hash);
}

struct MaterialPipelineCache::Entry {
	Pipeline source;
	Kld::GraphicsPipelineState fixedState {};
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	BindingStorage bindings;
	Lotte::Pipeline handle;
};

Kld::HandleId MaterialPipelineCache::acquire(ResourceFactory& factory, const char* name,
					     const Pipeline& pipeline,
					     const Material::RenderState& state,
					     Kld::FrontFace frontFace,
					     const Kld::PipelineBindingLayout* binding,
					     std::uint32_t patchControlPoints, bool skinned)
{
	return acquireFixed(factory, name, pipeline, pipelineStateFor(state, frontFace), binding,
			    patchControlPoints, skinned);
}

Kld::HandleId MaterialPipelineCache::acquireFixed(ResourceFactory& factory, const char* name,
						  const Pipeline& pipeline,
						  const Kld::GraphicsPipelineState& fixed,
						  const Kld::PipelineBindingLayout* binding,
						  std::uint32_t patchControlPoints, bool skinned)
{
	return acquireFixedWithKey(factory, name, pipeline,
				   pipelineKeyFor(pipeline, binding, patchControlPoints, skinned),
				   fixed, binding);
}

Kld::HandleId MaterialPipelineCache::acquireFixedWithKey(ResourceFactory& factory, const char* name,
							 const Pipeline& pipeline,
							 const PipelineKey& pipelineKey,
							 const Kld::GraphicsPipelineState& fixed,
							 const Kld::PipelineBindingLayout* binding)
{
	MaterialPipelineKey key;
	key.pipeline = pipelineKey;
	key.stateHash = pipelineStateHash(fixed);
	const auto found = entries_.find(key);
	if (found != entries_.end()) return found->second->handle.id();
	auto entry = std::make_shared<Entry>();
	entry->source = pipeline;
	entry->fixedState = fixed;
	entry->binaries = entry->source.shaderDescriptors();
	entry->vertexInput = entry->source.vertexInput();
	entry->bindings.copyFrom(binding);
	// The state is part of the creation record (`OpCreatePipeline::state`): the backend applies it
	// as if the three state ops had been recorded right before every bind of this pipeline.
	entry->handle = factory.createPipeline(
		name, entry->binaries.data(), static_cast<std::uint32_t>(entry->binaries.size()),
		&entry->vertexInput, entry->bindings.pointer(binding), &entry->fixedState);
	factory.retain(entry);
	const Kld::HandleId id = entry->handle.id();
	entries_.emplace(key, std::move(entry));
	return id;
}

void RenderStateCache::record(CommandBuffer& commands, const Material::RenderState& state,
			      Kld::FrontFace frontFace)
{
	if (known_ && last_ == state && lastFrontFace_ == frontFace) return;
	applyMaterialState(commands, state, frontFace);
	last_ = state;
	lastFrontFace_ = frontFace;
	known_ = true;
}

} // namespace Gfx
} // namespace Lotte
