#include <Haruka/Advanced/HrkDoppler.hpp>
#include <algorithm>
#include <cmath>

namespace Hrk {

DopplerResult computeDopplerShift(const glm::vec3& sourcePosition,
	const glm::vec3& sourceVelocity, const glm::vec3& listenerPosition,
	const glm::vec3& listenerVelocity, const DopplerConfig& config) noexcept
{
	DopplerResult result;
	const glm::vec3 toListener = listenerPosition - sourcePosition;
	result.distance = glm::length(toListener);
	const float soundSpeed = config.speedOfSound;
	const float dopplerFactor = config.dopplerFactor;
	if (result.distance <= 1e-6f || !(soundSpeed > 0.0f) || !std::isfinite(soundSpeed)
		|| !(dopplerFactor > 0.0f) || !std::isfinite(dopplerFactor)) {
		result.pitch = 1.0f;
		return result;
	}
	const float listenerProjected = glm::dot(toListener, listenerVelocity) / result.distance;
	const float sourceProjected = glm::dot(toListener, sourceVelocity) / result.distance;
	const float maximumSpeed = soundSpeed / dopplerFactor;
	result.listenerSpeed = std::min(listenerProjected, maximumSpeed);
	result.sourceSpeed = std::min(sourceProjected, maximumSpeed);
	const float numerator = soundSpeed - dopplerFactor * result.listenerSpeed;
	const float denominator = soundSpeed - dopplerFactor * result.sourceSpeed;
	if (!(denominator > 1e-6f) || !std::isfinite(numerator) || !std::isfinite(denominator)) {
		result.pitch = 1.0f;
		return result;
	}
	result.pitch = numerator / denominator;
	if (!std::isfinite(result.pitch) || result.pitch <= 0.0f) result.pitch = 1.0f;
	return result;
}

float dopplerPitch(const glm::vec3& sourcePosition, const glm::vec3& sourceVelocity,
	const glm::vec3& listenerPosition, const glm::vec3& listenerVelocity,
	const DopplerConfig& config) noexcept
{
	return computeDopplerShift(sourcePosition, sourceVelocity, listenerPosition, listenerVelocity,
		config).pitch;
}

} // namespace Hrk
