#ifndef HRKREVERB_HPP
#define HRKREVERB_HPP
/**
 * @file HrkReverb.hpp
 * @brief Algorithmic reverb effect and convolution-reverb impulse presets for Haruka.
 *
 * `Reverb` is a Schroeder/Freeverb-style feedback network: parallel damped comb filters
 * feed a series of allpass diffusers, with a pre-delay line in front. It is the real-time
 * node for the feedback behaviour that a finite impulse response cannot express.
 * `createReverbImpulseResponse()` synthesizes a decaying-noise IR for the convolution path
 * (`FX::Convolver`), so the same preset vocabulary can be used both algorithmically and as
 * a convolution effect.
 *
 * Parameter names follow the OpenAL Effects Extension reverb/echo vocabulary where they
 * overlap; the DSP is Haruka's own.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <Haruka/FX/HrkImpulseResponse.hpp>
#include <Haruka/Core/HrkAudioPacket.hpp>
#include <cstdint>
#include <memory_resource>
#include <vector>

namespace Hrk {
namespace FX {

/** @brief Named acoustic presets shared by the algorithmic and convolution reverbs. */
enum class ReverbPreset : std::uint8_t {
	SmallRoom, ///< Short, dry room.
	Room,      ///< Default medium room.
	Hall,      ///< Larger, longer hall.
	Cathedral, ///< Very long, spacious tail.
	Plate,     ///< Dense, bright plate.
	Spring     ///< Short, coloured spring.
};

/** @brief Parameters shared by the algorithmic reverb and the IR generator. */
struct ReverbParameters {
	float preDelaySeconds = 0.01f;  ///< Delay before the reverb tail starts.
	float decaySeconds = 1.5f;      ///< T60 decay time in seconds.
	float damping = 0.5f;           ///< High-frequency damping in `[0, 0.99]`.
	float roomSize = 0.5f;          ///< Room size in `[0, 1]`; scales delay lengths.
	float diffusion = 0.8f;         ///< Echo density in `[0, 1]`.
	float gain = 1.0f;              ///< Wet output gain.
	float earlyReflectionGain = 0.25f; ///< Early reflection level used by both paths.
	float density = 1.0f;           ///< Late-reverb modal density in `[0, 1]`.
	float lateReverbGain = 1.0f;    ///< Late-reverb level relative to @ref gain.
	float reflectionsDelaySeconds = 0.0f; ///< Early-reflection delay relative to direct.
	float lateReverbDelaySeconds = 0.0f; ///< Late-reverb delay relative to first reflection.
	float decayHfRatio = 1.0f;      ///< High-frequency T60 relative to @ref decaySeconds.
	float decayLfRatio = 1.0f;      ///< Low-frequency T60 relative to @ref decaySeconds.
	float hfReferenceHz = 5000.0f;  ///< High-frequency reference/decay split in Hz.
	float lfReferenceHz = 250.0f;   ///< Low-frequency reference/decay split in Hz.
	float modulationDepth = 0.0f;   ///< Late-reverb delay modulation depth in `[0, 1]`.
	float modulationTimeSeconds = 0.25f; ///< Modulation period in seconds.
	float echoDepth = 0.0f;         ///< Cyclic late-reverb echo depth in `[0, 1]`.
	float echoTimeSeconds = 0.25f;  ///< Cyclic late-reverb echo period in seconds.
};

/**
 * @brief Returns the preset parameter set for a named reverb.
 * @param preset Preset to look up.
 * @return Parameters for @p preset.
 */
[[nodiscard]] MH_HARUKA_API ReverbParameters reverbPresetParameters(ReverbPreset preset) noexcept;

/**
 * @brief Synthesizes a decaying-noise reverb impulse response for `FX::Convolver`.
 * @param inputSampleRate Sample rate the response is generated for.
 * @param parameters Reverb shape, decay and tone.
 * @param channels Number of decorrelated channel planes; 0 or invalid input returns null.
 * @param seed Deterministic noise seed; each channel derives its own stream.
 * @return A normalized impulse response, or null for degenerate parameters.
 */
[[nodiscard]] MH_HARUKA_API sImpulseResponse createReverbImpulseResponse(SampleRate inputSampleRate,
	const ReverbParameters& parameters, ChannelCount channels = ChannelCount(1),
	std::uint32_t seed = 0x5EED1234u);

