#ifndef HRKMODULATEDDELAY_HPP
#define HRKMODULATEDDELAY_HPP
/**
 * @file HrkModulatedDelay.hpp
 * @brief Shared LFO-modulated delay line used by Chorus and Flanger.
 *
 * The delay core owns a circular line per channel, a shared LFO phase and a
 * per-sample fractional read. Chorus and Flanger are thin parameter/range
 * wrappers over this core so the modulation, feedback and stereo phase
 * behaviour is implemented once. The core writes only the delayed (wet)
 * signal; `EffectSlot` owns dry/wet mixing, like the other Haruka effects.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/Core/HrkAudioPacket.hpp>
#include <cstddef>
#include <memory_resource>
#include <vector>

namespace Hrk {
namespace FX {

/** @brief LFO waveform shared by modulated delay, chorus, flanger and ring modulation. */
enum class LfoWaveform : std::uint8_t {
	Sine,     ///< Sinusoid.
	Triangle, ///< Triangle wave.
	Saw,      ///< Falling saw wave.
	Square    ///< Square wave.
};

/**
 * @brief Evaluates a bipolar LFO in `[-1, 1]` at a phase in turns.
 * @param waveform Waveform shape.
 * @param phaseTurns Phase in turns; integer part is wrapped.
 * @return Bipolar LFO value.
 */
[[nodiscard]] MH_HARUKA_API float sampleLfo(LfoWaveform waveform, double phaseTurns) noexcept;

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(ModulatedDelay)

/** @brief Per-channel fractional delay line driven by a shared LFO. */
class MH_HARUKA_API ModulatedDelay {
private:
	ChannelCount channelCount;
	SampleRate sampleRate;
	std::size_t capacity;
	std::pmr::vector<float> lines;
	std::pmr::vector<std::size_t> writeIndex;
	double phase = 0.0;
public:
	/**
	 * @brief Creates a modulated delay line for a fixed channel count and rate.
	 * @param channels Number of channel planes.
	 * @param sampleRate Stream sample rate in Hz.
	 * @param maxDelaySeconds Maximum delay capacity in seconds.
	 * @param budget Audio memory budget (null = default resource) for the delay lines.
	 */
	ModulatedDelay(ChannelCount channels, SampleRate sampleRate, float maxDelaySeconds,
		AudioMemoryBudget* budget = nullptr);

	/**
	 * @brief Processes one block of planar samples.
	 * @param input Planar input samples (`frames` per channel).
	 * @param output Planar wet output; may alias @p input.
	 * @param frames Number of frames to process.
	 * @param baseDelaySeconds Centre delay in seconds.
	 * @param depthSeconds Peak LFO delay deviation in seconds.
	 * @param rateHz LFO rate in Hz.
	 * @param phaseDegrees LFO phase offset of the right/second channel, in degrees.
	 * @param feedback Feedback amount in `[-0.999, 0.999]`.
	 * @param waveform LFO waveform.
	 */
	void process(const float* input, float* output, FrameCount frames, float baseDelaySeconds,
		float depthSeconds, float rateHz, float phaseDegrees, float feedback,
		LfoWaveform waveform) noexcept;

	/** @brief Clears all delay lines, write cursors and the LFO phase. */
	void reset() noexcept;

	/** @brief Returns the channel count this line was built for. */
	[[nodiscard]] ChannelCount getChannelCount() const noexcept { return channelCount; }
	/** @brief Returns the sample rate this line was built for. */
	[[nodiscard]] SampleRate getSampleRate() const noexcept { return sampleRate; }
	/** @brief Returns the delay-line capacity in frames. */
	[[nodiscard]] std::size_t getCapacity() const noexcept { return capacity; }
};

} // namespace FX
} // namespace Hrk
#endif // HRKMODULATEDDELAY_HPP
