#include "LtePipelineCache.hpp"
#include <Lotte/Material/LteMaterialModel.hpp>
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
		key.shaderHash = mix(key.shaderHash, static_cast<std::uint64_t>(binary.stage()));
		key.shaderHash = mix(key.shaderHash, binary.words().size());
		for (const std::uint32_t word : binary.words()) {
			key.shaderHash = mix(key.shaderHash, word);
		}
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

struct GraphicsPipelineCache::Entry {
	Pipeline source;
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	std::vector<Kld::SampledTextureBindingLayout> sampledTextures;
	std::vector<Kld::SamplerBindingLayout> samplers;
	std::vector<Kld::UniformBufferBindingLayout> uniformBuffers;
	std::vector<Kld::StorageBufferBindingLayout> storageBuffers;
	std::vector<Kld::StorageImageBindingLayout> storageImages;
	Kld::PipelineBindingLayout binding {};
	Lotte::Pipeline handle;

	void copyBinding(const Kld::PipelineBindingLayout* sourceBinding)
	{
		if (sourceBinding == nullptr) return;
		const auto copyArray = [](const auto* source, std::uint32_t count, auto& destination) {
			if (source != nullptr && count != 0) {
				destination.assign(source, source + count);
			} else {
				destination.clear();
			}
		};
		copyArray(sourceBinding->sampledTextures, sourceBinding->sampledTextureCount,
			  sampledTextures);
		copyArray(sourceBinding->samplers, sourceBinding->samplerCount, samplers);
		copyArray(sourceBinding->uniformBuffers, sourceBinding->uniformBufferCount,
			  uniformBuffers);
		copyArray(sourceBinding->storageBuffers, sourceBinding->storageBufferCount,
			  storageBuffers);
		copyArray(sourceBinding->storageImages, sourceBinding->storageImageCount,
			  storageImages);
		binding = *sourceBinding;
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
	entry->copyBinding(binding);
	entry->handle = factory.createPipeline(
		name, entry->binaries.data(), static_cast<std::uint32_t>(entry->binaries.size()),
		&entry->vertexInput, binding != nullptr ? &entry->binding : nullptr);
	// The create command keeps pointers into the entry until submission; let the factory
	// retain it so a cache that is cleared early cannot leave those pointers dangling.
	factory.retain(entry);
	const Kld::HandleId id = entry->handle.id();
	entries_.emplace(key, std::move(entry));
	return id;
}

void applyMaterialState(CommandBuffer& commands, const Material::RenderState& state,
			Kld::FrontFace frontFace)
{
	Kld::OpSetRasterizerState raster {};
	raster.cullMode = state.cull;
	raster.frontFace = frontFace;
	raster.polygonMode = state.wireframe ? Kld::PolygonMode::Line : Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState,
		{ .opSetRasterizerState = raster } });

	Kld::OpSetDepthStencilState depth {};
	depth.depthTestEnabled = state.depth.testEnabled;
	depth.depthWriteEnabled = state.depth.writeEnabled;
	depth.depthCompare = state.depth.compare;
	depth.stencilTestEnabled = false;
	depth.front.compareOp = Kld::CompareOp::AlwaysPass;
	depth.front.failOp = Kld::StencilOp::Keep;
	depth.front.passOp = Kld::StencilOp::Keep;
	depth.front.depthFailOp = Kld::StencilOp::Keep;
	depth.back = depth.front;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = depth } });

	Kld::OpSetBlendState blend {};
	blend.enabled = state.blend.enabled;
	blend.srcColor = state.blend.srcColour;
	blend.dstColor = state.blend.dstColour;
	blend.colorOp = state.blend.colourOp;
	blend.srcAlpha = state.blend.srcAlpha;
	blend.dstAlpha = state.blend.dstAlpha;
	blend.alphaOp = state.blend.alphaOp;
	blend.colorWriteMask = state.colourWriteMask;
	blend.alphaToCoverage = state.blend.alphaToCoverage;
	blend.logicalOpEnabled = false;
	blend.logicalOp = Kld::LogicalBlendOp::And;
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blend } });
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
