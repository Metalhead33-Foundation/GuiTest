#ifndef HRAUDIOSCENE_HPP
#define HRAUDIOSCENE_HPP
/**
 * @file HrAudioScene.hpp
 * @brief Listener, source and actor-bound voice model for Haruka's advanced spatial layer.
 *
 * The scene owns a listener pose and a bounded voice list keyed by actor id. A voice has a
 * world-space position and velocity, OpenAL-style distance/cone parameters and a Doppler
 * factor; `gainOf`/`panOf`/`coneGainOf`/`pitchOf` turn the listener and source state into
 * mixing parameters. `AudioScene` is deliberately renderer-agnostic: it computes gains,
 * pans and pitch factors, while the caller applies them to `Playable` nodes or a voice sink.
 *
 * Positions use `glm::vec3`, the tree's shared vector type (see `docs/REUSE.md`). The legacy
 * `VoiceParameters::radius` model remains the default so existing callers keep the linear
 * `1 - distance/radius` fade; set `distanceModel` to one of the OpenAL models for
 * reference-distance/rolloff curves.
 */
#include <Haruka/HarukaLib.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Hrk {

class GeometricAcoustics;
struct AcousticResponse;

/** @brief Actor identity a voice can follow. */
using AudioActorId = std::uint64_t;

/** @brief Distance attenuation curve used by a voice. */
enum class DistanceModel : std::uint8_t {
	None,                ///< No distance attenuation.
	Inverse,             ///< OpenAL inverse-distance curve.
	InverseClamped,      ///< Inverse curve clamped to `[referenceDistance, maxDistance]`.
	Linear,              ///< Linear fade over `[referenceDistance, maxDistance]`.
	LinearClamped,       ///< Linear fade with distance clamped to its range.
	Exponent,            ///< Exponential rolloff `(distance/reference)^(-rolloff)`.
	ExponentClamped,     ///< Exponential rolloff with distance clamped to its range.
	LegacyLinearRadius   ///< Haruka's original `clamp(1 - distance/radius, 0, 1)` curve.
};

/** @brief Listener pose: position, forward/up axes, and linear velocity. */
struct ListenerPose {
	glm::vec3 position { 0.0f };                  ///< Listener position in world units.
	glm::vec3 forward { 0.0f, 0.0f, -1.0f };      ///< Listener forward axis for panning.
	glm::vec3 up { 0.0f, 1.0f, 0.0f };            ///< Listener up axis for panning.
	glm::vec3 velocity { 0.0f };                  ///< Listener velocity in world units per second.
	float gain = 1.0f;                            ///< Listener master gain (AL_GAIN equivalent).
};

/** @brief Per-voice playback and spatial parameters. */
struct VoiceParameters {
	/** @brief Linear gain before spatial attenuation. */
	float gain = 1.0f;
	/** @brief Distance at which the legacy linear fade reaches silence. */
	float radius = 10.0f;
	/** @brief Base playback pitch multiplier before Doppler is applied. */
	float pitch = 1.0f;
	/** @brief Higher-priority voices survive voice stealing. */
	float priority = 0.0f;
	/** @brief Whether the voice loops. */
	bool loop = false;
	/** @brief Source orientation used by the cone directivity model. */
	glm::vec3 direction { 0.0f, 0.0f, -1.0f };
	/** @brief Full-gain cone angle in degrees; 360 disables cone attenuation. */
	float coneInnerAngle = 360.0f;
	/** @brief Outer cone angle in degrees; beyond it `coneOuterGain` applies. */
	float coneOuterAngle = 360.0f;
	/** @brief Gain outside the outer cone, in `[0, 1]`. */
	float coneOuterGain = 0.0f;
	/** @brief Reference distance for the OpenAL-style distance models. */
	float referenceDistance = 1.0f;
	/** @brief Clamp distance for the clamped distance models. */
	float maxDistance = 1000.0f;
	/** @brief Rolloff rate for the OpenAL-style distance models. */
	float rolloffFactor = 1.0f;
	/** @brief Minimum gain clamp for the OpenAL-style distance models. */
	float minGain = 0.0f;
	/** @brief Maximum gain clamp for the OpenAL-style distance models. */
	float maxGain = 1.0f;
	/** @brief Per-source Doppler multiplier; 0 disables Doppler for this voice. */
	float dopplerFactor = 1.0f;
	/** @brief Distance attenuation curve. */
	DistanceModel distanceModel = DistanceModel::LegacyLinearRadius;
	/** @brief Interpret position as an OpenAL source-relative offset (default false). */
	bool sourceRelative = false;
	/** @brief High-frequency cone gain outside the outer cone, in `[0, 1]`. */
	float coneOuterGainHF = 1.0f;
	/** @brief Whether cone HF directivity automatically filters the direct path. */
	bool directFilterGainHFAuto = true;
	/** @brief Whether reflected/reverb sends attenuate with distance/directivity. */
	bool auxiliarySendFilterGainAuto = true;
	/** @brief Whether reflected/reverb sends attenuate HF with source directivity. */
	bool auxiliarySendFilterGainHFAuto = true;
	/** @brief Multiplier on the EFX 0.994/m air-absorption coefficient. */
	float airAbsorptionFactor = 0.0f;
	/** @brief Additional reflected-path rolloff factor, in `[0, 10]`. */
	float roomRolloffFactor = 0.0f;
};

