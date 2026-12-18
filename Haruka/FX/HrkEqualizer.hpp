#ifndef HRKEQUALIZER_HPP
#define HRKEQUALIZER_HPP
/**
 * @file HrkEqualizer.hpp
 * @brief Four-band equalizer effect assembled from Haruka biquads.
 *
 * The four bands are a low shelf, two peaking bands and a high shelf. Band
 * centres, gains and quality factors are editable at any time; coefficient
 * updates happen on the control thread. The band ranges follow the OpenAL
 * Effects Extension equalizer vocabulary where practical (gains in dB here,
 * rather than EFX's linear gain values).
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <Haruka/FX/HrkBiquadFilter.hpp>
#include <memory_resource>

namespace Hrk {
namespace FX {

/** @brief Parameters of the four equalizer bands. */
struct EqualizerParameters {
	float lowGainDb = 0.0f;       ///< Low-shelf gain in dB, `[-18, 18]`.
	float lowCutoffHz = 200.0f;   ///< Low-shelf corner in Hz, `[50, 800]`.
	float mid1GainDb = 0.0f;      ///< First peaking-band gain in dB, `[-18, 18]`.
	float mid1CenterHz = 500.0f;  ///< First peaking-band centre in Hz, `[200, 3000]`.
	float mid1Q = 1.0f;           ///< First peaking-band Q, `[0.1, 10]`.
	float mid2GainDb = 0.0f;      ///< Second peaking-band gain in dB, `[-18, 18]`.
	float mid2CenterHz = 3000.0f; ///< Second peaking-band centre in Hz, `[1000, 8000]`.
	float mid2Q = 1.0f;           ///< Second peaking-band Q, `[0.1, 10]`.
	float highGainDb = 0.0f;      ///< High-shelf gain in dB, `[-18, 18]`.
	float highCutoffHz = 6000.0f; ///< High-shelf corner in Hz, `[4000, 16000]`.
};

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(Equalizer)

/** @brief Four-band low-shelf / peak / peak / high-shelf equalizer effect. */
class MH_HARUKA_API Equalizer : public Effect {
private:
	ChannelCount channelCount;
	SampleRate sampleRate;
	BiquadFilter lowShelf;
	BiquadFilter mid1;
	BiquadFilter mid2;
	BiquadFilter highShelf;
public:
	/**
	 * @brief Creates a flat four-band equalizer.
	 * @param channels Number of channel planes.
	 * @param sampleRate Stream sample rate in Hz.
	 * @param memRes Memory resource for the four biquad states.
	 */
	Equalizer(ChannelCount channels, SampleRate sampleRate,
		std::pmr::memory_resource* memRes = std::pmr::get_default_resource());

	/** @brief Cascades the four bands over every channel plane. */
	void process(const ModificationStream& stream) override;
	/** @brief Every band keeps per-channel state, so planar input is required. */
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::SEPARATE_CHANNELS; }

	/** @brief Returns the channel count this effect was built for. */
	[[nodiscard]] ChannelCount getChannelCount() const { return channelCount; }
	/** @brief Returns the sample rate this effect was built for. */
	[[nodiscard]] SampleRate getSampleRate() const { return sampleRate; }
	/** @brief Returns all current band parameters. */
	[[nodiscard]] EqualizerParameters getParameters() const noexcept;

	/** @brief Replaces all band parameters and redesigns the four biquads. */
	void setParameters(const EqualizerParameters& parameters) noexcept;
	/** @brief Sets low-shelf gain and corner. */
	void setLowBand(float gainDb, float cutoffHz) noexcept;
	/** @brief Sets first mid-band gain, centre and Q. */
	void setMid1Band(float gainDb, float centerHz, float q) noexcept;
	/** @brief Sets second mid-band gain, centre and Q. */
	void setMid2Band(float gainDb, float centerHz, float q) noexcept;
	/** @brief Sets high-shelf gain and corner. */
	void setHighBand(float gainDb, float cutoffHz) noexcept;

	/** @brief Clears the filter history of all four bands. */
	void reset() noexcept;
};

} // namespace FX
} // namespace Hrk
#endif // HRKEQUALIZER_HPP
