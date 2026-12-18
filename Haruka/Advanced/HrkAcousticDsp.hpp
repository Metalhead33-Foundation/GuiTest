#ifndef HRKACOUSTICDSP_HPP
#define HRKACOUSTICDSP_HPP
/**
 * @file HrkAcousticDsp.hpp
 * @brief Host-supplied geometric acoustics / ray-traced occlusion seam.
 *
 * `GeometricAcoustics` is the extension point for ray-traced occlusion, obstruction and
 * reflection queries. An implementation answers one `AcousticQuery` with an
 * `AcousticResponse`; the response's direct gain/filter cutoffs can be applied with the
 * existing `FX::BiquadFilter`, `reverbSend` with `FX::Reverb` and the optional
 * `reflectionImpulseResponse` with `FX::Convolver`. `AudioScene::setAcousticSolver()`
 * installs the solver and `AudioScene::acousticOf()` queries it for a voice.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/Advanced/HrAudioScene.hpp>
#include <Haruka/FX/HrkImpulseResponse.hpp>
#include <array>
#include <cstdint>

namespace Hrk {

/** @brief Listener/source snapshot passed to a @ref GeometricAcoustics solver. */
struct AcousticQuery {
	ListenerPose listener;       ///< Listener pose and velocity.
	AudioActorId actor = 0;      ///< Actor identity of the source.
	std::uint32_t sound = 0;     ///< Sound identity of the source.
	glm::vec3 position { 0.0f }; ///< World-space source position.
	glm::vec3 velocity { 0.0f }; ///< World-space source velocity.
	glm::vec3 direction { 0.0f, 0.0f, -1.0f }; ///< Source orientation.
	float gain = 1.0f;           ///< Parametric gain of the source before acoustics.
	float distance = 0.0f;       ///< Listener-to-source distance in world units.
	bool sourceRelative = false; ///< Source position was relative to the listener.
	float coneOuterGainHF = 1.0f; ///< Source HF cone gain outside the cone.
	bool directFilterGainHFAuto = true; ///< Cone HF auto-filtering flag.
	bool auxiliarySendFilterGainAuto = true; ///< Reflected-send distance auto flag.
	bool auxiliarySendFilterGainHFAuto = true; ///< Reflected-send HF auto flag.
	float airAbsorptionFactor = 0.0f; ///< EFX air-absorption multiplier.
	float roomRolloffFactor = 0.0f;   ///< Additional reflected-path rolloff.
	float metresPerUnit = 1.0f;       ///< Scene metres per world unit.
};

/** @brief One reflection/material path entry for multi-band or ray-resolved solvers. */
struct AcousticPath {
	float delaySeconds = 0.0f; ///< Path delay relative to the direct sound.
	float gain = 1.0f;         ///< Linear path gain.
	float lowpassHz = 0.0f;    ///< Optional per-path low-pass cutoff; 0 disables it.
	float highpassHz = 0.0f;   ///< Optional per-path high-pass cutoff; 0 disables it.
};

/** @brief Maximum number of fixed @ref AcousticPath entries in one response. */
inline constexpr std::size_t maxAcousticPaths = 8;

/** @brief Result of one geometric-acoustics query. */
struct AcousticResponse {
	float directGain = 1.0f;          ///< Linear gain of the direct path; 1 means unoccluded.
	float directGainHF = 1.0f;        ///< High-frequency factor for the direct path.
	float directLowpassHz = 0.0f;     ///< Direct-path low-pass cutoff in Hz; 0 disables it.
	float directHighpassHz = 0.0f;    ///< Direct-path high-pass cutoff in Hz; 0 disables it.
	float reverbSend = 0.0f;          ///< Linear send into an algorithmic reverb; 0 is none.
	float reflectionGain = 1.0f;      ///< Additional gain for the reflected/convolution path.
	scImpulseResponse reflectionImpulseResponse; ///< Optional traced reflection IR for convolution.
	std::uint8_t pathCount = 0;       ///< Number of populated @ref paths entries, capped at maxAcousticPaths.
	std::array<AcousticPath, maxAcousticPaths> paths {}; ///< Optional ray/material path list.
};

/**
 * @brief Builds a query snapshot for one scene voice.
 * @param scene Scene to query.
 * @param serial Voice serial returned by @ref AudioScene::playActorVoice.
 * @return Query populated from the listener and voice; unknown serials produce zero gain.
 */
[[nodiscard]] MH_HARUKA_API AcousticQuery makeAcousticQuery(const AudioScene& scene,
	std::uint64_t serial);

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(GeometricAcoustics)

/** @brief Abstract host-supplied geometric acoustics / occlusion solver seam. */
class MH_HARUKA_API GeometricAcoustics {
public:
	/** @brief Releases the solver through the base interface. */
	virtual ~GeometricAcoustics() = default;

	/**
	 * @brief Evaluates occlusion, filtering and reflections for one source.
	 * @param query Listener and source snapshot.
	 * @return The direct-path, filter and reflection response for this query.
	 *
	 * Implementations are called on the audio/control thread and must not throw or block;
	 * cache ray results and return them through @ref AcousticResponse.
	 */
	virtual AcousticResponse evaluate(const AcousticQuery& query) = 0;
};

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(NullGeometricAcoustics)

/** @brief Default solver seam implementation: full direct path, no filters or reflections. */
class MH_HARUKA_API NullGeometricAcoustics final : public GeometricAcoustics {
public:
	/** @brief Returns the unoccluded default response. */
	AcousticResponse evaluate(const AcousticQuery& query) override
	{
		(void)query;
		return AcousticResponse {};
	}
};

} // namespace Hrk
#endif // HRKACOUSTICDSP_HPP