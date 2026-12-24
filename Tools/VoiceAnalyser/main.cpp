/**
 * @file main.cpp
 * @brief The voice analyser's command line (`docs/ASSET_PIPELINE.md` §2.4).
 *
 * ```text
 * VoiceAnalyser <voice> <out.lvis> [--name <track>]
 *               [--mode spectral|amplitude|lpc|rhubarb]
 *               [--window <ms>] [--floor <0..1>] [--closed <0..1>]
 *               [--lpc-ceiling <hz>] [--rhubarb <exe>] [--rhubarb-json <file>]
 *               [--dialog <txt>]
 * VoiceAnalyser --version
 * ```
 *
 * The tool prints what it wrote and exits non-zero on the first failure - the same contract
 * `Tools/ShaderGen` and `Tools/AssetConverter` follow, so a build rule can call it. Four
 * analysers write the same `.lvis` record: the spectral one (default) reads formants off an FFT
 * envelope, `lpc` reads them off an LPC all-pole model, `amplitude` moves the mouth with the
 * envelope alone, and `rhubarb` runs Rhubarb Lip Sync as an external tool and resamples its
 * mouth cues.
 */
#include "VoiceAnalysis.hpp"
#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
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
		   "  --mode <m>          spectral (default: FFT formants), lpc (LPC formants), amplitude\n"
		   "                      (RMS only) or rhubarb (Rhubarb Lip Sync, external tool)\n"
		   "  --window <ms>       RMS window and key spacing in milliseconds (default: 40)\n"
		   "  --floor <0..1>      below this normalised level the mouth is silent (default: 0.10)\n"
		   "  --closed <0..1>     below this the viseme is the closed one (default: 0.40)\n"
		   "  --lpc-ceiling <hz>  LPC formant ceiling, the analysis resamples to twice it\n"
		   "                      (default: 5000 - a male voice; 5500 for a female one)\n"
		   "  --rhubarb <exe>     the rhubarb binary (default: 'rhubarb', looked up on PATH)\n"
		   "  --rhubarb-json <f>  read an existing rhubarb JSON export instead of running the tool\n"
		   "  --dialog <txt>      the line's words, passed to rhubarb as -d (sharper recognition)\n"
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
	std::string rhubarbExecutable = "rhubarb";
	std::string rhubarbJson;
	std::string rhubarbDialog;
	std::vector<std::string> positional;
	for (std::size_t index = 0; index < arguments.size(); ++index) {
		const std::string& argument = arguments[index];
		float number = 0.0f;
		if (argument == "--name" && index + 1 < arguments.size()) {
			trackName = arguments[++index];
		} else if (argument == "--mode" && index + 1 < arguments.size()) {
			mode = arguments[++index];
		} else if (argument == "--rhubarb" && index + 1 < arguments.size()) {
			rhubarbExecutable = arguments[++index];
		} else if (argument == "--rhubarb-json" && index + 1 < arguments.size()) {
			rhubarbJson = arguments[++index];
		} else if (argument == "--dialog" && index + 1 < arguments.size()) {
			rhubarbDialog = arguments[++index];
		} else if (argument == "--lpc-ceiling" && index + 1 < arguments.size()
				   && parseNumber(arguments[index + 1], number) && number > 0.0f) {
			options.lpcCeilingHz = number;
			++index;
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
	if (mode != "spectral" && mode != "amplitude" && mode != "lpc" && mode != "rhubarb") {
		std::cerr << "VoiceAnalyser: unknown mode '" << mode
				  << "' (spectral, lpc, amplitude or rhubarb)\n";
		return 1;
	}
	const std::string name = trackName.empty() ? voice.stem().string() : trackName;

	Lotte::Asset::VisemeTrack track;
	if (mode == "spectral") {
		track = VoiceAnalysis::analyseSpectrum(audio.samples, audio.sampleRate,
											   audio.durationSeconds, name,
											   voice.filename().string(), options);
	} else if (mode == "amplitude") {
		track = VoiceAnalysis::analyseEnvelope(audio.samples, audio.sampleRate,
											   audio.durationSeconds, name,
											   voice.filename().string(), options);
	} else if (mode == "lpc") {
		track = VoiceAnalysis::analyseLpc(audio.samples, audio.sampleRate, audio.durationSeconds,
										  name, voice.filename().string(), options);
	} else {
		// Rhubarb reads WAVE only, so the decoded audio - whatever the source format - is
		// written out as a 16-bit mono WAVE for it; `--rhubarb-json` skips the run and reads an
		// export that already exists.
		std::string text;
		if (rhubarbJson.empty()) {
			const fs::path wav = fs::temp_directory_path()
								 / ("voiceanalyser-" + voice.stem().string() + ".wav");
			if (!VoiceAnalysis::writeWav(wav, audio.samples, audio.sampleRate, error)) {
				std::cerr << "VoiceAnalyser: " << error << '\n';
				return 1;
			}
			const bool ran = VoiceAnalysis::runRhubarb(rhubarbExecutable, wav, rhubarbDialog, text, error);
			std::error_code ignored;
			fs::remove(wav, ignored);
			if (!ran) {
				std::cerr << "VoiceAnalyser: " << error << '\n';
				return 1;
			}
		} else {
			std::ifstream input(rhubarbJson, std::ios::binary);
			if (!input) {
				std::cerr << "VoiceAnalyser: cannot read '" << rhubarbJson << "'\n";
				return 1;
			}
			text.assign((std::istreambuf_iterator<char>(input)),
						std::istreambuf_iterator<char>());
		}
		std::vector<VoiceAnalysis::RhubarbCue> cues;
		double duration = 0.0;
		if (!VoiceAnalysis::parseRhubarbJson(text, cues, duration, error)) {
			std::cerr << "VoiceAnalyser: " << error << '\n';
			return 1;
		}
		if (!(duration > 0.0))
			duration = audio.durationSeconds;
		track = VoiceAnalysis::analyseRhubarbCues(cues, audio.samples, audio.sampleRate,
																		  duration, name, voice.filename().string(), options);
	}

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