/**
 * @brief Computes the distance attenuation of a source.
 * @param distance Listener-to-source distance in world units.
 * @param params Voice parameters selecting the curve and its breakpoints.
 * @return The attenuation factor; degenerate parameters return 0 or 1 as documented by the
 *         selected model.
 */
[[nodiscard]] MH_HARUKA_API float distanceGain(float distance, const VoiceParameters& params) noexcept;

/** @brief One active voice bound to an actor. */
struct ActorVoice {
	AudioActorId actor = 0;     ///< Actor id it follows.
	std::uint32_t sound = 0;    ///< Sound identity.
	glm::vec3 position { 0.0f }; ///< World-space position.
	glm::vec3 velocity { 0.0f }; ///< World-space velocity in units per second.
	VoiceParameters parameters; ///< Playback and spatial parameters.
	std::uint64_t serial = 0;   ///< Creation serial (higher = newer).
};


/**
 * @brief Listener pose plus bounded actor-bound voices with spatial gain, pan, cone and pitch helpers.
 *
 * The scene is a plain data model and is not thread-safe on its own; mutate it under the
 * device lock or on the same thread that pulls the audio graph.
 */
class MH_HARUKA_API AudioScene {
public:
	/// @brief Creates a scene admitting at most @p maxVoices voices.
	explicit AudioScene(std::size_t maxVoices = 32) noexcept : maxVoices_(maxVoices) {}
	/// @brief Replaces the listener pose.
	void setListener(const ListenerPose& pose) noexcept { listener_ = pose; }
	/// @brief Current listener pose.
	[[nodiscard]] const ListenerPose& listener() const noexcept { return listener_; }
	/**
	 * @brief Starts a voice for @p actor with zero velocity.
	 * @param actor Actor identity; zero is ignored.
	 * @param sound Sound identity; zero is ignored.
	 * @param position World-space source position.
	 * @param params Playback and spatial parameters.
	 * @return Its serial, or 0 when @p actor or @p sound is zero, or @ref maxVoices is zero.
	 */
	[[nodiscard]] std::uint64_t playActorVoice(AudioActorId actor, std::uint32_t sound,
		const glm::vec3& position, const VoiceParameters& params = {});
	/**
	 * @brief Starts a voice for @p actor with an initial velocity.
	 * @param actor Actor identity; zero is ignored.
	 * @param sound Sound identity; zero is ignored.
	 * @param position World-space source position.
	 * @param velocity Initial world-space velocity in units per second.
	 * @param params Playback and spatial parameters.
	 * @return Its serial, or 0 when @p actor or @p sound is zero, or @ref maxVoices is zero.
	 *
	 * When the voice list is full the lowest-priority (then oldest) voice is stolen; the
	 * new voice's serial is always newer.
	 */
	[[nodiscard]] std::uint64_t playActorVoice(AudioActorId actor, std::uint32_t sound,
		const glm::vec3& position, const glm::vec3& velocity, const VoiceParameters& params = {});
	/// @brief Moves every voice of @p actor; false when it has none.
	bool moveActor(AudioActorId actor, const glm::vec3& position) noexcept;
	/**
	 * @brief Moves and sets the velocity of every voice of @p actor.
	 * @param actor Actor identity.
	 * @param position New world-space position.
	 * @param velocity New world-space velocity.
	 * @return True when at least one voice was updated.
	 */
	bool moveActor(AudioActorId actor, const glm::vec3& position, const glm::vec3& velocity) noexcept;
	/// @brief Sets the velocity of every voice of @p actor; false when it has none.
	bool setActorVelocity(AudioActorId actor, const glm::vec3& velocity) noexcept;
	/// @brief Stops every voice of @p actor; returns how many were removed.
	std::size_t stopActor(AudioActorId actor) noexcept;
	/// @brief Removes a destroyed actor's voices (same as @ref stopActor).
	std::size_t noteActorDestroyed(AudioActorId actor) noexcept { return stopActor(actor); }
	/**
	 * @brief Advances positions by their velocities for @p deltaSeconds.
	 * @param deltaSeconds Positive elapsed time in seconds; non-positive values are ignored.
	 *
	 * The listener position is integrated as well when its velocity is non-zero.
	 */
	void advance(float deltaSeconds) noexcept;

