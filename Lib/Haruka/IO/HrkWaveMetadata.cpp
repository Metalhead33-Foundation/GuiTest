#include <Haruka/IO/HrkWaveMetadata.hpp>

namespace Hrk {

namespace {

std::uint32_t readLe32(const std::byte* bytes) noexcept
{
	return std::uint32_t(bytes[0]) | (std::uint32_t(bytes[1]) << 8)
		| (std::uint32_t(bytes[2]) << 16) | (std::uint32_t(bytes[3]) << 24);
}

bool tagEquals(const std::byte* bytes, const char* tag) noexcept
{
	for (int index = 0; index < 4; ++index)
		if (std::to_integer<char>(bytes[index]) != tag[index])
			return false;
	return true;
}

} // namespace

WaveLoopInfo parseWaveLoopInfo(std::span<const std::byte> riff) noexcept
{
	WaveLoopInfo info;
	if (riff.size() < 12 || !tagEquals(riff.data(), "RIFF") || !tagEquals(riff.data() + 8, "WAVE"))
		return info;
	std::size_t offset = 12;
	constexpr std::size_t kSmplHeader = 36;
	constexpr std::size_t kLoopEntry = 24;
	while (offset + 8 <= riff.size()) {
		const std::uint32_t size = readLe32(riff.data() + offset + 4);
		const std::size_t payload = offset + 8;
		if (payload + size > riff.size())
			return info;
		if (tagEquals(riff.data() + offset, "smpl")) {
			if (size < kSmplHeader + kLoopEntry)
				return info;
			const std::uint32_t loops = readLe32(riff.data() + payload + 28);
			if (loops == 0)
				return info;
			const std::byte* entry = riff.data() + payload + kSmplHeader;
			const std::uint32_t start = readLe32(entry + 8);
			const std::uint32_t end = readLe32(entry + 12);
			const std::uint32_t playCount = readLe32(entry + 20);
			if (end < start || end == 0xFFFFFFFFu)
				return info;
			info.loopStart = start;
			info.loopEnd = end + 1u;
			info.loopCount = playCount;
			info.valid = info.loopEnd > info.loopStart;
			return info;
		}
		offset = payload + size + (size & 1u);
	}
	return info;
}

std::uint64_t waveFrameAfterLoop(const WaveLoopInfo& loop, std::uint64_t frame,
		std::uint64_t frameCount) noexcept
{
	if (!loop.valid)
		return frame;
	std::uint64_t start = loop.loopStart;
	std::uint64_t end = loop.loopEnd;
	if (frameCount > 0) {
		if (start >= frameCount)
			return frame;
		end = end < frameCount ? end : frameCount;
	}
	if (end <= start || frame < end)
		return frame;
	return start + (frame - start) % (end - start);
}

} // namespace Hrk
