/**
 * @file LtePipeline.cpp
 * @brief Implements the pipeline container declared in LtePipeline.hpp.
 *
 * There is no shader compiler in this file any more: modules are compiled offline by
 * `ShaderGen` and linked in as byte arrays (`GFX/LteEmbeddedShader.hpp`). What is left
 * owns the descriptor arrays Kaldi reads and nothing else.
 */
#include "LtePipeline.hpp"
#include <utility>

namespace Lotte {
namespace Gfx {

/** @brief Copies a non-owning run of words into the owning container. */
ShaderBinary::ShaderBinary(Kld::ShaderStage stage, std::span<const uint32_t> words)
	: stage_(stage)
	, words_(words.begin(), words.end())
{
}

ShaderBinary::ShaderBinary()
	: stage_(Kld::ShaderStage::Vertex)
{
}

ShaderBinary::ShaderBinary(Kld::ShaderStage stage, std::vector<uint32_t> words)
	: stage_(stage)
	, words_(std::move(words))
{
}

std::uint64_t ShaderBinary::contentHash() const noexcept
{
	if (!hashValid_) {
		auto mixHash = [](std::uint64_t hash, std::uint64_t value) noexcept {
			hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
			return hash;
		};
		std::uint64_t hash = 0u;
		hash = mixHash(hash, static_cast<std::uint64_t>(stage_));
		hash = mixHash(hash, words_.size());
		for (const std::uint32_t word : words_) {
			hash = mixHash(hash, word);
		}
		cachedHash_ = hash;
		hashValid_ = true;
	}
	return cachedHash_;
}

Kld::ShaderBinaryDescriptor ShaderBinary::descriptor() const noexcept
{
	Kld::ShaderBinaryDescriptor descriptor{};
	descriptor.stage = stage_;
	descriptor.spirv = words_.data();
	descriptor.wordCount = words_.size();
	return descriptor;
}

Pipeline::Pipeline() = default;

Pipeline::Pipeline(std::vector<ShaderBinary> shaderBinaries,
				   std::vector<Kld::AttributeDescriptor> attributes,
				   std::size_t stride,
				   std::size_t instanceStride)
	: shaderBinaries_(std::move(shaderBinaries))
	, attributes_(std::move(attributes))
	, stride_(stride)
	, instanceStride_(instanceStride)
{
}

Kld::VertexDescriptor Pipeline::vertexInput() const noexcept
{
	Kld::VertexDescriptor descriptor{};
	descriptor.stride = stride_;
	descriptor.descriptors = std::span<const Kld::AttributeDescriptor>(attributes_.data(), attributes_.size());
	descriptor.instanceStride = instanceStride_;
	return descriptor;
}

void Pipeline::setVertexAttributes(std::vector<Kld::AttributeDescriptor> attributes, std::size_t stride,
								   std::size_t instanceStride)
{
	attributes_ = std::move(attributes);
	stride_ = stride;
	instanceStride_ = instanceStride;
}

std::vector<Kld::ShaderBinaryDescriptor> Pipeline::shaderDescriptors() const
{
	std::vector<Kld::ShaderBinaryDescriptor> descriptors;
	descriptors.reserve(shaderBinaries_.size());
	for (const ShaderBinary& binary : shaderBinaries_) {
		descriptors.push_back(binary.descriptor());
	}
	return descriptors;
}

const ShaderBinary* Pipeline::findStage(Kld::ShaderStage stage) const noexcept
{
	for (const ShaderBinary& binary : shaderBinaries_) {
		if (binary.stage() == stage) {
			return &binary;
		}
	}
	return nullptr;
}

const char* shaderStageName(Kld::ShaderStage stage) noexcept
{
	switch (stage) {
		case Kld::ShaderStage::Vertex: return "vertex";
		case Kld::ShaderStage::Fragment: return "fragment";
		case Kld::ShaderStage::Geometry: return "geometry";
		case Kld::ShaderStage::TessControl: return "tess-control";
		case Kld::ShaderStage::TessEvaluation: return "tess-evaluation";
		case Kld::ShaderStage::Compute: return "compute";
	}
	return "unknown";
}

} // namespace Gfx
} // namespace Lotte