	/**
	 * @brief Spatial gain of a voice.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return `gain * distanceGain * coneGain` (clamped by `minGain`/`maxGain` for OpenAL
	 *         models), or 0 when the serial is unknown.
	 */
	[[nodiscard]] float gainOf(std::uint64_t serial) const noexcept;
	/**
	 * @brief Lateral pan in `[-1, 1]` relative to the listener's right axis.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return Pan value, or 0 when centred or unknown.
	 */
	[[nodiscard]] float panOf(std::uint64_t serial) const noexcept;
	/**
	 * @brief Cone directivity gain of a voice.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return Gain in `[0, 1]`, or 0 when the serial is unknown.
	 */
	[[nodiscard]] float coneGainOf(std::uint64_t serial) const noexcept;
	/**
	 * @brief Listener-to-voice distance.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return Distance in world units, or 0 when the serial is unknown.
	 */
	[[nodiscard]] float distanceOf(std::uint64_t serial) const noexcept;
	/**
	 * @brief Doppler pitch ratio of a voice, relative to the current listener velocity.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return Frequency ratio (1 when stationary), or 1 when the serial is unknown.
	 */
	[[nodiscard]] float dopplerPitchOf(std::uint64_t serial) const noexcept;
	/**
	 * @brief Combined playback pitch of a voice: `parameters.pitch * dopplerPitchOf(serial)`.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return Effective pitch multiplier, or 1 when the serial is unknown.
	 */
	[[nodiscard]] float pitchOf(std::uint64_t serial) const noexcept;
	/// @brief Sets the speed of sound used by Doppler calculations; non-positive values are ignored.
	void setSpeedOfSound(float metresPerSecond) noexcept;
	/// @brief Speed of sound in metres per second.
	[[nodiscard]] float speedOfSound() const noexcept { return speedOfSound_; }
	/// @brief Sets the global Doppler multiplier; negative values are clamped to 0.
	void setDopplerFactor(float factor) noexcept;
	/// @brief Global Doppler multiplier.
	[[nodiscard]] float dopplerFactor() const noexcept { return dopplerFactor_; }
	/**
	 * @brief Sets how many metres one world distance unit represents.
	 * @param metresPerUnit Positive scale used for air-absorption calculations.
	 */
	void setMetresPerUnit(float metresPerUnit) noexcept;
	/// @brief World metres per scene distance unit; defaults to 1.
	[[nodiscard]] float metresPerUnit() const noexcept { return metresPerUnit_; }
	/**
	 * @brief Returns the world-space source position after source-relative conversion.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return Effective world position, or `{0,0,0}` for an unknown serial.
	 */
	[[nodiscard]] glm::vec3 sourcePositionOf(std::uint64_t serial) const noexcept;
	/**
	 * @brief High-frequency cone directivity gain of a voice.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return `coneOuterGainHF` outside the cone, interpolated to 1 inside; 1 when
	 *         direct HF auto-filtering is disabled; 0 for an unknown serial.
	 */
	[[nodiscard]] float coneGainHFOf(std::uint64_t serial) const noexcept;
	/**
	 * @brief Air-absorption high-frequency gain for a voice.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return `0.994^(distanceMetres * airAbsorptionFactor)`, or 1 when the factor is 0.
	 */
	[[nodiscard]] float airAbsorptionGainHFOf(std::uint64_t serial) const noexcept;
	/**
	 * @brief Additional reflected-path distance rolloff gain for a voice.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return Inverse-distance reflected gain, or 1 when `roomRolloffFactor` is 0.
	 */
	[[nodiscard]] float roomRolloffGainOf(std::uint64_t serial) const noexcept;
	/// @brief Active voices in creation order (newest last).
	[[nodiscard]] const std::vector<ActorVoice>& voices() const noexcept { return voices_; }
	/// @brief Number of active voices.
	[[nodiscard]] std::size_t voiceCount() const noexcept { return voices_.size(); }
	/// @brief Changes the voice cap, stealing excess lowest-priority voices if needed.
	void setMaxVoices(std::size_t maxVoices) noexcept;
	/// @brief The voice cap.
	[[nodiscard]] std::size_t maxVoices() const noexcept { return maxVoices_; }
	/// @brief Installs a non-owning acoustic solver; null disables acoustic queries.
	void setAcousticSolver(GeometricAcoustics* solver) noexcept { acousticSolver_ = solver; }
	/// @brief Returns the installed acoustic solver, or null.
	[[nodiscard]] GeometricAcoustics* acousticSolver() const noexcept { return acousticSolver_; }
	/**
	 * @brief Queries the installed acoustic solver for one voice.
	 * @param serial Serial returned by @ref playActorVoice.
	 * @return The solver's response; the default response when no solver is installed or
	 *         the serial is unknown.
	 */
	[[nodiscard]] AcousticResponse acousticOf(std::uint64_t serial) const;

private:
	[[nodiscard]] const ActorVoice* findVoice(std::uint64_t serial) const noexcept;
	void stealOne();
	ListenerPose listener_;
	std::size_t maxVoices_ = 32;
	std::uint64_t nextSerial_ = 1;
	std::vector<ActorVoice> voices_;
	GeometricAcoustics* acousticSolver_ = nullptr;
	float speedOfSound_ = 343.3f;
	float dopplerFactor_ = 1.0f;
	float metresPerUnit_ = 1.0f;
};

} // namespace Hrk
#endif // HRAUDIOSCENE_HPP
