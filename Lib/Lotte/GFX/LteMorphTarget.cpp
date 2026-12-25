#include <Lotte/GFX/LteMorphTarget.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gfx {

bool MorphTargetSet::addTarget(MorphTarget target, float weight)
{
	const auto valid = [this](const std::vector<glm::fvec3>& deltas) {
		return deltas.empty() || deltas.size() == vertexCount_;
	};
	if (!valid(target.positions) || !valid(target.normals) || !valid(target.tangents)) {
		return false;
	}
	if (target.minWeight > target.maxWeight) {
		return false;
	}
	targets_.push_back(std::move(target));
	weights_.push_back(std::clamp(weight, targets_.back().minWeight, targets_.back().maxWeight));
	previousWeights_.push_back(0.0f);
	return true;
}

void MorphTargetSet::setWeight(std::uint32_t target, float weight) noexcept
{
	if (target >= weights_.size()) {
		return;
	}
	weights_[target] = std::clamp(weight, targets_[target].minWeight, targets_[target].maxWeight);
}

float MorphTargetSet::weight(std::uint32_t target) const noexcept
{
	return target < weights_.size() ? weights_[target] : 0.0f;
}

glm::fvec3 MorphTargetSet::displacement(std::uint32_t vertex) const noexcept
{
	glm::fvec3 result(0.0f);
	if (vertex >= vertexCount_) {
		return result;
	}
	for (std::size_t target = 0; target < targets_.size(); ++target) {
		const auto& positions = targets_[target].positions;
		if (vertex < positions.size()) {
			result += weights_[target] * positions[vertex];
		}
	}
	return result;
}

glm::fvec3 MorphTargetSet::normalDelta(std::uint32_t vertex) const noexcept
{
	glm::fvec3 result(0.0f);
	if (vertex >= vertexCount_) {
		return result;
	}
	for (std::size_t target = 0; target < targets_.size(); ++target) {
		const auto& normals = targets_[target].normals;
		if (vertex < normals.size()) {
			result += weights_[target] * normals[vertex];
		}
	}
	return result;
}

glm::fvec3 MorphTargetSet::previousDisplacement(std::uint32_t vertex) const noexcept
{
	glm::fvec3 result(0.0f);
	if (vertex >= vertexCount_ || previousWeights_.size() != targets_.size()) {
		return result;
	}
	for (std::size_t target = 0; target < targets_.size(); ++target) {
		const auto& positions = targets_[target].positions;
		if (vertex < positions.size()) {
			result += previousWeights_[target] * positions[vertex];
		}
	}
	return result;
}

glm::fvec3 MorphTargetSet::motionDelta(std::uint32_t vertex) const noexcept
{
	return displacement(vertex) - previousDisplacement(vertex);
}

} // namespace Gfx
} // namespace Lotte
