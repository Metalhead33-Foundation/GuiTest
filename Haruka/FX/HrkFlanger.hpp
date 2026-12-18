#ifndef HRKFLANGER_HPP
#define HRKFLANGER_HPP
/**
 * @file HrkFlanger.hpp
 * @brief OpenAL EFX-style flanger effect built on `ModulatedDelay`.
 *
 * Flanger uses a shorter modulated delay and stronger feedback than Chorus.
 * Parameter names, ranges and defaults follow the Effects Extension Flanger
 * effect: waveform, LFO phase, rate, depth, feedback and delay. The wet signal
 * is written to the destination; @ref Hrk::EffectSlot owns dry/wet mixing.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <Haruka/FX/HrkModulatedDelay.hpp>
#include <cstdint>
#include <memory_resource>

namespace Hrk {
namespace FX {

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(Flanger)

/** @brief Short feedback-modulated delay effect with per-channel state. */
class MH_HARUKA_API Flanger : public Effect {
private:
	ChannelCount channelCount;
	SampleRate sampleRate;
	ModulatedDelay delayLine;
	LfoWaveform waveform = LfoWaveform::Triangle;
	float phaseDegrees = 0.0f;
	float rateHz = 0.27f;
	float depth = 1.0f;
	float feedback = -0.5f;
	float delaySeconds = 0.002f;
public:
	/**
	 * @brief Creates a flanger effect for a channel count and sample rate.
	 * @param channels Number of channel planes.
	 * @param sampleRate Stream sample rate in Hz.
	 * @param memRes Memory resource for the delay line.
	 */
	Flanger(ChannelCount channels, SampleRate sampleRate,
		std::pmr::memory_resource* memRes = std::pmr::get_default_resource());

	/** @brief Writes the delayed, modulated wet signal for every channel plane. */
	void process(const ModificationStream& stream) override;
	/** @brief Flanger state is per channel, so the effect asks for channel-planar input. */
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::SEPARATE_CHANNELS; }

	/** @brief Returns the channel count this effect was built for. */
	[[nodiscard]] ChannelCount getChannelCount() const { return channelCount; }
	/** @brief Returns the sample rate this effect was built for. */
	[[nodiscard]] SampleRate getSampleRate() const { return sampleRate; }
	/** @brief Returns the LFO waveform. */
	[[nodiscard]] LfoWaveform getWaveform() const { return waveform; }
	/** @brief Returns the right-channel LFO phase offset in degrees. */
	[[nodiscard]] float getPhaseDegrees() const { return phaseDegrees; }
	/** @brief Returns the LFO rate in Hz. */
	[[nodiscard]] float getRateHz() const { return rateHz; }
	/** @brief Returns the modulation depth in `[0, 1]`. */
	[[nodiscard]] float getDepth() const { return depth; }
	/** @brief Returns the feedback amount in `[-1, 1]`. */
	[[nodiscard]] float getFeedback() const { return feedback; }
	/** @brief Returns the centre delay in seconds. */
	[[nodiscard]] float getDelaySeconds() const { return delaySeconds; }

	/** @brief Sets the LFO waveform. */
	void setWaveform(LfoWaveform newWaveform) noexcept { waveform = newWaveform; }
	/** @brief Sets the right-channel LFO phase offset in degrees, clamped to `[-180,180]`. */
	void setPhaseDegrees(float degrees) noexcept;
	/** @brief Sets the LFO rate in Hz, clamped to `[0,10]`. */
	void setRateHz(float rate) noexcept;
	/** @brief Sets the modulation depth in `[0,1]`. */
	void setDepth(float amount) noexcept;
	/** @brief Sets the feedback amount in `[-1,1]`. */
	void setFeedback(float amount) noexcept;
	/** @brief Sets the centre delay in seconds, clamped to `[0,0.004]`. */
	void setDelaySeconds(float seconds) noexcept;

	/** @brief Clears the delay line, write cursors and LFO phase. */
	void reset() noexcept;
};

} // namespace FX
} // namespace Hrk
#endif // HRKFLANGER_HPP