/**
 * @brief Synthesizes a reverb impulse response for a named preset.
 * @param inputSampleRate Sample rate the response is generated for.
 * @param preset Preset to synthesize.
 * @param channels Number of decorrelated channel planes; 0 or invalid input returns null.
 * @param seed Deterministic noise seed.
 * @return A normalized impulse response, or null for degenerate parameters.
 */
[[nodiscard]] MH_HARUKA_API sImpulseResponse createReverbImpulseResponse(SampleRate inputSampleRate,
	ReverbPreset preset, ChannelCount channels = ChannelCount(1),
	std::uint32_t seed = 0x5EED1234u);

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(Reverb)

/** @brief Real-time damped comb/allpass feedback reverb effect. */
class MH_HARUKA_API Reverb : public Effect {
private:
	/** @brief Per-comb circular delay and one-pole damping state. */
	struct CombFilter {
		std::pmr::vector<float> buffer; ///< Circular delay storage.
		std::size_t write = 0;          ///< Next write position.
		std::size_t length = 1;         ///< Active delay length.
		float filterState = 0.0f;       ///< Damping low-pass state.
		float feedback = 0.0f;          ///< Mid-band feedback derived from decay time.
		float feedbackLow = 0.0f;       ///< Low-band feedback derived from LF ratio.
		float feedbackHigh = 0.0f;      ///< High-band feedback derived from HF ratio.
		float lowBandState = 0.0f;      ///< Low-band splitter state.
		float highBandState = 0.0f;     ///< High-band splitter state.
	};
	/** @brief Per-allpass circular delay. */
	struct AllpassFilter {
		std::pmr::vector<float> buffer; ///< Circular delay storage.
		std::size_t write = 0;          ///< Next write position.
		std::size_t length = 1;         ///< Active delay length.
		float feedback = 0.0f;          ///< Diffusion coefficient.
	};
	/** @brief Per-channel reverb state. */
	struct ChannelState {
		std::pmr::vector<CombFilter> combs;       ///< Parallel damped combs.
		std::pmr::vector<AllpassFilter> allpasses; ///< Series allpass diffusers.
		std::pmr::vector<float> preDelay;         ///< Pre-delay / early-tap history line.
		std::size_t preWrite = 0;                 ///< Pre-delay write cursor.
		std::pmr::vector<float> echoLine;         ///< Cyclic echo delay line.
		std::size_t echoWrite = 0;                ///< Cyclic echo write cursor.
		double modulationPhase = 0.0;             ///< Modulation LFO phase in turns.
	};
	ChannelCount channelCount;
	SampleRate sampleRate;
	ReverbParameters parameters;
	std::pmr::vector<ChannelState> channels;
	std::size_t preDelayFrames = 0;
	std::size_t reflectionsDelayFrames = 0;
	std::size_t lateDelayFrames = 0;
	std::size_t echoDelayFrames = 0;
	std::size_t maxEchoFrames = 0;
	float lowSplitAlpha = 0.0f;
	float highSplitAlpha = 0.0f;
	float effectiveDamping = 0.5f;
	void refreshDerived() noexcept;
public:
	/**
	 * @brief Creates a reverb effect for a fixed channel count and sample rate.
	 * @param channels Channel count of streams this effect will process.
	 * @param sampleRate Sample rate in Hz.
	 * @param preset Initial preset.
	 * @param memRes Memory resource for all delay lines and state.
	 */
	explicit Reverb(ChannelCount channels, SampleRate sampleRate,
		ReverbPreset preset = ReverbPreset::Room,
		std::pmr::memory_resource* memRes = std::pmr::get_default_resource());

	/** @brief Runs the damped comb/allpass network and writes the wet signal. */
	void process(const ModificationStream& stream) override;
	/** @brief Comb/allpass state is per channel, so the effect asks for channel-planar input. */
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::SEPARATE_CHANNELS; }

	/** @brief Returns the channel count this effect was built for. */
	ChannelCount getChannelCount() const { return channelCount; }
	/** @brief Returns the sample rate this effect was built for. */
	SampleRate getSampleRate() const { return sampleRate; }
	/** @brief Returns the active parameters. */
	[[nodiscard]] const ReverbParameters& getParameters() const noexcept { return parameters; }
	/** @brief Replaces the parameters and recalculates derived coefficients. */
	void setParameters(const ReverbParameters& newParameters) noexcept;
	/** @brief Applies a named preset. */
	void applyPreset(ReverbPreset preset) noexcept;
	/** @brief Clears every delay line, filter and pre-delay cursor. */
	void reset() noexcept;
};

} // namespace FX
} // namespace Hrk
#endif // HRKREVERB_HPP

