#ifndef HRKHRTFDATASET_HPP
#define HRKHRTFDATASET_HPP
/**
 * @file HrHrtfDataset.hpp
 * @brief Loader and data model for OpenAL Soft `.mhr` HRTF datasets.
 *
 * `.mhr` files are OpenAL Soft HRIR datasets. Older files use the `MinPHR02`
 * layout documented in `docs/hrtf.txt` (16-bit or packed 24-bit coefficients,
 * integer sample delays); current OpenAL Soft files use `MinPHR03` (packed 24-bit
 * coefficients, 6.2 fixed-point delays). Both are little-endian and include an
 * explicit sample rate, a mono/stereo channel layout, HRIR length, distance
 * fields, per-elevation azimuth counts, coefficients and per-ear delays.
 *
 * The dataset stores normalized float coefficients in planar order
 * `[hrir][ear][sample]` and delays in samples, so a renderer can interpolate
 * and convolve without re-reading the file. Loading is an offline operation;
 * it allocates and must not be called from the audio thread.
 *
 * @section hrkhrtfdataset_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Byte source | `std::span<const std::byte>` / `Elv::Io::Device` / `Elv::Io::System` | no custom file parser device |
 * | Sample rate and channel counts | `SampleRate`, `ChannelCount` from `HrkAudioPacket.hpp` | no duplicate audio scalar types |
 * | Immediate response samples | `Hrk::ImpulseResponse` (renderer convolution target) | no second impulse-response container |
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/Core/HrkAudioPacket.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Hrk {

/** @brief Bit depth stored in a `MinPHR02` dataset. */
enum class HrtfSampleType : std::uint8_t {
	Int16, ///< Signed 16-bit little-endian coefficients.
	Int24  ///< Packed signed 24-bit little-endian coefficients.
};

/** @brief Ear layout of an HRTF dataset. */
enum class HrtfChannelLayout : std::uint8_t {
	Mono,   ///< One HRIR per direction, mirrored for the two ears.
	Stereo  ///< Interleaved left/right HRIRs per direction.
};

/** @brief One source-distance field within an HRTF dataset. */
struct HrtfField {
	std::uint16_t distanceMillimetres = 0; ///< Distance represented by the field.
	std::vector<std::uint8_t> azimuthCounts; ///< Azimuth count per elevation, bottom (-90°) upward.
	std::size_t hrirOffset = 0; ///< Index of this field's first HRIR in the dataset.

	/** @brief Number of elevation rows in this field. */
	[[nodiscard]] std::size_t elevationCount() const noexcept { return azimuthCounts.size(); }
	/**
	 * @brief Returns the azimuth count of one elevation row.
	 * @param elevation Zero-based elevation index, bottom upward.
	 * @return Azimuth count, or 0 when @p elevation is out of range.
	 */
	[[nodiscard]] std::size_t azimuthCount(std::size_t elevation) const noexcept
	{
		return elevation < azimuthCounts.size() ? std::size_t(azimuthCounts[elevation]) : 0u;
	}
};


/** @brief Parsed `.mhr` HRTF dataset normalized for rendering. */
struct HrtfDataset {
	SampleRate sampleRate { 0 }; ///< Sample rate the HRIRs were designed for.
	HrtfSampleType sampleType = HrtfSampleType::Int24; ///< Source coefficient width.
	HrtfChannelLayout channelLayout = HrtfChannelLayout::Mono; ///< Ear layout of the file.
	std::uint8_t hrirSize = 0; ///< Number of FIR taps per ear.
	std::vector<HrtfField> fields; ///< Distance fields, in file order.
	std::vector<float> coefficients; ///< Planar `[hrir][ear][tap]` normalized coefficients.
	std::vector<float> delays; ///< Per-ear propagation delay in samples, `[hrir][ear]`.

