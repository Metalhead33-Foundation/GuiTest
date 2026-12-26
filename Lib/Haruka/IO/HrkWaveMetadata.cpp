#include <Haruka/IO/HrkWaveMetadata.hpp>
#include <Euphemy/Media/Audio/EuphWaveMetadata.hpp>

namespace Hrk {

WaveLoopInfo parseWaveLoopInfo(std::span<const std::byte> riff) noexcept
{
	WaveLoopInfo info;
	try {
		const Euph::Media::Audio::WaveMetadata parsed = Euph::Media::Audio::parseWaveMetadata(riff);
		if (parsed.loops.empty()) {
			return info;
		}
		const auto& first = parsed.loops.front();
		info.loopStart = first.startFrame;
		info.loopEnd = first.endFrame;
		info.loopCount = first.playCount;
		info.valid = info.loopEnd > info.loopStart;
	} catch (...) {
		return WaveLoopInfo{};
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
