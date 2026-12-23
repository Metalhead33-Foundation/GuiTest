#include <Haruka/IO/HrHrtfDataset.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <array>
#include <limits>
#include <string_view>
#include <utility>

namespace Hrk {

namespace {

using Stream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

/** @brief Returns the unread byte count of a device, or 0 for an invalid cursor. */
std::size_t remainingBytes(Elv::Io::Device& device)
{
	const long position = device.tell();
	const std::size_t total = device.size();
	if (position < 0 || std::size_t(position) > total) return 0;
	return total - std::size_t(position);
}

/** @brief Checks a multiplication without overflowing `std::size_t`. */
bool checkedMul(std::size_t a, std::size_t b, std::size_t& result) noexcept
{
	if (a != 0 && b > std::numeric_limits<std::size_t>::max() / a) return false;
	result = a * b;
	return true;
}

/** @brief Checks an addition without overflowing `std::size_t`. */
bool checkedAdd(std::size_t a, std::size_t b, std::size_t& result) noexcept
{
	if (b > std::numeric_limits<std::size_t>::max() - a) return false;
	result = a + b;
	return true;
}

/** @brief Assembles a signed little-endian 24-bit value read as three bytes. */
std::int32_t signed24(const std::array<std::uint8_t, 3>& bytes) noexcept
{
	std::uint32_t value = std::uint32_t(bytes[0])
		| (std::uint32_t(bytes[1]) << 8)
		| (std::uint32_t(bytes[2]) << 16);
	if (value & 0x800000u) value |= 0xFF000000u;
	return std::int32_t(value);
}

/** @brief Parses an `.mhr` image from a readable device. */
std::optional<HrtfDataset> parseMhrDevice(Elv::Io::Device& device)
{
	if (remainingBytes(device) < 8) return std::nullopt;
	Stream stream(device);
	std::array<char, 8> magic {};
	stream >> magic;
	const std::string_view tag(magic.data(), magic.size());
	const bool legacy = tag == "MinPHR02";
	const bool current = tag == "MinPHR03";
	if (!legacy && !current) return std::nullopt;

	if (legacy) {
		if (remainingBytes(device) < 8) return std::nullopt;
	} else if (remainingBytes(device) < 7) {
		return std::nullopt;
	}

	std::uint32_t rate = 0;
	stream >> rate;
	if (rate == 0 || rate > 768000u) return std::nullopt;

	HrtfDataset dataset;
	dataset.sampleRate = SampleRate(rate);
	unsigned sampleType = 0;
	unsigned channelType = 0;
	std::uint8_t hrirSize = 0;
	std::uint8_t fieldCount = 0;
	if (legacy) {
		std::uint8_t rawSampleType = 0;
		std::uint8_t rawChannelType = 0;
		stream >> rawSampleType >> rawChannelType >> hrirSize >> fieldCount;
		sampleType = rawSampleType;
		channelType = rawChannelType;
		if (sampleType > 1) return std::nullopt;
		dataset.sampleType = sampleType == 0 ? HrtfSampleType::Int16 : HrtfSampleType::Int24;
	} else {
		std::uint8_t rawChannelType = 0;
		stream >> rawChannelType >> hrirSize >> fieldCount;
		channelType = rawChannelType;
		dataset.sampleType = HrtfSampleType::Int24;
	}
	if (channelType > 1) return std::nullopt;
	dataset.channelLayout = channelType == 0 ? HrtfChannelLayout::Mono : HrtfChannelLayout::Stereo;
	dataset.hrirSize = hrirSize;
	if (hrirSize < 8 || hrirSize > 128 || (hrirSize % 8) != 0) return std::nullopt;
	if (fieldCount < 1 || fieldCount > 16) return std::nullopt;

	std::size_t totalHrirs = 0;
	dataset.fields.reserve(fieldCount);
	for (unsigned fieldIndex = 0; fieldIndex < fieldCount; ++fieldIndex) {
		if (remainingBytes(device) < 3) return std::nullopt;
		HrtfField field;
		std::uint8_t elevationCount = 0;
		stream >> field.distanceMillimetres >> elevationCount;
		if (field.distanceMillimetres < 50 || field.distanceMillimetres > 2500) return std::nullopt;
		if (elevationCount < 5 || elevationCount > 128) return std::nullopt;
		if (remainingBytes(device) < elevationCount) return std::nullopt;
		field.azimuthCounts.reserve(elevationCount);
		field.hrirOffset = totalHrirs;
		for (unsigned elevation = 0; elevation < elevationCount; ++elevation) {
			std::uint8_t azimuths = 0;
			stream >> azimuths;
			if (azimuths < 1 || azimuths > 128) return std::nullopt;
			field.azimuthCounts.push_back(azimuths);
			if (!checkedAdd(totalHrirs, azimuths, totalHrirs)) return std::nullopt;
		}
		dataset.fields.push_back(std::move(field));
	}
	if (totalHrirs == 0) return std::nullopt;

	const std::size_t channels = dataset.getChannelCount();
	const std::size_t coefficientBytes = dataset.sampleType == HrtfSampleType::Int16 ? 2u : 3u;
	std::size_t coefficientCount = 0;
	std::size_t coefficientPayload = 0;
	std::size_t delayCount = 0;
	std::size_t totalPayload = 0;
	if (!checkedMul(totalHrirs, channels, coefficientCount)
		|| !checkedMul(coefficientCount, hrirSize, coefficientCount)
		|| !checkedMul(coefficientCount, coefficientBytes, coefficientPayload)
		|| !checkedMul(totalHrirs, channels, delayCount)
		|| !checkedAdd(coefficientPayload, delayCount, totalPayload)
		|| remainingBytes(device) < totalPayload) return std::nullopt;

	dataset.coefficients.resize(coefficientCount);
	const float scale = dataset.sampleType == HrtfSampleType::Int16 ? (1.0f / 32768.0f)
		: (1.0f / 8388608.0f);
	for (std::size_t hrir = 0; hrir < totalHrirs; ++hrir) {
		for (std::size_t sample = 0; sample < hrirSize; ++sample) {
			for (std::size_t channel = 0; channel < channels; ++channel) {
				float value = 0.0f;
				if (dataset.sampleType == HrtfSampleType::Int16) {
					std::int16_t raw = 0;
					stream >> raw;
					value = float(raw) * scale;
				} else {
					std::array<std::uint8_t, 3> raw {};
					stream >> raw;
					value = float(signed24(raw)) * scale;
				}
				dataset.coefficients[(hrir * channels + channel) * hrirSize + sample] = value;
			}
		}
	}

	dataset.delays.resize(delayCount);
	for (std::size_t hrir = 0; hrir < totalHrirs; ++hrir) {
		for (std::size_t channel = 0; channel < channels; ++channel) {
			std::uint8_t raw = 0;
			stream >> raw;
			if (legacy && raw > 63u) return std::nullopt;
			dataset.delays[hrir * channels + channel] = legacy
				? float(raw) : float(raw) / 4.0f;
		}
	}
	return dataset.valid() ? std::optional<HrtfDataset>(std::move(dataset)) : std::nullopt;
}

} // namespace

std::optional<HrtfDataset> parseMhr(std::span<const std::byte> bytes)
{
	if (bytes.size() < 15) return std::nullopt;
	Euph::Io::ConstBufferDevice device(bytes);
	return parseMhrDevice(device);
}

std::optional<HrtfDataset> loadMhr(Elv::Io::Device& device)
{
	try {
		return parseMhrDevice(device);
	} catch (...) {
		return std::nullopt;
	}
}

std::optional<HrtfDataset> loadMhr(Elv::Io::System& io, const char* path)
{
	if (path == nullptr || *path == '\0') return std::nullopt;
	try {
		Elv::Io::uDevice device = io.openUnique(path, Elv::Io::Mode::READ);
		if (!device || !device->isValid()) return std::nullopt;
		return loadMhr(*device);
	} catch (...) {
		return std::nullopt;
	}
}

} // namespace Hrk
