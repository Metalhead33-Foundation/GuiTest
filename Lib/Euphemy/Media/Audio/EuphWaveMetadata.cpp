#include <Euphemy/Media/Audio/EuphWaveMetadata.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Core/ElvScopeGuard.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>

#include <algorithm>
#include <array>

namespace Euph {
namespace Media {
namespace Audio {

namespace {

constexpr std::uint32_t kMaxMetadataChunkBytes = 16u * 1024u * 1024u;
constexpr std::size_t kSmplHeaderBytes = 36;
constexpr std::size_t kSmplLoopEntryBytes = 24;
constexpr std::size_t kCueEntryBytes = 24;

constexpr std::array<char, 4> kTagRiff = {'R', 'I', 'F', 'F'};
constexpr std::array<char, 4> kTagWave = {'W', 'A', 'V', 'E'};
constexpr std::array<char, 4> kTagSmpl = {'s', 'm', 'p', 'l'};
constexpr std::array<char, 4> kTagCue = {'c', 'u', 'e', ' '};
constexpr std::array<char, 4> kTagList = {'L', 'I', 'S', 'T'};
constexpr std::array<char, 4> kTagAdtl = {'a', 'd', 't', 'l'};
constexpr std::array<char, 4> kTagLabl = {'l', 'a', 'b', 'l'};
constexpr std::array<char, 4> kTagNote = {'n', 'o', 't', 'e'};
constexpr std::array<char, 4> kTagLtxt = {'l', 't', 'x', 't'};

std::string trimTrailingNuls(std::span<const std::byte> bytes)
{
	std::size_t len = bytes.size();
	while (len > 0 && bytes[len - 1] == std::byte{0}) {
		--len;
	}
	return std::string(reinterpret_cast<const char*>(bytes.data()), len);
}

WaveCuePoint& findOrCreateCue(WaveMetadata& metadata, std::uint32_t id)
{
	for (auto& cue : metadata.cues) {
		if (cue.id == id) {
			return cue;
		}
	}
	WaveCuePoint created;
	created.id = id;
	metadata.cues.push_back(std::move(created));
	return metadata.cues.back();
}

void parseSmplChunk(std::span<const std::byte> payload, WaveMetadata& metadata)
{
	if (payload.size() < kSmplHeaderBytes) {
		return;
	}
	Euph::Io::ConstBufferDevice dev(payload);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);

	std::uint32_t manufacturer = 0;
	std::uint32_t product = 0;
	std::uint32_t pitchFraction = 0;
	std::uint32_t smpteFormat = 0;
	std::uint32_t smpteOffset = 0;
	std::uint32_t loopCount = 0;
	std::uint32_t samplerData = 0;

	metadata.hasSmpl = true;
	stream >> manufacturer >> product >> metadata.samplePeriodNs >> metadata.midiUnityNote
		>> pitchFraction >> smpteFormat >> smpteOffset >> loopCount >> samplerData;

	std::size_t offset = kSmplHeaderBytes;
	for (std::uint32_t i = 0; i < loopCount && offset + kSmplLoopEntryBytes <= payload.size(); ++i) {
		std::uint32_t cueId = 0;
		std::uint32_t rawType = 0;
		std::uint32_t start = 0;
		std::uint32_t end = 0;
		std::uint32_t fraction = 0;
		std::uint32_t playCount = 0;
		stream >> cueId >> rawType >> start >> end >> fraction >> playCount;
		offset += kSmplLoopEntryBytes;

		if (end < start || end == 0xFFFFFFFFu) {
			continue;
		}

		WaveSampleLoop loop;
		loop.cuePointId = cueId;
		switch (rawType) {
		case 1: loop.type = WaveLoopType::Alternating; break;
		case 2: loop.type = WaveLoopType::Backward; break;
		default: loop.type = WaveLoopType::Forward; break;
		}
		loop.startFrame = start;
		loop.endFrame = end + 1u;
		loop.fraction = fraction;
		loop.playCount = playCount;
		metadata.loops.push_back(loop);
	}
}

void parseCueChunk(std::span<const std::byte> payload, WaveMetadata& metadata)
{
	if (payload.size() < 4) {
		return;
	}
	Euph::Io::ConstBufferDevice dev(payload);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);

	metadata.hasCue = true;
	std::uint32_t cueCount = 0;
	stream >> cueCount;

	std::size_t offset = 4;
	for (std::uint32_t i = 0; i < cueCount && offset + kCueEntryBytes <= payload.size(); ++i) {
		std::uint32_t id = 0;
		std::uint32_t position = 0;
		std::array<char, 4> fccChunk{};
		std::uint32_t chunkStart = 0;
		std::uint32_t blockStart = 0;
		std::uint32_t sampleOffset = 0;
		stream >> id >> position >> fccChunk >> chunkStart >> blockStart >> sampleOffset;
		offset += kCueEntryBytes;

		WaveCuePoint& cue = findOrCreateCue(metadata, id);
		cue.position = position;
		cue.sampleOffset = sampleOffset;
	}
}

void parseAdtlListChunk(std::span<const std::byte> payload, WaveMetadata& metadata)
{
	if (payload.size() < 4) {
		return;
	}
	Euph::Io::ConstBufferDevice dev(payload);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);

