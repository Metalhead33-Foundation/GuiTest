#ifndef HRKRINGMODULATOR_HPP
#define HRKRINGMODULATOR_HPP
/**
 * @file HrkRingModulator.hpp
 * @brief Ring modulator effect for Haruka.
 *
 * A bipolar LFO (sine, saw or square) multiplies the input, and an optional
 * high-pass filter removes the low-frequency sideband/DC component. The wet
 * output is written to the destination; @ref Hrk::EffectSlot owns dry/wet.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <Haruka/FX/HrkBiquadFilter.hpp>
#include <Haruka/FX/HrkModulatedDelay.hpp>
#include <memory_resource>

namespace Hrk {
namespace FX {

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(RingModulator)

/** @brief Carrier multiplication with optional high-pass cleanup. */
class MH_HARUKA_API RingModulator : public Effect {
private:
	ChannelCount channelCount;
	SampleRate sampleRate;
	BiquadFilter highpass;
	float frequencyHz = 440.0f;
	float highpassCutoffHz = 800.0f;
	LfoWaveform waveform = LfoWaveform::Sine;
	double phase = 0.0;
public:
	/**
	 * @brief Creates a ring modulator for a channel count and sample rate.
	 * @param channels Number of channel planes.
	 * @param sampleRate Stream sample rate in Hz.
	 * @param memRes Memory resource for the high-pass state.
	 */
	RingModulator(ChannelCount channels, SampleRate sampleRate,
		std::pmr::memory_resource* memRes = std::pmr::get_default_resource());

	/** @brief Multiplies the block by the carrier and high-passes the result. */
	void process(const ModificationStream& stream) override;
	/** @brief High-pass state is per channel, so planar input is required. */
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::SEPARATE_CHANNELS; }

	/** @brief Returns the channel count this effect was built for. */
	[[nodiscard]] ChannelCount getChannelCount() const { return channelCount; }
	/** @brief Returns the sample rate this effect was built for. */
	[[nodiscard]] SampleRate getSampleRate() const { return sampleRate; }
	/** @brief Returns the carrier frequency in Hz. */
	[[nodiscard]] float getFrequencyHz() const { return frequencyHz; }
	/** @brief Returns the high-pass cutoff in Hz; 0 disables the filter. */
	[[nodiscard]] float getHighpassCutoffHz() const { return highpassCutoffHz; }
	/** @brief Returns the carrier waveform. */
	[[nodiscard]] LfoWaveform getWaveform() const { return waveform; }

	/** @brief Sets the carrier frequency in Hz, clamped to `[0, 8000]`. */
	void setFrequencyHz(float frequency) noexcept;
	/** @brief Sets the high-pass cutoff in Hz, clamped to `[0, 24000]`. */
	void setHighpassCutoffHz(float cutoff) noexcept;
	/** @brief Sets the carrier waveform. */
	void setWaveform(LfoWaveform newWaveform) noexcept { waveform = newWaveform; }

	/** @brief Clears the high-pass state and resets the oscillator phase. */
	void reset() noexcept;
};

} // namespace FX
} // namespace Hrk
#endif // HRKRINGMODULATOR_HPP
