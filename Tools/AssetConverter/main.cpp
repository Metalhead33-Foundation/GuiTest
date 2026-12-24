/**
 * @file main.cpp
 * @brief The asset converter's command line (`docs/ASSET_PIPELINE.md` §3.1).
 *
 * ```text
 * AssetConverter to-canonical <source.gltf|.glb|.obj|...> <output-directory>
 * AssetConverter to-gltf <output.gltf> <mesh.lmesh>... [--materials <file.lss>]
 * AssetConverter to-assimp <output> --format <id> <mesh.lmesh>... [--materials <file.lss>]
 * AssetConverter --version
 * ```
 *
 * The tool prints what it wrote and every lossy decision, and exits non-zero on the first
 * failure - the same contract `Tools/ShaderGen` follows, so a build rule can call it.
 */
#include "AssetConvert.hpp"
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// @brief The tool's own version string; a change here is a change of the conversion rules.
constexpr const char* kVersion = "AssetConverter 1.0";

/// @brief Prints the usage text.
void usage(std::ostream& out)
{
	out << "usage: AssetConverter <command> [options]\n"
		   "  to-canonical <source> <output-directory>          glTF/GLB or Assimp file -> "
		   "<stem>.lss, <stem>_<n>.lmesh, <stem>.lskel, <stem>_skin<i>.lskin,\n"
		   "                                                    <stem>_<n>.lmorph, "
		   "<stem>_clip<i>.lanim\n"
		   "  to-gltf <output.gltf> <mesh.lmesh>... [--materials <file.lss>]\n"
		   "        [--skeleton <f.lskel>] [--skin <f.lskin>]... [--morph <f.lmorph>]... "
		   "[--clip <f.lanim>]...\n"
		   "  to-assimp <output> --format <id> <mesh.lmesh>... [--materials <file.lss>]\n"
		   "        [--skeleton <f.lskel>] [--skin <f.lskin>]... [--clip <f.lanim>]...\n"
		   "  expand-visemes <out.lanim> --track <f.lvis> --map <f.lvmap> --morph <f.lmorph>\n"
		   "        [--name <clip>]\n"
		   "  --version\n";
}

/// @brief Prints a report's lines and, when set, its error.
/// @param report Report to print.
/// @return True when the report succeeded.
bool printReport(const AssetConvert::ConversionReport& report)
{
	for (const std::string& line : report.lines)
		std::cout << line << '\n';
	if (!report.ok())
		std::cerr << "AssetConverter: " << report.error << '\n';
	return report.ok();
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

	const std::string command = arguments.front();
	std::vector<fs::path> inputs;
	fs::path materials;
	fs::path skeleton;
	fs::path track;
	fs::path map;
	std::string clipName;
	std::vector<fs::path> skins;
	std::vector<fs::path> morphs;
	std::vector<fs::path> clips;
	std::string format = "obj";
	std::vector<std::string> positional;
	for (std::size_t index = 1; index < arguments.size(); ++index) {
		const std::string& argument = arguments[index];
		if (argument == "--materials" && index + 1 < arguments.size()) {
			materials = arguments[++index];
		} else if (argument == "--format" && index + 1 < arguments.size()) {
			format = arguments[++index];
		} else if (argument == "--skeleton" && index + 1 < arguments.size()) {
			skeleton = arguments[++index];
		} else if (argument == "--skin" && index + 1 < arguments.size()) {
			skins.emplace_back(arguments[++index]);
		} else if (argument == "--morph" && index + 1 < arguments.size()) {
			morphs.emplace_back(arguments[++index]);
		} else if (argument == "--clip" && index + 1 < arguments.size()) {
			clips.emplace_back(arguments[++index]);
		} else if (argument == "--track" && index + 1 < arguments.size()) {
			track = arguments[++index];
		} else if (argument == "--map" && index + 1 < arguments.size()) {
			map = arguments[++index];
		} else if (argument == "--name" && index + 1 < arguments.size()) {
			clipName = arguments[++index];
		} else if (argument.rfind("--", 0) == 0) {
			std::cerr << "AssetConverter: unknown option '" << argument << "'\n";
			return 1;
		} else {
			positional.push_back(argument);
		}
	}

	if (command == "to-canonical") {
		if (positional.size() != 2) {
			std::cerr << "AssetConverter: to-canonical takes <source> <output-directory>\n";
			return 1;
		}
		AssetConvert::ConversionReport report;
		const bool ok = AssetConvert::toCanonical(positional[0], positional[1], report);
		return printReport(report) && ok ? 0 : 1;
	}

	if (command == "expand-visemes") {
		if (positional.size() != 1 || track.empty() || map.empty() || morphs.empty()) {
			std::cerr << "AssetConverter: expand-visemes takes <out.lanim> --track <f.lvis> "
						 "--map <f.lvmap> --morph <f.lmorph> [--name <clip>]\n";
			return 1;
		}
		AssetConvert::ConversionReport report;
		const bool ok = AssetConvert::expandVisemes(track, map, morphs.front(), positional.front(),
											clipName, report);
		return printReport(report) && ok ? 0 : 1;
	}

	if (command == "to-gltf" || command == "to-assimp") {
		if (positional.size() < 2) {
			std::cerr << "AssetConverter: " << command
					  << " takes <output> and at least one .lmesh\n";
			return 1;
		}
		const fs::path output = positional.front();
		for (std::size_t index = 1; index < positional.size(); ++index)
			inputs.emplace_back(positional[index]);
		AssetConvert::CanonicalAssets assets;
		assets.meshes = inputs;
		assets.materials = materials;
		assets.skeleton = skeleton;
		assets.skins = skins;
		assets.morphs = morphs;
		assets.clips = clips;
		AssetConvert::ConversionReport report;
		const bool ok = command == "to-gltf"
							? AssetConvert::toGltf(assets, output, report)
							: AssetConvert::toAssimp(assets, output, format, report);
		return printReport(report) && ok ? 0 : 1;
	}

	std::cerr << "AssetConverter: unknown command '" << command << "'\n";
	usage(std::cerr);
	return 1;
}
