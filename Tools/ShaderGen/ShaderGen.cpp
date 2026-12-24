/**
 * @file ShaderGen.cpp
 * @brief Build-time shader compiler and embedder (`offline-shaders-experiment`).
 *
 * One run reads a manifest, compiles every entry with the compiler that language
 * calls for, validates and optimizes the result, and writes two files into the build
 * tree: byte arrays for Lotte to link (`LotteShaders.cpp`) and the declarations that
 * go with them (`LotteShaders.hpp`).
 *
 * @section shadergen_why Why a tool and not qmake rules
 *
 * The interesting part of shader compilation is not "run dxc"; it is validating the
 * module, optimizing it with the same SPIRV-Tools the rest of the tree uses, and
 * turning it into C++ without a second, duplicated format description. That logic
 * wants a language with a debugger, so it lives here in C++ and qmake only runs it.
 *
 * @section shadergen_inputs Inputs and outputs
 *
 * @code{.sh}
 * ShaderGen <manifest> <output-dir> [--dxc <path>] [--naga <path>] [--debug-info]
 * @endcode
 *
 * The output directory receives `LotteShaders.cpp`, `LotteShaders.hpp` and the
 * intermediate modules under `spirv/<name>.spv` (kept because a disassembly of what
 * actually shipped is the first thing anyone wants when a shader misbehaves).
 *
 * @note The tool exits non-zero on the first failure - a missing compiler, a
 * diagnostic from dxc/naga, an invalid or unoptimizable module - so a broken shader
 * stops the build instead of producing a binary that renders nothing.
 */
#include <spirv-tools/libspirv.h>
#include <spirv-tools/libspirv.hpp>
#include <spirv-tools/optimizer.hpp>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;

/** @brief One manifest line: everything needed to produce and name a module. */
struct Entry {
	std::string name;                 ///< `gui.colour.vert`
	std::string language;             ///< `hlsl` or `wgsl`
	std::string stage;                ///< `vertex`, `fragment`, ...
	std::string entry;                ///< `main`
	std::string file;                 ///< relative to the manifest's directory
	std::vector<std::uint32_t> words; ///< filled in as the run proceeds
	std::size_t rawBytes = 0;         ///< size before `-O`, for the report
};

/** @brief The `dxc` the build was configured with (`None` means look it up on PATH). */
#ifndef SHADERGEN_DXC
#define SHADERGEN_DXC "dxc"
#endif
/** @brief The `naga` the build was configured with (a host tool, never vendored). */
#ifndef SHADERGEN_NAGA
#define SHADERGEN_NAGA "naga"
#endif

/** @brief Everything the tool was told on the command line. */
struct Options {
	fs::path manifest;
	fs::path outputDirectory;
	std::string dxc = SHADERGEN_DXC;
	std::string naga = SHADERGEN_NAGA;
	bool debugInfo = false;
};

/** @brief Splits a manifest line into whitespace-separated fields. */
std::vector<std::string> splitFields(const std::string& line)
{
	std::vector<std::string> fields;
	std::size_t position = 0;
	while (position < line.size()) {
		while (position < line.size() && std::isspace(static_cast<unsigned char>(line[position]))) {
			++position;
		}
		const std::size_t start = position;
		while (position < line.size() && !std::isspace(static_cast<unsigned char>(line[position]))) {
			++position;
		}
		if (position > start) {
			fields.push_back(line.substr(start, position - start));
		}
	}
	return fields;
}

/**
 * @brief Reads the manifest.
 * @param path Manifest file.
 * @return One entry per non-empty, non-comment line.
 * @throws std::runtime_error When a line does not have exactly five fields.
 */