	/** @brief Returns 1 for mono datasets and 2 for stereo datasets. */
	[[nodiscard]] std::size_t getChannelCount() const noexcept
	{
		return channelLayout == HrtfChannelLayout::Stereo ? 2u : 1u;
	}
	/** @brief Returns the total number of HRIRs across all distance fields. */
	[[nodiscard]] std::size_t getHrirCount() const noexcept
	{
		return hrirSize == 0 ? 0u : coefficients.size() / (std::size_t(hrirSize) * getChannelCount());
	}
	/** @brief Returns the number of HRIRs in a field, or 0 for an invalid field index. */
	[[nodiscard]] std::size_t getFieldHrirCount(std::size_t fieldIndex) const noexcept
	{
		if (fieldIndex >= fields.size()) return 0u;
		std::size_t count = 0;
		for (std::uint8_t azimuths : fields[fieldIndex].azimuthCounts) count += azimuths;
		return count;
	}
	/**
	 * @brief Returns one planar HRIR.
	 * @param hrirIndex HRIR index across all fields.
	 * @param ear Ear plane; 0 is left, 1 is right. Mono data uses ear 0 only.
	 * @return Pointer to @ref hrirSize taps, or null when the request is out of range.
	 */
	[[nodiscard]] const float* getHrir(std::size_t hrirIndex, std::size_t ear = 0) const noexcept
	{
		if (hrirSize == 0 || ear >= getChannelCount()) return nullptr;
		const std::size_t channels = getChannelCount();
		const std::size_t offset = (hrirIndex * channels + ear) * std::size_t(hrirSize);
		return offset + hrirSize <= coefficients.size() ? coefficients.data() + offset : nullptr;
	}
	/**
	 * @brief Returns the propagation delay of one HRIR/ear pair.
	 * @param hrirIndex HRIR index across all fields.
	 * @param ear Ear plane; 0 is left, 1 is right. Mono data uses ear 0 only.
	 * @return Delay in samples, or 0 when the request is out of range.
	 */
	[[nodiscard]] float getDelay(std::size_t hrirIndex, std::size_t ear = 0) const noexcept
	{
		const std::size_t channels = getChannelCount();
		if (ear >= channels) return 0.0f;
		const std::size_t index = hrirIndex * channels + ear;
		return index < delays.size() ? delays[index] : 0.0f;
	}
	/** @brief True when the dataset has a sample rate, fields and HRIR storage. */
	[[nodiscard]] bool valid() const noexcept
	{
		return sampleRate.var > 0 && hrirSize != 0 && !fields.empty() && getHrirCount() > 0;
	}
};

/**
 * @brief Parses an in-memory `.mhr` image (`MinPHR02` or `MinPHR03`).
 * @param bytes Complete file image.
 * @return The normalized dataset, or `std::nullopt` when the header, field table
 *         or coefficient/delay payload is malformed or truncated.
 */
[[nodiscard]] MH_HARUKA_API std::optional<HrtfDataset> parseMhr(std::span<const std::byte> bytes);

/**
 * @brief Reads and parses an `.mhr` image from an existing I/O device.
 * @param device Readable device positioned at the start of the image.
 * @return The normalized dataset, or `std::nullopt` when the device cannot be
 *         read or is not a valid `MinPHR02`/`MinPHR03` image.
 */
[[nodiscard]] MH_HARUKA_API std::optional<HrtfDataset> loadMhr(Elv::Io::Device& device);

/**
 * @brief Opens @p path through @p io and parses it as an `.mhr` image.
 * @param io Existing filesystem/archive abstraction that owns path resolution.
 * @param path Path to the `.mhr` file inside @p io.
 * @return The normalized dataset, or `std::nullopt` when the file cannot be
 *         opened/read or is not a valid `MinPHR02`/`MinPHR03` image.
 */
[[nodiscard]] MH_HARUKA_API std::optional<HrtfDataset> loadMhr(Elv::Io::System& io,
	const char* path);

} // namespace Hrk
#endif // HRKHRTFDATASET_HPP
