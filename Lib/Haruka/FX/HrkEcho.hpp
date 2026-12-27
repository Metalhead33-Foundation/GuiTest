#ifndef HRKECHO_HPP
#define HRKECHO_HPP
/**
 * @file HrkEcho.hpp
 * @brief Feedback echo effect for Haruka.
 *
 * `Echo` is a per-channel circular delay line with a one-pole low-pass filter in the
 * feedback path: `delay` is the spacing between repeats, `feedback` the amount fed back
 * (0..1) and `damping` the high-frequency loss of every subsequent repeat. The second
 * channel can be offset by `stereoDelaySeconds` for a wider stereo echo. The dry/wet mix
 * belongs to @ref Hrk::EffectSlot, so the effect writes only the delayed signal.
 *
 * The parameters follow the OpenAL Effects Extension echo vocabulary; the implementation
 * is Haruka's own and has no OpenAL dependency.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <cstddef>
#include <memory_resource>
#include <vector>

namespace Hrk {
namespace FX {

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(Echo)

/** @brief Feedback delay / echo effect with per-channel state and damping. */
class MH_HARUKA_API Echo : public Effect {
private:
	ChannelCount channelCount;
	SampleRate sampleRate;
	std::size_t capacity;
	std::pmr::vector<float> lines;
	std::pmr::vector<std::size_t> writeIndex;
	std::pmr::vector<float> dampState;
	float delaySeconds = 0.1f;
	float stereoDelaySeconds = 0.0f;
	float lrDelaySeconds = 0.1f;
	float spread = -1.0f;
	float feedback = 0.5f;
	float damping = 0.5f;
	bool twoTap = false;
public:
	/**
	 * @brief Creates an echo effect.
	 * @param channels Channel count of streams this effect will process.
	 * @param sampleRate Sample rate in Hz.
	 * @param maxDelaySeconds Capacity of each delay line in seconds.
	 * @param budget Audio memory budget (null = default resource) for the delay lines and per-channel state.
	 */
	explicit Echo(ChannelCount channels, SampleRate sampleRate, float maxDelaySeconds = 2.0f,
		AudioMemoryBudget* budget = nullptr);

	/** @brief Writes the delayed, damped feedback signal for every channel plane. */
	void process(const ModificationStream& stream) override;
	/** @brief Echo state is per channel, so the effect asks for channel-planar input. */
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::SEPARATE_CHANNELS; }

	/** @brief Returns the channel count this effect was built for. */
	ChannelCount getChannelCount() const { return channelCount; }
	/** @brief Returns the sample rate this effect was built for. */
	SampleRate getSampleRate() const { return sampleRate; }
	/** @brief Returns the delay between repeats in seconds. */
	float getDelaySeconds() const { return delaySeconds; }
	/** @brief Returns the extra delay applied to the second channel in seconds. */
	float getStereoDelaySeconds() const { return stereoDelaySeconds; }
	/** @brief Returns the feedback amount in `[0, 1]`. */
	float getFeedback() const { return feedback; }
	/** @brief Returns the feedback damping amount in `[0, 0.99]`. */
	float getDamping() const { return damping; }
	/** @brief Returns the delay between the first and second echo taps in seconds. */
	float getLrDelaySeconds() const { return lrDelaySeconds; }
	/** @brief Returns the two-tap pan spread in `[-1, 1]`. */
	float getSpread() const { return spread; }
	/** @brief Returns true when the two-tap EFX-style echo mode is active. */
	bool isTwoTapEnabled() const { return twoTap; }

	/** @brief Sets the delay between repeats in seconds; clamped to the line capacity. */
	void setDelaySeconds(float seconds) noexcept;
	/** @brief Sets the extra delay of the second channel in seconds; clamped to the line capacity. */
	void setStereoDelaySeconds(float seconds) noexcept;
	/** @brief Sets the delay between the first and second echo taps, clamped to `[0, 0.404]`. */
	void setLrDelaySeconds(float seconds) noexcept;
	/** @brief Sets the two-tap pan spread, clamped to `[-1, 1]`. */
	void setSpread(float amount) noexcept;
	/** @brief Enables or disables the two-tap echo mode (disabled by default for compatibility). */
	void setTwoTapEnabled(bool enabled) noexcept { twoTap = enabled; }
	/** @brief Sets the feedback amount, clamped to `[0, 1]`. */
	void setFeedback(float amount) noexcept;
	/** @brief Sets the high-frequency damping of the feedback path, clamped to `[0, 0.99]`. */
	void setDamping(float amount) noexcept;
	/** @brief Clears delay lines, write cursors and damping state. */
	void reset() noexcept;
};

} // namespace FX
} // namespace Hrk
#endif // HRKECHO_HPP