std::vector<Entry> readManifest(const fs::path& path)
{
	std::ifstream input(path);
	if (!input) {
		throw std::runtime_error("ShaderGen: cannot read manifest '" + path.string() + "'");
	}
	std::vector<Entry> entries;
	std::string line;
	int lineNumber = 0;
	while (std::getline(input, line)) {
		++lineNumber;
		if (const std::size_t comment = line.find('#'); comment != std::string::npos) {
			line.erase(comment);
		}
		const std::vector<std::string> fields = splitFields(line);
		if (fields.empty()) {
			continue;
		}
		if (fields.size() != 5) {
			throw std::runtime_error("ShaderGen: " + path.string() + ":" + std::to_string(lineNumber) +
									 ": expected 'name language stage entry file', got " +
									 std::to_string(fields.size()) + " fields");
		}
		if (fields[3] != "main") {
			throw std::runtime_error("ShaderGen: " + fields[0] + ": entry point must be 'main' ('" +
									 fields[3] + "' cannot be named by Kld::ShaderBinaryDescriptor)");
		}
		entries.push_back(Entry { fields[0], fields[1], fields[2], fields[3], fields[4], {}, 0 });
	}
	if (entries.empty()) {
		throw std::runtime_error("ShaderGen: '" + path.string() + "' lists no shaders");
	}
	return entries;
}

/** @brief The dxc profile for a stage, or an empty string when there is none. */
std::string dxcProfile(const std::string& stage)
{
	if (stage == "vertex") {
		return "vs_6_0";
	}
	if (stage == "fragment") {
		return "ps_6_0";
	}
	if (stage == "compute") {
		return "cs_6_0";
	}
	if (stage == "geometry") {
		return "gs_6_0";
	}
	if (stage == "tess-control") {
		return "hs_6_0";
	}
	if (stage == "tess-evaluation") {
		return "ds_6_0";
	}
	return {};
}

/** @brief The `Kld::ShaderStage` enumerator a manifest stage name maps to. */
std::string kaldiStage(const std::string& stage)
{
	if (stage == "vertex") {
		return "Kld::ShaderStage::Vertex";
	}
	if (stage == "fragment") {
		return "Kld::ShaderStage::Fragment";
	}
	if (stage == "geometry") {
		return "Kld::ShaderStage::Geometry";
	}
	if (stage == "tess-control") {
		return "Kld::ShaderStage::TessControl";
	}
	if (stage == "tess-evaluation") {
		return "Kld::ShaderStage::TessEvaluation";
	}
	if (stage == "compute") {
		return "Kld::ShaderStage::Compute";
	}
	throw std::runtime_error("ShaderGen: unknown stage '" + stage + "'");
}

/** @brief Quotes a string for a C++ literal. */
std::string quote(std::string_view text)
{
	std::string out("\"");
	for (const char character : text) {
		if (character == '"' || character == '\\') {
			out.push_back('\\');
		}
		out.push_back(character);
	}
	out.push_back('"');
	return out;
}

/** @brief Turns a manifest name into a C++ identifier fragment. */
std::string symbolOf(const std::string& name, std::size_t index)
{
	std::string symbol("kModule");
	symbol.append(std::to_string(index));
	symbol.append("_");
	for (const char character : name) {
		symbol.push_back(std::isalnum(static_cast<unsigned char>(character)) ? character : '_');
	}
	return symbol;
}

/** @brief Runs one command, returning its exit status (or -1 when it could not run). */
int runCommand(const std::string& command, bool verbose)
{
	if (verbose) {
		std::printf("  $ %s\n", command.c_str());
	}
	std::fflush(stdout);
	const int status = std::system(command.c_str());
	if (status == -1) {
		return -1;
	}
	// `system` returns a wait status; the low byte is what a build log cares about.
	return (status & 0x7F) == 0 ? ((status >> 8) & 0xFF) : -1;
}

/** @brief Returns the first line of a command's combined output. */
std::string firstLineOf(const std::string& command)
{
	std::string text;
	if (FILE* pipe = popen((command + " 2>&1").c_str(), "r")) {
		char buffer[512];
		while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
			text.append(buffer);
			if (text.find('\n') != std::string::npos) {
				break;
			}
		}
		pclose(pipe);
	}
	if (const std::size_t newline = text.find('\n'); newline != std::string::npos) {
		text.erase(newline);
	}
	return text;
}

