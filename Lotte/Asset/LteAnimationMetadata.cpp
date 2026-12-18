#include <Lotte/Asset/LteAnimationMetadata.hpp>
#include <algorithm>

namespace Lotte {
namespace Asset {

namespace {

/// @brief Appends notifies inside an interval; `includeStart` controls the left end.
void collectRange(const AnimationClipMetadata& clip, float low, float high, bool includeLow,
		std::vector<FiredNotify>& out)
{
	struct Hit {
		float time = 0.0f;
		std::size_t index = 0;
		const AnimationNotify* notify = nullptr;
	};
	std::vector<Hit> hits;
	for (std::size_t index = 0; index < clip.notifies.size(); ++index) {
		const AnimationNotify& notify = clip.notifies[index];
		const float time = std::clamp(notify.normalisedTime, 0.0f, 1.0f);
		const bool afterLow = includeLow ? time >= low : time > low;
		if (afterLow && time <= high)
			hits.push_back(Hit { time, index, &notify });
	}
	std::stable_sort(hits.begin(), hits.end(), [](const Hit& left, const Hit& right) {
		if (left.time != right.time)
			return left.time < right.time;
		return left.index < right.index;
	});
	for (const Hit& hit : hits)
		out.push_back(FiredNotify { hit.notify->name, hit.time });
}

} // namespace

std::vector<FiredNotify> advanceAnimationNotifies(float previousTime, float currentTime,
const AnimationClipMetadata& clip, bool loop)
{
	std::vector<FiredNotify> fired;
	if (clip.notifies.empty())
		return fired;
	const float previous = std::clamp(previousTime, 0.0f, 1.0f);
	const float current = std::clamp(currentTime, 0.0f, 1.0f);
	if (current == previous)
		return fired;
	if (loop && current < previous) {
		collectRange(clip, previous, 1.0f, false, fired);
		collectRange(clip, 0.0f, current, true, fired);
		return fired;
	}
	collectRange(clip, previous, current, false, fired);
	return fired;
}

std::size_t selectMeshLod(const MeshMetadata& metadata, float viewDistance) noexcept
{
	if (metadata.lods.empty())
		return 0;
	for (std::size_t index = 0; index < metadata.lods.size(); ++index)
		if (viewDistance <= metadata.lods[index].maxDistance)
			return index;
	return metadata.lods.size() - 1u;
}

const MeshTag* findMeshTag(const MeshMetadata& metadata, std::string_view name) noexcept
{
	for (const MeshTag& tag : metadata.tags)
		if (tag.name == name)
			return &tag;
	return nullptr;
}

glm::mat4 meshTagTransform(const MeshTag& tag) noexcept
{
	const glm::vec3 forward = glm::length(tag.forward) > 1e-6f ? glm::normalize(tag.forward)
		: glm::vec3(0.0f, 0.0f, 1.0f);
	glm::vec3 up = tag.up;
	up = up - forward * glm::dot(up, forward);
	if (glm::length(up) <= 1e-6f)
		up = std::abs(forward.y) < 0.999f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
	up = up - forward * glm::dot(up, forward);
	up = glm::normalize(up);
	const glm::vec3 right = glm::cross(up, forward);
	glm::mat4 matrix(1.0f);
	matrix[0] = glm::fvec4(right, 0.0f);
	matrix[1] = glm::fvec4(up, 0.0f);
	matrix[2] = glm::fvec4(forward, 0.0f);
	matrix[3] = glm::fvec4(tag.position, 1.0f);
	return matrix;
}

} // namespace Asset
} // namespace Lotte
