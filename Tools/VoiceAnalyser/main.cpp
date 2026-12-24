/**
 * @file main.cpp
 * @brief The voice analyser's command line (`docs/ASSET_PIPELINE.md` §2.4).
 *
 * ```text
 * VoiceAnalyser <voice> <out.lvis> [--name <track>] [--mode spectral|amplitude]
 *               [--window <ms>] [--floor <0..1>] [--closed <0..1>]
 * VoiceAnalyser --version
 * ```
 *
 * The tool prints what it wrote and exits non-zero on the first failure - the same contract
 * `Tools/ShaderGen` and `Tools/AssetConverter` follow, so a build rule can call it. Two paths
 * write the same `.lvis` record: the spectral one (default) reads the formants and emits six
 * visemes, the amplitude one moves the mouth with the envelope alone (`--mode amplitude`).
 */
#include "VoiceAnalysis.hpp"
#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// @brief The tool's own version string; a change here is a change of the analysis rules.
constexpr const char* kVersion = "VoiceAnalyser 1.0";

/// @brief Prints the usage text.
void usage(std::ostream& out)
{
	out << "usage: VoiceAnalyser <voice> <out.lvis> [options]\n"
		   "  --name <track>      track identity (default: the voice file's stem)\n"
		   "  --mode <m>          spectral (default: formant bands) or amplitude (RMS only)\n"
		   "  --window <ms>       RMS window and key spacing in milliseconds (default: 40)\n"
		   "  --floor <0..1>      below this normalised level the mouth is silent (default: 0.10)\n"
		   "  --closed <0..1>     below this the viseme is the closed one (default: 0.40)\n"
		   "  --version\n";
}

/// @brief Parses a number argument, refusing anything that is not one.
bool parseNumber(const std::string& text, float& out)
{
	char* end = nullptr;
	const float value = std::strtof(text.c_str(), &end);
	if (end == text.c_str() || *end != '\0')
		return false;
	out = value;
	return true;
}

} // namespace

int main(int argc, char** argv)
{
	std::vector<std::string> arguments(argv + 1, argv + argc);
	if (arguments.empty() || arguments.front() == "--help" || arguments.front() == "-h") {
		usage(arguments.empty() ? std::cerr : std::cout);
		return arguments.empty() ? 1 : 0;
	}
	if (arguments.front() == "--version") {
		std::cout << kVersion << '\n';
		return 0;
	}

	VoiceAnalysis::AnalysisOptions options;
	std::string trackName;
	std::string mode = "spectral";
	std::vector<std::string> positional;
	for (std::size_t index = 0; index < arguments.size(); ++index) {
		const std::string& argument = arguments[index];
		float number = 0.0f;
		if (argument == "--name" && index + 1 < arguments.size()) {
			trackName = arguments[++index];
		} else if (argument == "--mode" && index + 1 < arguments.size()) {
			mode = arguments[++index];
		} else if (argument == "--window" && index + 1 < arguments.size()
				   && parseNumber(arguments[index + 1], number) && number > 0.0f) {
			options.windowSeconds = number / 1000.0f;
			++index;
		} else if (argument == "--floor" && index + 1 < arguments.size()
				   && parseNumber(arguments[index + 1], number)) {
			options.floor = number;
			++index;
		} else if (argument == "--closed" && index + 1 < arguments.size()
				   && parseNumber(arguments[index + 1], number)) {
			options.closedBand = number;
			++index;
		} else if (argument.rfind("--", 0) == 0) {
			std::cerr << "VoiceAnalyser: unknown option '" << argument << "'\n";
			return 1;
		} else {
			positional.push_back(argument);
		}
	}
	if (positional.size() != 2) {
		std::cerr << "VoiceAnalyser: needs <voice> and <out.lvis>\n";
		return 1;
	}
	const fs::path voice = positional[0];
	const fs::path output = positional[1];

	VoiceAnalysis::DecodedAudio audio;
	std::string error;
	if (!VoiceAnalysis::decodeToMono(voice, audio, error)) {
		std::cerr << "VoiceAnalyser: " << error << '\n';
		return 1;
	}
	if (mode != "spectral" && mode != "amplitude") {
		std::cerr << "VoiceAnalyser: unknown mode '" << mode << "' (spectral or amplitude)\n";
		return 1;
	}
	const std::string name = trackName.empty() ? voice.stem().string() : trackName;
	const Lotte::Asset::VisemeTrack track = mode == "spectral"
		? VoiceAnalysis::analyseSpectrum(audio.samples, audio.sampleRate, audio.durationSeconds,
										   name, voice.filename().string(), options)
		: VoiceAnalysis::analyseEnvelope(audio.samples, audio.sampleRate, audio.durationSeconds,
										   name, voice.filename().string(), options);

	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const Lotte::Asset::RecordWriteResult written
		= Lotte::Asset::writeVisemeTrack(device, track);
	if (!written.ok()) {
		std::cerr << "VoiceAnalyser: " << written.message << '\n';
		return 1;
	}
	std::vector<std::byte> bytes;
	device.yield(bytes);
	if (output.has_parent_path()) {
		std::error_code ignored;
		fs::create_directories(output.parent_path(), ignored);
	}
	std::ofstream stream(output, std::ios::binary | std::ios::trunc);
	stream.write(reinterpret_cast<const char*>(bytes.data()),
				 static_cast<std::streamsize>(bytes.size()));
	if (!stream) {
		std::cerr << "VoiceAnalyser: cannot write '" << output.string() << "'\n";
		return 1;
	}
	std::cout << "wrote " << output.string() << " (" << mode << ", " << track.keys.size()
			  << " key(s), " << track.duration << " s, vocabulary";
	for (const std::string& viseme : track.vocabulary) {
		std::size_t count = 0;
		for (const Lotte::Asset::VisemeKey& key : track.keys)
			count += key.viseme == viseme ? 1u : 0u;
		std::cout << ' ' << viseme << '=' << count;
	}
	std::cout << ", analysed from " << track.audioAsset << ")\n";
	return 0;
}
