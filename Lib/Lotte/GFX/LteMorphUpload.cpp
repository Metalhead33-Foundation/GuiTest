#include <Lotte/GFX/LteMorphUpload.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gfx {
namespace {

glm::fvec4 deltaTexel(const std::vector<glm::fvec3>& deltas, std::uint32_t vertex) noexcept
{
	if (vertex >= deltas.size())
		return glm::fvec4(0.0f);
	const glm::fvec3& value = deltas[vertex];
	return glm::fvec4(value.x, value.y, value.z, 0.0f);
}

} // namespace

UploadedMorphTargets::~UploadedMorphTargets() = default;
UploadedMorphTargets::UploadedMorphTargets(UploadedMorphTargets&&) noexcept = default;
UploadedMorphTargets& UploadedMorphTargets::operator=(UploadedMorphTargets&&) noexcept = default;

UploadedMorphTargets UploadedMorphTargets::create(ResourceFactory& factory,
		const MorphTargetSet& set)
{
	UploadedMorphTargets result;
	result.targetCount_ = set.targetCount();
	result.vertexCount_ = set.vertexCount();
	if (result.targetCount_ == 0u || result.vertexCount_ == 0u)
		return result;
	result.weightTexelCount_ = (result.targetCount_ + 3u) / 4u;
	const std::size_t deltaTexels = std::size_t(result.targetCount_)
		* std::size_t(result.vertexCount_) * MorphTexelsPerVertex;
	result.texels_ = std::make_shared<std::vector<glm::fvec4>>(
		std::size_t(result.weightTexelCount_) + deltaTexels, glm::fvec4(0.0f));

	result.uploadedWeights_.assign(set.weights().begin(), set.weights().end());
	result.uploadedWeights_.resize(result.targetCount_, 0.0f);
	for (std::uint32_t target = 0; target < result.targetCount_; ++target) {
		const float weight = result.uploadedWeights_[target];
		(*result.texels_)[target / 4u][target % 4u] = weight;
	}
	const std::span<const MorphTarget> targets = set.targets();
	for (std::uint32_t target = 0; target < result.targetCount_; ++target) {
		if (target >= targets.size())
			break;
		const MorphTarget& source = targets[target];
		for (std::uint32_t vertex = 0; vertex < result.vertexCount_; ++vertex) {
			const std::size_t base = std::size_t(result.weightTexelCount_)
				+ (std::size_t(target) * result.vertexCount_ + vertex) * MorphTexelsPerVertex;
			(*result.texels_)[base + 0u] = deltaTexel(source.positions, vertex);
			(*result.texels_)[base + 1u] = deltaTexel(source.normals, vertex);
			(*result.texels_)[base + 2u] = deltaTexel(source.tangents, vertex);
		}
	}
	const std::uint32_t bytes = result.byteSize();
	if (bytes == 0u)
		return result;
	result.buffer_ = factory.createBuffer(bytes, Kld::BUFFER_USAGE_STORAGE,
		result.texels_->data(), result.texels_);
	return result;
}

void UploadedMorphTargets::recordUpdateWeights(CommandBuffer& commands,
		const MorphTargetSet& set) const
{
	if (!isValid() || set.targetCount() != targetCount_ || set.vertexCount() != vertexCount_)
		return;
	std::vector<float> next(set.weights().begin(), set.weights().end());
	next.resize(targetCount_, 0.0f);
	if (next == uploadedWeights_)
		return;
	for (std::uint32_t target = 0; target < targetCount_; ++target)
		(*texels_)[target / 4u][target % 4u] = next[target];
	uploadedWeights_ = std::move(next);
	const std::uint32_t weightBytes = static_cast<std::uint32_t>(
		weightTexelCount_ * sizeof(glm::fvec4));
	buffer_.update(0u, weightBytes, texels_->data());
	(void)commands;
}

void UploadedMorphTargets::recordBind(CommandBuffer& commands, std::uint32_t slot) const
{
	if (!isValid())
		return;
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { slot, buffer_.id(), 0, byteSize(),
			Kld::StorageAccess::ReadOnly } } });
}

MorphPreviousWeights::~MorphPreviousWeights() = default;
MorphPreviousWeights::MorphPreviousWeights(MorphPreviousWeights&&) noexcept = default;
MorphPreviousWeights& MorphPreviousWeights::operator=(MorphPreviousWeights&&) noexcept = default;

MorphPreviousWeights MorphPreviousWeights::create(ResourceFactory& factory,
		const MorphTargetSet& set)
{
	MorphPreviousWeights result;
	result.targetCount_ = set.targetCount();
	if (result.targetCount_ == 0u)
		return result;
	result.texelCount_ = (result.targetCount_ + 3u) / 4u;
	result.texels_ = std::make_shared<std::vector<glm::fvec4>>(
		std::size_t(result.texelCount_), glm::fvec4(0.0f));
	result.uploadedWeights_.assign(set.previousWeights().begin(), set.previousWeights().end());
	result.uploadedWeights_.resize(result.targetCount_, 0.0f);
	for (std::uint32_t target = 0; target < result.targetCount_; ++target)
		(*result.texels_)[target / 4u][target % 4u] = result.uploadedWeights_[target];
	result.buffer_ = factory.createBuffer(result.byteSize(), Kld::BUFFER_USAGE_STORAGE,
		result.texels_->data(), result.texels_);
	return result;
}

void MorphPreviousWeights::recordUpdate(CommandBuffer& commands,
		const MorphTargetSet& set) const
{
	if (!isValid() || set.targetCount() != targetCount_)
		return;
	std::vector<float> next(set.previousWeights().begin(), set.previousWeights().end());
	next.resize(targetCount_, 0.0f);
	if (next == uploadedWeights_)
		return;
	for (std::uint32_t target = 0; target < targetCount_; ++target)
		(*texels_)[target / 4u][target % 4u] = next[target];
	uploadedWeights_ = std::move(next);
	buffer_.update(0u, byteSize(), texels_->data());
	(void)commands;
}

void MorphPreviousWeights::recordBind(CommandBuffer& commands, std::uint32_t slot) const
{
	if (!isValid())
		return;
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { slot, buffer_.id(), 0, byteSize(),
			Kld::StorageAccess::ReadOnly } } });
}

} // namespace Gfx
} // namespace Lotte
