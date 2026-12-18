#ifndef HRAUDIOSCENE_HPP
#define HRAUDIOSCENE_HPP
/**
 * @file HrAudioScene.hpp
 * @brief Listener/3D boundary and actor-bound voices for Haruka.
 *
 * The scene owns a listener pose and a bounded voice list keyed by actor id; `playActorVoice`
 * creates a voice (stealing the lowest-priority, then oldest voice when full), `moveActor`
 * follows the actor, `stopActor`/`noteActorDestroyed` remove its voices, and `gainOf`/`panOf`
 * give the distance attenuation and lateral pan of a voice relative to the listener.
 */
#include <Haruka/HarukaLib.hpp>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Hrk {

/** @brief Actor identity a voice can follow. */
using AudioActorId = std::uint64_t;

/** @brief Minimal 3-component vector so Haruka needs no math library. */
struct AudioVector {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

/// @brief Dot product.
[[nodiscard]] MH_HARUKA_API float audioDot(const AudioVector& left, const AudioVector& right) noexcept;
/// @brief Cross product.
[[nodiscard]] MH_HARUKA_API AudioVector audioCross(const AudioVector& left,
		const AudioVector& right) noexcept;
/// @brief Euclidean length.
[[nodiscard]] MH_HARUKA_API float audioLength(const AudioVector& value) noexcept;

/** @brief Listener pose: position and the forward/up axes used for panning. */
struct ListenerPose {
	AudioVector position;
	AudioVector forward { 0.0f, 0.0f, -1.0f };
	AudioVector up { 0.0f, 1.0f, 0.0f };
};

/** @brief Per-voice playback parameters. */
struct VoiceParameters {
	float gain = 1.0f;     ///< Linear gain before spatial attenuation.
	float radius = 10.0f;  ///< Distance at which the voice is fully attenuated.
	float pitch = 1.0f;    ///< Playback pitch multiplier.
	float priority = 0.0f; ///< Higher priority voices survive stealing.
	bool loop = false;     ///< Whether the voice loops.
};

/** @brief One active voice bound to an actor. */
struct ActorVoice {
	AudioActorId actor = 0;   ///< Actor id it follows.
	std::uint32_t sound = 0;  ///< Sound identity.
	AudioVector position;     ///< World-space position.
	VoiceParameters parameters; ///< Playback parameters.
	std::uint64_t serial = 0; ///< Creation serial (higher = newer).
};

/** @brief Listener pose plus bounded actor-bound voices with spatial gain/pan helpers. */
class MH_HARUKA_API AudioScene {
public:
	/// @brief Creates a scene admitting at most @p maxVoices voices.
	explicit AudioScene(std::size_t maxVoices = 32) noexcept : maxVoices_(maxVoices) {}
	/// @brief Replaces the listener pose.
	void setListener(const ListenerPose& pose) noexcept { listener_ = pose; }
	/// @brief Current listener pose.
	[[nodiscard]] const ListenerPose& listener() const noexcept { return listener_; }
	/**
	 * @brief Starts a voice for @p actor.
	 * @return Its serial, or 0 when @p actor or @p sound is zero, or @ref maxVoices is zero. When
	 *         the voice list is full the lowest-priority (then oldest) voice is stolen; @p params
	 *         is installed on the new voice and its serial is always newer.
	 */
	[[nodiscard]] std::uint64_t playActorVoice(AudioActorId actor, std::uint32_t sound,
const AudioVector& position, const VoiceParameters& params = {});
	/// @brief Moves every voice of @p actor; false when it has none.
	bool moveActor(AudioActorId actor, const AudioVector& position) noexcept;
	/// @brief Stops every voice of @p actor; returns how many were removed.
	std::size_t stopActor(AudioActorId actor) noexcept;
	/// @brief Removes a destroyed actor's voices (same as @ref stopActor).
std::size_t noteActorDestroyed(AudioActorId actor) noexcept { return stopActor(actor); }
/// @brief Spatial gain of a voice: `gain * clamp(1 - distance/radius, 0, 1)`; 0 when unknown.
[[nodiscard]] float gainOf(std::uint64_t serial) const noexcept;
/// @brief Lateral pan in `[-1, 1]` relative to the listener's right axis; 0 when centred/unknown.
	[[nodiscard]] float panOf(std::uint64_t serial) const noexcept;
	/// @brief Active voices in creation order (newest last).
	[[nodiscard]] const std::vector<ActorVoice>& voices() const noexcept { return voices_; }
	/// @brief Number of active voices.
	[[nodiscard]] std::size_t voiceCount() const noexcept { return voices_.size(); }
	/// @brief Changes the voice cap, stealing excess lowest-priority voices if needed.
	void setMaxVoices(std::size_t maxVoices) noexcept;
	/// @brief The voice cap.
	[[nodiscard]] std::size_t maxVoices() const noexcept { return maxVoices_; }

private:
	[[nodiscard]] const ActorVoice* findVoice(std::uint64_t serial) const noexcept;
	void stealOne();
	ListenerPose listener_;
	std::size_t maxVoices_ = 32;
	std::uint64_t nextSerial_ = 1;
	std::vector<ActorVoice> voices_;
};

} // namespace Hrk
#endif // HRAUDIOSCENE_HPP