/** @brief Reads a `.spv` file into words. */
std::vector<std::uint32_t> readWords(const fs::path& path)
{
	std::ifstream input(path, std::ios::binary);
	if (!input) {
		throw std::runtime_error("ShaderGen: cannot read '" + path.string() + "'");
	}
	input.seekg(0, std::ios::end);
	const std::streamoff size = input.tellg();
	input.seekg(0, std::ios::beg);
	if (size <= 0 || size % 4 != 0) {
		throw std::runtime_error("ShaderGen: '" + path.string() + "' is not a whole number of words");
	}
	std::vector<std::uint32_t> words(static_cast<std::size_t>(size) / 4);
	input.read(reinterpret_cast<char*>(words.data()), size);
	return words;
}

/** @brief Writes words back as a `.spv` file. */
void writeWords(const fs::path& path, const std::vector<std::uint32_t>& words)
{
	std::ofstream output(path, std::ios::binary);
	output.write(reinterpret_cast<const char*>(words.data()),
				 static_cast<std::streamsize>(words.size() * sizeof(std::uint32_t)));
}

/**
 * @brief Validates a module against Vulkan 1.0.
 * @return An empty string on success, a description of the failure otherwise.
 */
std::string validate(const std::vector<std::uint32_t>& words)
{
	spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_0);
	tools.SetMessageConsumer([](spv_message_level_t, const char*, const spv_position_t& position,
								const char* message) {
		std::fprintf(stderr, "    spirv-val %zu:%zu: %s\n", position.line, position.column,
					 message != nullptr ? message : "");
	});
	return tools.Validate(words) ? std::string() : std::string("does not validate as Vulkan 1.0 SPIR-V");
}

/**
 * @brief Runs the `-O` pipeline in place.
 * @return False when spirv-opt refused the module.
 */
bool optimize(std::vector<std::uint32_t>& words)
{
	spvtools::Optimizer optimizer(SPV_ENV_VULKAN_1_0);
	optimizer.SetMessageConsumer([](spv_message_level_t, const char*, const spv_position_t&,
									const char* message) {
		if (message != nullptr) {
			std::fprintf(stderr, "    spirv-opt: %s\n", message);
		}
	});
	// The performance pipeline: bytes are not the scarce resource, instructions are.
	optimizer.RegisterPerformancePasses();
	std::vector<std::uint32_t> optimized;
	if (!optimizer.Run(words.data(), words.size(), &optimized) || optimized.empty()) {
		return false;
	}
	words = std::move(optimized);
	return true;
}

/** @brief Quotes a path for the shell the tool is about to run. */
std::string shellQuote(const std::string& text)
{
	std::string out("'");
	for (const char character : text) {
		if (character == '\'') {
			out.append("'\\''");
		} else {
			out.push_back(character);
		}
	}
	out.push_back('\'');
	return out;
}

/** @brief Writes `LotteShaders.hpp`: the declarations Lotte's own code includes. */
void writeHeader(const fs::path& path)
{
	std::ofstream out(path);
	out << "/**\n * @file LotteShaders.hpp\n * @brief Generated by ShaderGen - do not edit.\n */\n"
		   "#ifndef LOTTESHADERS_HPP\n"
		   "#define LOTTESHADERS_HPP\n"
		   "#include <Lotte/GFX/LteEmbeddedShader.hpp>\n"
		   "#include <cstddef>\n"
		   "\n"
		   "namespace Lotte {\n"
		   "namespace Gfx {\n"
		   "namespace detail {\n"
		   "\n"
		   "/** @brief Every embedded module, in manifest order. */\n"
		   "extern const EmbeddedShader kEmbeddedShaders[];\n"
		   "/** @brief Number of entries in kEmbeddedShaders. */\n"
		   "extern const std::size_t kEmbeddedShaderCount;\n"
		   "/** @brief The compilers that produced the modules. */\n"
		   "extern const char kEmbeddedShaderToolchainTag[];\n"
		   "\n"
		   "} // namespace detail\n"
		   "} // namespace Gfx\n"
		   "} // namespace Lotte\n"
		   "\n"
		   "#endif // LOTTESHADERS_HPP\n";
}

