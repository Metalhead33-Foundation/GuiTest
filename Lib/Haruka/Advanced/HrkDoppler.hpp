#ifndef HRKDOPPLER_HPP
#define HRKDOPPLER_HPP
/**
 * @file HrkDoppler.hpp
 * @brief Doppler pitch-shift calculation for Haruka's advanced spatial layer.
 *
 * The formula follows the OpenAL programmer's guide: project source and listener
 * velocities onto the source-to-listener vector, clamp them below the propagation speed,
 * and compute `(c - DF * vls) / (c - DF * vss)`. The result is a pitch ratio the caller
 * multiplies by the source's base pitch. Effects of a moving medium are deliberately not
 * modelled.
 */
#include <Haruka/Advanced/HrAudioScene.hpp>

namespace Hrk {

/** @brief Medium and global scaling used by the Doppler calculation. */
struct DopplerConfig {
	float speedOfSound = 343.3f; ///< Propagation speed in world units per second.
	float dopplerFactor = 1.0f;  ///< Global exaggeration multiplier; 0 disables Doppler.
};

/** @brief Detailed result of a Doppler calculation. */
struct DopplerResult {
	float pitch = 1.0f;       ///< Effective frequency ratio.
	float listenerSpeed = 0.0f; ///< Listener velocity projected onto the source-to-listener axis.
	float sourceSpeed = 0.0f; ///< Source velocity projected onto the source-to-listener axis.
	float distance = 0.0f;    ///< Source-to-listener distance.
};

/**
 * @brief Computes the Doppler frequency ratio for a source/listener pair.
 * @param sourcePosition World-space source position.
 * @param sourceVelocity World-space source velocity in units per second.
 * @param listenerPosition World-space listener position.
 * @param listenerVelocity World-space listener velocity in units per second.
 * @param config Propagation speed and global Doppler factor.
 * @return The pitch ratio and projected speeds; degenerate inputs return pitch 1.
 */
[[nodiscard]] MH_HARUKA_API DopplerResult computeDopplerShift(const glm::vec3& sourcePosition,
	const glm::vec3& sourceVelocity, const glm::vec3& listenerPosition,
	const glm::vec3& listenerVelocity, const DopplerConfig& config = {}) noexcept;

/**
 * @brief Convenience wrapper returning only the Doppler pitch ratio.
 * @param sourcePosition World-space source position.
 * @param sourceVelocity World-space source velocity in units per second.
 * @param listenerPosition World-space listener position.
 * @param listenerVelocity World-space listener velocity in units per second.
 * @param config Propagation speed and global Doppler factor.
 * @return The pitch ratio; degenerate inputs return 1.
 */
[[nodiscard]] MH_HARUKA_API float dopplerPitch(const glm::vec3& sourcePosition,
	const glm::vec3& sourceVelocity, const glm::vec3& listenerPosition,
	const glm::vec3& listenerVelocity, const DopplerConfig& config = {}) noexcept;

} // namespace Hrk
#endif // HRKDOPPLER_HPP