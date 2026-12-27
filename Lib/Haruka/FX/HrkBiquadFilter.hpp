#ifndef HRKBIQUADFILTER_HPP
#define HRKBIQUADFILTER_HPP
/**
 * @file HrkBiquadFilter.hpp
 * @brief RBJ-cookbook biquad filter effect for Haruka.
 *
 * `BiquadFilter` is the real-time counterpart to the offline impulse generators in
 * `HrkImpulseGenerator.hpp`: it runs one second-order direct-form II filter per channel
 * with no per-block allocation. Lowpass, highpass, bandpass, band-reject, allpass and
 * peak/shelf responses are selected through `BiquadType`; coefficients are recomputed
 * when a parameter changes, never on the audio thread.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <cstdint>
#include <memory_resource>
#include <vector>

namespace Hrk {
namespace FX {

/** @brief Second-order filter response family. */
enum class BiquadType : std::uint8_t {
	Lowpass,    ///< Second-order lowpass.
	Highpass,   ///< Second-order highpass.
	Bandpass,   ///< Constant 0 dB peak-gain bandpass.
	Bandreject, ///< Notch / band-reject.
	Allpass,    ///< Unity-magnitude allpass.
	Peak,       ///< Peaking equaliser band.
	LowShelf,   ///< Low shelf.
	HighShelf   ///< High shelf.
};

/** @brief Normalised biquad coefficients (`a0` is always 1). */
struct BiquadCoefficients {
	float b0 = 1.0f; ///< Feed-forward coefficient for the current input.
	float b1 = 0.0f; ///< Feed-forward coefficient for the previous input.
	float b2 = 0.0f; ///< Feed-forward coefficient for two inputs ago.
	float a1 = 0.0f; ///< Feedback coefficient for the previous output.
	float a2 = 0.0f; ///< Feedback coefficient for two outputs ago.
};

/**
 * @brief Designs normalised biquad coefficients with the RBJ cookbook formulas.
 * @param type Response family.
 * @param sampleRate Stream sample rate in Hz; non-positive returns the identity.
 * @param cutoff Corner/centre frequency in Hz; clamped below Nyquist.
 * @param q Quality factor; non-positive values fall back to `1/sqrt(2)`.
 * @param gainDecibels Peak/shelf gain in dB; ignored by response types without gain.
 * @return Normalised coefficients, or the identity when the design is degenerate.
 */
[[nodiscard]] MH_HARUKA_API BiquadCoefficients makeBiquad(BiquadType type, SampleRate sampleRate,
	SampleRate cutoff, float q = 0.70710678f, float gainDecibels = 0.0f) noexcept;

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(BiquadFilter)

/** @brief Block effect applying one biquad filter per channel. */
class MH_HARUKA_API BiquadFilter : public Effect {
private:
	ChannelCount channelCount;
	SampleRate sampleRate;
	BiquadType type;
	SampleRate cutoff;
	float q;
	float gainDecibels;
	BiquadCoefficients coefficients;
	std::pmr::vector<float> state1;
	std::pmr::vector<float> state2;
	std::pmr::vector<double> doubleState1;
	std::pmr::vector<double> doubleState2;
	bool doublePrecision = false;
	void updateCoefficients() noexcept;
public:
	/**
	 * @brief Creates a filter effect for a fixed channel count and sample rate.
	 * @param channels Channel count of streams this effect will process.
	 * @param sampleRate Sample rate in Hz.
	 * @param type Initial response family.
	 * @param cutoff Initial corner/centre frequency in Hz.
	 * @param q Initial quality factor.
	 * @param gainDecibels Initial peak/shelf gain in dB.
	 * @param budget Audio memory budget (null = default resource) for per-channel state.
	 * @param doublePrecision Use double-precision filter state for extreme Q/low frequencies.
	 */
	explicit BiquadFilter(ChannelCount channels, SampleRate sampleRate,
		BiquadType type = BiquadType::Lowpass, SampleRate cutoff = SampleRate(1000),
		float q = 0.70710678f, float gainDecibels = 0.0f,
		AudioMemoryBudget* budget = nullptr,
		bool doublePrecision = false);

	/** @brief Filters every channel plane or interleaved block in place. */
	void process(const ModificationStream& stream) override;
	/** @brief Biquad state is per channel, so the effect asks for channel-planar input. */
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::SEPARATE_CHANNELS; }

	/** @brief Returns the channel count this effect was built for. */
	ChannelCount getChannelCount() const { return channelCount; }
	/** @brief Returns the sample rate this effect was built for. */
	SampleRate getSampleRate() const { return sampleRate; }
	/** @brief Returns the selected response family. */
	BiquadType getType() const { return type; }
	/** @brief Returns the corner or centre frequency in Hz. */
	SampleRate getCutoff() const { return cutoff; }
	/** @brief Returns the quality factor. */
	float getQ() const { return q; }
	/** @brief Returns the peak/shelf gain in dB. */
	float getGainDecibels() const { return gainDecibels; }
	/** @brief Returns the currently active coefficients. */
	BiquadCoefficients getCoefficients() const { return coefficients; }

	/** @brief Replaces the response family and recomputes coefficients. */
	void setType(BiquadType newType) noexcept;
	/** @brief Replaces the corner/centre frequency and recomputes coefficients. */
	void setCutoff(SampleRate newCutoff) noexcept;
	/** @brief Replaces the quality factor and recomputes coefficients. */
	void setQ(float newQ) noexcept;
	/** @brief Replaces the peak/shelf gain and recomputes coefficients. */
	void setGainDecibels(float newGainDecibels) noexcept;
	/** @brief Installs custom normalised coefficients directly. */
	void setCoefficients(const BiquadCoefficients& newCoefficients) noexcept;
	/** @brief Clears the filter history of every channel. */
	void reset() noexcept;
	/** @brief Returns true when double-precision state is active. */
	[[nodiscard]] bool isDoublePrecision() const noexcept { return doublePrecision; }
	/**
	 * @brief Selects single- or double-precision filter state.
	 * @param enabled True for double-precision state; changing it clears the filter state.
	 */
	void setDoublePrecision(bool enabled) noexcept;
};

} // namespace FX
} // namespace Hrk
#endif // HRKBIQUADFILTER_HPP