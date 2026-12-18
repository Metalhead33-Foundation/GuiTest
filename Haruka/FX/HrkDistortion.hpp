#ifndef HRKDISTORTION_HPP
#define HRKDISTORTION_HPP
/**
 * @file HrkDistortion.hpp
 * @brief OpenAL EFX-style distortion effect for Haruka.
 *
 * The implementation follows the EFX parameter model: a pre-lowpass limits the
 * input, a three-stage saturating waveshaper controlled by `edge` generates
 * harmonics, a band-pass EQ (`eqCenter`/`eqBandwidth`) shapes the result, and
 * `gain` scales the wet output. The effect is channel-planar and keeps one
 * filter state per channel.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <Haruka/FX/HrkBiquadFilter.hpp>
#include <memory_resource>

namespace Hrk {
namespace FX {

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(Distortion)

/** @brief Waveshaping distortion with pre-lowpass and output band-pass EQ. */
class MH_HARUKA_API Distortion : public Effect {
private:
	ChannelCount channelCount;
	SampleRate sampleRate;
	BiquadFilter lowpass;
	BiquadFilter bandpass;
	float edge = 0.2f;
	float gain = 0.05f;
	float lowpassCutoffHz = 8000.0f;
	float eqCenterHz = 3600.0f;
	float eqBandwidthHz = 3600.0f;
	void refreshFilters() noexcept;
public:
	/**
	 * @brief Creates a distortion effect for a channel count and sample rate.
	 * @param channels Number of channel planes.
	 * @param sampleRate Stream sample rate in Hz.
	 * @param memRes Memory resource for the filter states.
	 */
	Distortion(ChannelCount channels, SampleRate sampleRate,
		std::pmr::memory_resource* memRes = std::pmr::get_default_resource());

	/** @brief Applies pre-lowpass, waveshaping and output band-pass EQ. */
	void process(const ModificationStream& stream) override;
	/** @brief Filter state is per channel, so planar input is required. */
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::SEPARATE_CHANNELS; }

	/** @brief Returns the channel count this effect was built for. */
	[[nodiscard]] ChannelCount getChannelCount() const { return channelCount; }
	/** @brief Returns the sample rate this effect was built for. */
	[[nodiscard]] SampleRate getSampleRate() const { return sampleRate; }
	/** @brief Returns the distortion edge/drive in `[0, 1]`. */
	[[nodiscard]] float getEdge() const { return edge; }
	/** @brief Returns the output gain in `[0.01, 1]`. */
	[[nodiscard]] float getGain() const { return gain; }
	/** @brief Returns the pre-lowpass cutoff in Hz. */
	[[nodiscard]] float getLowpassCutoffHz() const { return lowpassCutoffHz; }
	/** @brief Returns the output EQ centre in Hz. */
	[[nodiscard]] float getEqCenterHz() const { return eqCenterHz; }
	/** @brief Returns the output EQ bandwidth in Hz. */
	[[nodiscard]] float getEqBandwidthHz() const { return eqBandwidthHz; }

	/** @brief Sets distortion edge/drive, clamped to `[0,1]`. */
	void setEdge(float amount) noexcept;
	/** @brief Sets output gain, clamped to `[0.01,1]`. */
	void setGain(float amount) noexcept;
	/** @brief Sets the pre-lowpass cutoff in Hz, clamped to `[80,24000]`. */
	void setLowpassCutoffHz(float cutoff) noexcept;
	/** @brief Sets the output EQ centre in Hz, clamped to `[80,24000]`. */
	void setEqCenterHz(float center) noexcept;
	/** @brief Sets the output EQ bandwidth in Hz, clamped to `[80,24000]`. */
	void setEqBandwidthHz(float bandwidth) noexcept;

	/** @brief Clears the filter history. */
	void reset() noexcept;
};

} // namespace FX
} // namespace Hrk
#endif // HRKDISTORTION_HPP