/** @brief Writes `LotteShaders.cpp`: the byte arrays and the table over them. */
void writeSource(const fs::path& path, const std::vector<Entry>& entries, const std::string& tag)
{
	std::ofstream out(path);
	out << "/**\n"
		   " * @file LotteShaders.cpp\n"
		   " * @brief Generated by ShaderGen from Lotte/Shaders/shaders.manifest - do not edit.\n"
		   " *\n"
		   " * Each module is a `const std::uint32_t` array, so it lives in read-only data of\n"
		   " * the library and needs neither a file, an allocator nor an initializer at run\n"
		   " * time. Editing this file is pointless: the next build overwrites it.\n"
		   " */\n"
		   "#include \"LotteShaders.hpp\"\n"
		   "\n"
		   "namespace Lotte {\n"
		   "namespace Gfx {\n"
		   "namespace detail {\n"
		   "\n"
		   "namespace {\n"
		   "\n";
	for (std::size_t index = 0; index < entries.size(); ++index) {
		const Entry& entry = entries[index];
		char buffer[32];
		out << "// " << entry.name << " (" << entry.language << ", " << entry.stage << ", "
			<< entry.words.size() * 4 << " bytes)\n";
		out << "const std::uint32_t " << symbolOf(entry.name, index) << "[] = {\n\t";
		for (std::size_t word = 0; word < entry.words.size(); ++word) {
			std::snprintf(buffer, sizeof(buffer), "0x%08Xu,", entry.words[word]);
			out << buffer;
			out << ((word + 1) % 6 == 0 ? "\n\t" : " ");
		}
		out << "\n};\n\n";
	}
	out << "} // namespace\n\n";
	out << "extern const EmbeddedShader kEmbeddedShaders[] = {\n";
	for (std::size_t index = 0; index < entries.size(); ++index) {
		const Entry& entry = entries[index];
		const std::string symbol = symbolOf(entry.name, index);
		out << "\t{ " << quote(entry.name) << ", " << kaldiStage(entry.stage) << ", " << quote(entry.entry)
			<< ", " << quote(entry.language) << ", " << symbol << ", sizeof(" << symbol
			<< ") / sizeof(std::uint32_t) },\n";
	}
	out << "};\n\n"
		   "extern const std::size_t kEmbeddedShaderCount = sizeof(kEmbeddedShaders) / sizeof(kEmbeddedShaders[0]);\n"
		   "\n"
		   "extern const char kEmbeddedShaderToolchainTag[] = "
		<< quote(tag) << ";\n"
					   "\n"
					   "} // namespace detail\n"
					   "} // namespace Gfx\n"
					   "} // namespace Lotte\n";
}

} // namespace

/**
 * @brief Compiles and embeds every module the manifest lists.
 * @param argc Argument count; see the file documentation for the accepted flags.
 * @param argv Argument values.
 * @return 0 on success, 1 on any failure (the reason is printed to `stderr`).
 */
