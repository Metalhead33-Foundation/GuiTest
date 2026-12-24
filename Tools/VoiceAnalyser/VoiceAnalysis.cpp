#include "VoiceAnalysis.hpp"
#include <Elvavena/Util/Memory/ElvAllocatorBasic.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <Euphemy/Media/Audio/EuphSoundFile.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory_resource>

namespace VoiceAnalysis {

namespace {

/// @brief Frames the decoder reads per chunk.
constexpr std::uint32_t kDecodeChunkFrames = 4096;

} // namespace

bool decodeToMono(const std::filesystem::path& path, DecodedAudio& audio, std::string& error)
{
	using namespace Euph::Media::Audio;
	audio = DecodedAudio {};
	std::ifstream input(path, std::ios::binary);
	if (!input) {
		error = "cannot read '" + path.string() + "'";
		return false;
	}
	const std::vector<char> raw((std::istreambuf_iterator<char>(input)),
								std::istreambuf_iterator<char>());
	std::vector<std::byte> bytes(raw.size());
	std::memcpy(bytes.data(), raw.data(), raw.size());

	// The same wrapper the tests use: a read-only buffer reports `Mode::READ`, which is the
	// branch `SoundFile` opens with `SFM_READ`.
	auto wrapper = Elv::Util::pmr_make_unique<Euph::Io::ReadOnlyBufferWrapper>(
		std::pmr::get_default_resource(), bytes.data(), bytes.size());
	SoundFile file(Elv::Io::uDevice(std::move(wrapper)));
	const std::uint64_t channels = file.getChannels().var;
	const std::uint64_t rate = file.getFrameRate().var;
	const std::uint64_t frames = file.getFrameNum().var;
	if (channels == 0 || rate == 0 || frames == 0) {
		error = "'" + path.string() + "' has no audio libsndfile can decode";
		return false;
	}
	audio.sampleRate = static_cast<double>(rate);
	audio.durationSeconds = static_cast<double>(frames) / audio.sampleRate;
	audio.samples.reserve(static_cast<std::size_t>(frames));

	std::vector<float> block;
	std::uint64_t done = 0;
	while (done < frames) {
		const std::uint64_t want = std::min<std::uint64_t>(kDecodeChunkFrames, frames - done);
		block.assign(static_cast<std::size_t>(want * channels), 0.0f);
		const std::uint64_t got
			= file.read(block.data(), SampleCount(static_cast<std::uint32_t>(block.size()))).var;
		if (got == 0)
			break;
		const std::uint64_t gotFrames = got / channels;
		for (std::uint64_t frame = 0; frame < gotFrames; ++frame) {
			float sum = 0.0f;
			for (std::uint64_t channel = 0; channel < channels; ++channel)
				sum += block[static_cast<std::size_t>(frame * channels + channel)];
			audio.samples.push_back(sum / static_cast<float>(channels));
		}
		done += gotFrames;
		if (gotFrames < want)
			break;
	}
	if (audio.samples.empty()) {
		error = "'" + path.string() + "' decoded to no samples";
		return false;
	}
	audio.durationSeconds = static_cast<double>(audio.samples.size()) / audio.sampleRate;
	return true;
}

Lotte::Asset::VisemeTrack analyseEnvelope(std::span<const float> monoSamples, double sampleRate,
										  double durationSeconds, const std::string& trackName,
										  const std::string& audioAsset,
										  const AnalysisOptions& options)
{
	Lotte::Asset::VisemeTrack track;
	track.name = trackName;
	track.audioAsset = audioAsset;
	track.duration = static_cast<float>(durationSeconds);
	track.vocabulary = { SilenceViseme, ClosedViseme, OpenViseme };
	if (monoSamples.empty() || sampleRate <= 0.0)
		return track;

	// Round, do not truncate: `0.04f` is a hair under 0.04, and 8000 * 0.04f would otherwise be
	// 319 samples, which shifts every window boundary for the rest of the clip.
	const std::size_t window = std::max<std::size_t>(1,
		static_cast<std::size_t>(std::lround(sampleRate * static_cast<double>(options.windowSeconds))));

	// Pass one: the RMS of every window and the loudest window, for normalisation.
	std::vector<float> levels;
	levels.reserve((monoSamples.size() + window - 1) / window);
	float peak = 0.0f;
	for (std::size_t start = 0; start < monoSamples.size(); start += window) {
		const std::size_t end = std::min(monoSamples.size(), start + window);
		double sum = 0.0;
		for (std::size_t sample = start; sample < end; ++sample)
			sum += static_cast<double>(monoSamples[sample]) * monoSamples[sample];
		const float rms = static_cast<float>(std::sqrt(sum / static_cast<double>(end - start)));
		levels.push_back(rms);
		peak = std::max(peak, rms);
	}
	if (peak <= 0.0f)
		return track;

	// Pass two: normalise against the peak, smooth, and pick the viseme band.
	float smoothed = 0.0f;
	track.keys.reserve(levels.size());
	for (std::size_t index = 0; index < levels.size(); ++index) {
		const float target = levels[index] / peak;
		const float weight = target > smoothed ? options.attack : options.release;
		smoothed += (target - smoothed) * weight;
		Lotte::Asset::VisemeKey key;
		key.time = static_cast<float>((static_cast<double>(index) + 0.5)
									  * static_cast<double>(window) / sampleRate);
		if (smoothed < options.floor) {
			key.viseme = SilenceViseme;
			key.amount = 0.0f;
		} else if (smoothed < options.closedBand) {
			key.viseme = ClosedViseme;
			key.amount = smoothed;
		} else {
			key.viseme = OpenViseme;
			key.amount = std::clamp(smoothed, 0.0f, 1.0f);
		}
		track.keys.push_back(std::move(key));
	}
	return track;
}

} // namespace VoiceAnalysis