	std::array<char, 4> listType{};
	stream >> listType;
	if (listType != kTagAdtl) {
		return;
	}

	std::size_t offset = 4;
	while (offset + 8 <= payload.size()) {
		if (dev.seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET) != 0) {
			break;
		}
		std::array<char, 4> subId{};
		std::uint32_t subSize = 0;
		stream >> subId >> subSize;

		const std::size_t subPayloadOffset = offset + 8;
		if (subSize > payload.size() - subPayloadOffset) {
			break;
		}

		const std::span<const std::byte> subPayload = payload.subspan(subPayloadOffset, subSize);
		if (subId == kTagLabl && subPayload.size() >= 4) {
			Euph::Io::ConstBufferDevice subDev(subPayload);
			Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> subStream(subDev);
			const std::uint32_t cueId = subStream.read<std::uint32_t>();
			findOrCreateCue(metadata, cueId).label = trimTrailingNuls(subPayload.subspan(4));
		} else if (subId == kTagNote && subPayload.size() >= 4) {
			Euph::Io::ConstBufferDevice subDev(subPayload);
			Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> subStream(subDev);
			const std::uint32_t cueId = subStream.read<std::uint32_t>();
			findOrCreateCue(metadata, cueId).note = trimTrailingNuls(subPayload.subspan(4));
		} else if (subId == kTagLtxt && subPayload.size() >= 8) {
			Euph::Io::ConstBufferDevice subDev(subPayload);
			Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> subStream(subDev);
			std::uint32_t cueId = 0;
			std::uint32_t sampleLength = 0;
			subStream >> cueId >> sampleLength;
			findOrCreateCue(metadata, cueId).sampleLength = sampleLength;
		}

		const std::size_t padded = std::size_t(subSize) + (subSize & 1u);
		if (padded > payload.size() - subPayloadOffset) {
			break;
		}
		offset = subPayloadOffset + padded;
	}
}

} // namespace

WaveMetadata parseWaveMetadata(std::span<const std::byte> riff)
{
	Euph::Io::ConstBufferDevice device(riff);
	return parseWaveMetadata(device);
}

WaveMetadata parseWaveMetadata(Elv::Io::Device& device)
{
	WaveMetadata metadata;
	if (!device.isValid()) {
		return metadata;
	}

	const long savedPos = device.tell();
	if (savedPos < 0) {
		return metadata;
	}

	auto restorePos = Elv::Util::makeScopeGuard([&device, savedPos]() noexcept {
		(void)device.seek(savedPos, Elv::Io::SeekOrigin::SET);
	});

	if (device.seek(0, Elv::Io::SeekOrigin::SET) != 0) {
		return metadata;
	}

	const std::size_t totalSize = device.size();
	if (totalSize < 12) {
		return metadata;
	}

	Elv::Io::DataStream<Elv::Util::Endian::Little> stream(device);
	std::array<char, 4> riffTag{};
	std::uint32_t riffSize = 0;
	std::array<char, 4> waveTag{};
	stream >> riffTag >> riffSize >> waveTag;
	if (device.tell() != 12 || riffTag != kTagRiff || waveTag != kTagWave) {
		return metadata;
	}

	std::size_t offset = 12;
	while (offset + 8 <= totalSize) {
		std::array<char, 4> chunkId{};
		std::uint32_t chunkSize = 0;
		stream >> chunkId >> chunkSize;
		const std::size_t payloadOffset = offset + 8;
		if (device.tell() != static_cast<long>(payloadOffset)
			|| chunkSize > totalSize - payloadOffset) {
			break;
		}

		const bool wantChunk = (chunkId == kTagSmpl || chunkId == kTagCue || chunkId == kTagList);

		if (wantChunk && chunkSize <= kMaxMetadataChunkBytes) {
			std::vector<std::byte> payload(chunkSize);
			if (chunkSize > 0 && device.read(payload.data(), 1u, chunkSize) != chunkSize) {
				break;
			}
			if (chunkId == kTagSmpl) {
				parseSmplChunk(payload, metadata);
			} else if (chunkId == kTagCue) {
				parseCueChunk(payload, metadata);
			} else if (chunkId == kTagList) {
				parseAdtlListChunk(payload, metadata);
			}
			if ((chunkSize & 1u) != 0 && payloadOffset + chunkSize < totalSize) {
				if (device.seek(1, Elv::Io::SeekOrigin::CUR) != 0) {
					break;
				}
			}
		} else {
			const std::size_t padded = std::size_t(chunkSize) + (chunkSize & 1u);
			const std::size_t nextOffset = payloadOffset + padded;
			if (nextOffset > totalSize) {
				break;
			}
			if (device.seek(static_cast<long>(nextOffset), Elv::Io::SeekOrigin::SET) != 0) {
				break;
			}
		}

		const std::size_t padded = std::size_t(chunkSize) + (chunkSize & 1u);
		if (padded > totalSize - payloadOffset) {
			break;
		}
		offset = payloadOffset + padded;
	}

	return metadata;
}

} // namespace Audio
} // namespace Media
} // namespace Euph