int main(int argc, char** argv)
{
	Options options;
	std::vector<std::string> positional;
	for (int index = 1; index < argc; ++index) {
		const std::string argument = argv[index];
		if (argument == "--dxc" && index + 1 < argc) {
			options.dxc = argv[++index];
		} else if (argument == "--naga" && index + 1 < argc) {
			options.naga = argv[++index];
		} else if (argument == "--debug-info") {
			options.debugInfo = true;
		} else if (argument == "--help" || argument == "-h") {
			std::printf("usage: ShaderGen <manifest> <output-dir> [--dxc <path>] [--naga <path>] "
						"[--debug-info]\n");
			return 0;
		} else {
			positional.push_back(argument);
		}
	}
	if (positional.size() != 2) {
		std::fprintf(stderr, "usage: ShaderGen <manifest> <output-dir> [--dxc <path>] [--naga <path>] "
							"[--debug-info]\n");
		return 1;
	}
	options.manifest = positional[0];
	options.outputDirectory = positional[1];

	try {
		std::vector<Entry> entries = readManifest(options.manifest);
		const fs::path sourceDirectory = options.manifest.parent_path();
		const fs::path spirvDirectory = options.outputDirectory / "spirv";
		fs::create_directories(spirvDirectory);

		const std::string dxcVersion = firstLineOf(options.dxc + " --version");
		const std::string optimizerTag = std::string("spirv-opt ") + spvSoftwareVersionString() + " -O";
		std::printf("ShaderGen: %zu module(s) from %s\n", entries.size(),
					options.manifest.string().c_str());
		if (!dxcVersion.empty()) {
			std::printf("  hlsl: %s\n", dxcVersion.c_str());
		}
		std::printf("  spirv: %s\n", optimizerTag.c_str());

		std::size_t totalBytes = 0;
		for (Entry& entry : entries) {
			const fs::path source = sourceDirectory / entry.file;
			const fs::path binary = spirvDirectory / (entry.name + ".spv");
			std::string command;
			if (entry.language == "hlsl") {
				const std::string profile = dxcProfile(entry.stage);
				if (profile.empty()) {
					throw std::runtime_error("ShaderGen: " + entry.name + ": dxc has no profile for '" +
											 entry.stage + "'");
				}
				command = shellQuote(options.dxc) + " -spirv -T " + profile + " -E " + entry.entry +
						  " -fspv-target-env=vulkan1.0 -I " + shellQuote(sourceDirectory.string()) +
						  (options.debugInfo ? " -Zi" : "") +
						  " -Fo " + shellQuote(binary.string()) + " " + shellQuote(source.string());
			} else if (entry.language == "wgsl") {
				// `--keep-coordinate-space` is the flag the runtime bridge used to clear:
				// `Gfx::ClipSpaceConventions` maps clip space per backend, so a second flip
				// inside the compiler draws the GUI upside down.
				command = shellQuote(options.naga) + " --keep-coordinate-space " +
						  shellQuote(source.string()) + " " + shellQuote(binary.string());
			} else {
				throw std::runtime_error("ShaderGen: " + entry.name + ": unknown language '" +
										 entry.language + "'");
			}
			if (runCommand(command, false) != 0) {
				throw std::runtime_error("ShaderGen: " + entry.name + ": " + entry.language +
										 " rejected '" + entry.file + "'");
			}
			entry.words = readWords(binary);
			entry.rawBytes = entry.words.size() * sizeof(std::uint32_t);
			if (const std::string error = validate(entry.words); !error.empty()) {
				throw std::runtime_error("ShaderGen: " + entry.name + ": compiler output " + error);
			}
			if (!optimize(entry.words)) {
				throw std::runtime_error("ShaderGen: " + entry.name + ": spirv-opt refused the module");
			}
			if (const std::string error = validate(entry.words); !error.empty()) {
				throw std::runtime_error("ShaderGen: " + entry.name + ": optimized module " + error);
			}
			writeWords(binary, entry.words);
			// The optimized blob is also what a human disassembles when something looks
			// wrong on screen, so the build tree keeps it next to the generated sources.
			totalBytes += entry.words.size() * sizeof(std::uint32_t);
			std::printf("  %-16s %-9s %5zu -> %5zu bytes\n", entry.name.c_str(), entry.stage.c_str(),
						entry.rawBytes, entry.words.size() * sizeof(std::uint32_t));
		}

		std::string tag = dxcVersion.empty() ? std::string("dxc") : dxcVersion;
		tag.append(" + ");
		tag.append(optimizerTag);
		if (options.debugInfo)
			tag.append(" + debug-info");
		writeHeader(options.outputDirectory / "LotteShaders.hpp");
		writeSource(options.outputDirectory / "LotteShaders.cpp", entries, tag);
		std::printf("ShaderGen: %zu module(s), %zu bytes embedded into %s\n", entries.size(), totalBytes,
					(options.outputDirectory / "LotteShaders.cpp").string().c_str());
	} catch (const std::exception& error) {
		std::fprintf(stderr, "%s\n", error.what());
		return 1;
	}
	return 0;
}

