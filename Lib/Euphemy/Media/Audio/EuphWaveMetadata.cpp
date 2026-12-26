#include <Euphemy/Media/Audio/EuphWaveMetadata.hpp>

#include <Elvavena/Util/Core/ElvScopeGuard.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace Euph {
namespace Media {
namespace Audio {

namespace {

constexpr std::uint32_t kMaxMetadataChunkBytes = 16u * 1024u * 1024u;
constexpr std::size_t kSmplHeaderBytes = 36;
constexpr std::size_t kSmplLoopEntryBytes = 24;
constexpr std::size_t kCueEntryBytes = 24;

std::uint32_t readLe32(const std::byte* bytes) noexcept
{
	return std::uint32_t(std::to_integer<unsigned char>(bytes[0]))
		| (std::uint32_t(std::to_integer<unsigned char>(bytes[1])) << 8)
		| (std::uint32_t(std::to_integer<unsigned char>(bytes[2])) << 16)
		| (std::uint32_t(std::to_integer<unsigned char>(bytes[3])) << 24);
}

bool tagEquals(const std::byte* bytes, const char tag[4]) noexcept
{
	return std::memcmp(bytes, tag, 4) == 0;
}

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
	metadata.hasSmpl = true;
	metadata.samplePeriodNs = readLe32(payload.data() + 8);
	metadata.midiUnityNote = readLe32(payload.data() + 12);
	const std::uint32_t loopCount = readLe32(payload.data() + 28);

	std::size_t offset = kSmplHeaderBytes;
	for (std::uint32_t i = 0; i < loopCount && offset + kSmplLoopEntryBytes <= payload.size(); ++i) {
		const std::byte* entry = payload.data() + offset;
		offset += kSmplLoopEntryBytes;

		const std::uint32_t cueId = readLe32(entry);
		const std::uint32_t rawType = readLe32(entry + 4);
		const std::uint32_t start = readLe32(entry + 8);
		const std::uint32_t end = readLe32(entry + 12);
		const std::uint32_t fraction = readLe32(entry + 16);
		const std::uint32_t playCount = readLe32(entry + 20);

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
	metadata.hasCue = true;
	const std::uint32_t cueCount = readLe32(payload.data());

	std::size_t offset = 4;
	for (std::uint32_t i = 0; i < cueCount && offset + kCueEntryBytes <= payload.size(); ++i) {
		const std::byte* entry = payload.data() + offset;
		offset += kCueEntryBytes;

		const std::uint32_t id = readLe32(entry);
		const std::uint32_t position = readLe32(entry + 4);
		const std::uint32_t sampleOffset = readLe32(entry + 20);

		WaveCuePoint& cue = findOrCreateCue(metadata, id);
		cue.position = position;
		cue.sampleOffset = sampleOffset;
	}
}

void parseAdtlListChunk(std::span<const std::byte> payload, WaveMetadata& metadata)
{
	if (payload.size() < 4 || !tagEquals(payload.data(), "adtl")) {
		return;
	}

	std::size_t offset = 4;
	while (offset + 8 <= payload.size()) {
		const std::byte* subId = payload.data() + offset;
		const std::uint32_t subSize = readLe32(payload.data() + offset + 4);
		const std::size_t subPayloadOffset = offset + 8;
		if (subSize > payload.size() - subPayloadOffset) {
			break;
		}

		const std::span<const std::byte> subPayload = payload.subspan(subPayloadOffset, subSize);
		if (tagEquals(subId, "labl") && subPayload.size() >= 4) {
			const std::uint32_t cueId = readLe32(subPayload.data());
			findOrCreateCue(metadata, cueId).label = trimTrailingNuls(subPayload.subspan(4));
		} else if (tagEquals(subId, "note") && subPayload.size() >= 4) {
			const std::uint32_t cueId = readLe32(subPayload.data());
			findOrCreateCue(metadata, cueId).note = trimTrailingNuls(subPayload.subspan(4));
		} else if (tagEquals(subId, "ltxt") && subPayload.size() >= 8) {
			const std::uint32_t cueId = readLe32(subPayload.data());
			findOrCreateCue(metadata, cueId).sampleLength = readLe32(subPayload.data() + 4);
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
	WaveMetadata metadata;
	if (riff.size() < 12 || !tagEquals(riff.data(), "RIFF") || !tagEquals(riff.data() + 8, "WAVE")) {
		return metadata;
	}

	std::size_t offset = 12;
	while (offset + 8 <= riff.size()) {
		const std::byte* chunkId = riff.data() + offset;
		const std::uint32_t chunkSize = readLe32(riff.data() + offset + 4);
		const std::size_t payloadOffset = offset + 8;
		if (chunkSize > riff.size() - payloadOffset) {
			break;
		}

		const std::span<const std::byte> payload = riff.subspan(payloadOffset, chunkSize);
		if (tagEquals(chunkId, "smpl")) {
			parseSmplChunk(payload, metadata);
		} else if (tagEquals(chunkId, "cue ")) {
			parseCueChunk(payload, metadata);
		} else if (tagEquals(chunkId, "LIST")) {
			parseAdtlListChunk(payload, metadata);
		}

		const std::size_t padded = std::size_t(chunkSize) + (chunkSize & 1u);
		if (padded > riff.size() - payloadOffset) {
			break;
		}
		offset = payloadOffset + padded;
	}

	return metadata;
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

	std::array<std::byte, 12> riffHeader{};
	if (device.read(riffHeader.data(), 1u, riffHeader.size()) != riffHeader.size()) {
		return metadata;
	}
	if (!tagEquals(riffHeader.data(), "RIFF") || !tagEquals(riffHeader.data() + 8, "WAVE")) {
		return metadata;
	}

	std::size_t offset = 12;
	while (offset + 8 <= totalSize) {
		std::array<std::byte, 8> chunkHeader{};
		if (device.read(chunkHeader.data(), 1u, chunkHeader.size()) != chunkHeader.size()) {
			break;
		}

		const std::uint32_t chunkSize = readLe32(chunkHeader.data() + 4);
		const std::size_t payloadOffset = offset + 8;
		if (chunkSize > totalSize - payloadOffset) {
			break;
		}

		const bool wantChunk = tagEquals(chunkHeader.data(), "smpl")
			|| tagEquals(chunkHeader.data(), "cue ")
			|| tagEquals(chunkHeader.data(), "LIST");

		if (wantChunk && chunkSize <= kMaxMetadataChunkBytes) {
			std::vector<std::byte> payload(chunkSize);
			if (chunkSize > 0 && device.read(payload.data(), 1u, chunkSize) != chunkSize) {
				break;
			}
			if (tagEquals(chunkHeader.data(), "smpl")) {
				parseSmplChunk(payload, metadata);
			} else if (tagEquals(chunkHeader.data(), "cue ")) {
				parseCueChunk(payload, metadata);
			} else if (tagEquals(chunkHeader.data(), "LIST")) {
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
