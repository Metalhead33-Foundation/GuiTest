#ifndef HRKCOMPRESSOR_HPP
#define HRKCOMPRESSOR_HPP
/**
 * @file HrkCompressor.hpp
 * @brief Stereo-linked dynamics compressor effect for Haruka.
 *
 * The detector is linked across all channels of a frame (so a loud channel
 * reduces the whole image together), uses a threshold/ratio curve with an
 * optional soft knee, and smooths gain changes with separate attack and release
 * time constants. A linear makeup gain is applied after the dynamics stage.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <memory_resource>

namespace Hrk {
namespace FX {

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(Compressor)

/** @brief Threshold/ratio compressor with attack, release and makeup gain. */
class MH_HARUKA_API Compressor : public Effect {
private:
	ChannelCount channelCount;
	SampleRate sampleRate;
	float thresholdDb = -12.0f;
	float ratio = 4.0f;
	float attackSeconds = 0.01f;
	float releaseSeconds = 0.1f;
	float kneeDb = 0.0f;
	float makeupGain = 1.0f;
	float gainState = 1.0f;
public:
	/**
	 * @brief Creates a compressor for a fixed channel count and sample rate.
	 * @param channels Number of channel planes.
	 * @param sampleRate Stream sample rate in Hz.
	 * @param memRes Memory resource (reserved for future per-channel state).
	 */
	Compressor(ChannelCount channels, SampleRate sampleRate,
		std::pmr::memory_resource* memRes = std::pmr::get_default_resource());

	/** @brief Applies linked gain reduction and makeup gain to every channel plane. */
	void process(const ModificationStream& stream) override;
	/** @brief Per-frame detector state is shared across the channel planes. */
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::SEPARATE_CHANNELS; }

	/** @brief Returns the channel count this effect was built for. */
	[[nodiscard]] ChannelCount getChannelCount() const { return channelCount; }
	/** @brief Returns the sample rate this effect was built for. */
	[[nodiscard]] SampleRate getSampleRate() const { return sampleRate; }
	/** @brief Returns the threshold in dBFS. */
	[[nodiscard]] float getThresholdDb() const { return thresholdDb; }
	/** @brief Returns the compression ratio. */
	[[nodiscard]] float getRatio() const { return ratio; }
	/** @brief Returns the attack time in seconds. */
	[[nodiscard]] float getAttackSeconds() const { return attackSeconds; }
	/** @brief Returns the release time in seconds. */
	[[nodiscard]] float getReleaseSeconds() const { return releaseSeconds; }
	/** @brief Returns the soft-knee width in dB; 0 is a hard knee. */
	[[nodiscard]] float getKneeDb() const { return kneeDb; }
	/** @brief Returns the linear makeup gain. */
	[[nodiscard]] float getMakeupGain() const { return makeupGain; }

	/** @brief Sets the threshold in dBFS, clamped to `[-96, 0]`. */
	void setThresholdDb(float decibels) noexcept;
	/** @brief Sets the compression ratio, clamped to `[1, 100]`. */
	void setRatio(float newRatio) noexcept;
	/** @brief Sets the attack time in seconds, clamped to `[0, 1]`. */
	void setAttackSeconds(float seconds) noexcept;
	/** @brief Sets the release time in seconds, clamped to `[0, 1]`. */
	void setReleaseSeconds(float seconds) noexcept;
	/** @brief Sets the soft-knee width in dB, clamped to `[0, 24]`. */
	void setKneeDb(float decibels) noexcept;
	/** @brief Sets the linear makeup gain, clamped to `[0, 16]`. */
	void setMakeupGain(float gain) noexcept;

	/** @brief Resets the smoothed gain state to unity. */
	void reset() noexcept;
};

} // namespace FX
} // namespace Hrk
#endif // HRKCOMPRESSOR_HPP
