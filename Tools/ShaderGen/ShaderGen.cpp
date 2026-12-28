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
 *          [--baseline <stats-file>] [--write-stats <stats-file>]
 * @endcode
 *
 * The output directory receives `LotteShaders.cpp`, `LotteShaders.hpp` and the
 * intermediate modules under `spirv/<name>.spv` (kept because a disassembly of what
 * actually shipped is the first thing anyone wants when a shader misbehaves).
 *
 * @note The tool exits non-zero on the first failure - a missing compiler, a
 * diagnostic from dxc/naga, an invalid or unoptimizable module - so a broken shader
 * stops the build instead of producing a binary that renders nothing.
 *
 * @section shadergen_stats The per-module review report
 *
 * After the module is optimized, the tool analyses it and prints one statistics line
 * per module: the instruction count of the optimized SPIR-V, the resource/binding
 * count, the stage input and output counts, the module length in 32-bit words, and the
 * size of the GLSL and HLSL text SPIRV-Cross produces from it (the two backend texts
 * the tree's GL and D3D backends compile). Bytes are what the old line reported; the
 * optimizer's own comment says the scarce resource is instructions, so the report says
 * both. `--write-stats <file>` saves the run as a baseline and `--baseline <file>`
 * prints each module's delta against a saved one.
 *
 * @note The report is for review, never a gate: `spirv-opt`, SPIRV-Cross and the driver
 * each produce their own final mix, so a number here is a signal to look at a diff, not
 * a build condition. Nothing in @ref shadergen_stats fails the run.
 */
#include <spirv-tools/libspirv.h>
#include <spirv-tools/libspirv.hpp>
#include <spirv-tools/optimizer.hpp>
#include <spirv_cross/spirv_glsl.hpp>
#include <spirv_cross/spirv_hlsl.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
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
	bool spvOnly = false;
	std::string outputStem = "LotteShaders";
	std::string namespaceName = "Lotte::Gfx::detail";
	std::string symbolPrefix = "kEmbeddedShader";
	/// @brief Statistics file to diff this run against (`--baseline`); empty for none.
	fs::path baseline;
	/// @brief Where to save this run's statistics (`--write-stats`); empty for nowhere.
	fs::path writeStats;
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

/** @brief One module's review numbers: analysed counts plus the cross-compiled text sizes. */
struct Statistics {
	int instructions = 0;      ///< SPIR-V instructions in the optimized module.
	std::size_t resources = 0; ///< Images, samplers, uniform/storage buffers and storage images.
	std::size_t inputs = 0;    ///< Stage input variables.
	std::size_t outputs = 0;   ///< Stage output variables.
	std::size_t words = 0;     ///< Module length in 32-bit words.
	std::size_t glslBytes = 0; ///< SPIRV-Cross GLSL text size; 0 when it refuses the module.
	std::size_t hlslBytes = 0; ///< SPIRV-Cross HLSL (SM 5.0) text size; 0 when it refuses.
};

/** @brief Counts the instructions of a SPIR-V module by walking its word stream. */
int countInstructions(const std::vector<std::uint32_t>& words)
{
	int count = 0;
	std::size_t position = 5; // the five-word header is not an instruction
	while (position < words.size()) {
		const std::size_t wordCount = words[position] >> 16;
		if (wordCount == 0 || position + wordCount > words.size()) {
			break;
		}
		++count;
		position += wordCount;
	}
	return count;
}

/**
 * @brief Analyses one optimized module for the review report.
 * @param words The optimized SPIR-V module, already validated.
 * @return The instruction, resource, interface and text-size numbers.
 *
 * The instruction count comes from the module's own word stream. The resource and interface
 * counts are SPIRV-Cross's reflection - the GLSL compiler every module must translate through,
 * so it is the common denominator - and the GLSL text is produced the way
 * `GlSpirvShader` produces it (dummy samplers for image queries, combined image samplers),
 * HLSL the way `D3DSPirvShader` does (Shader Model 5.0). A translation that throws leaves its
 * size at `0`: the report never fails the build.
 */
Statistics analyse(const std::vector<std::uint32_t>& words)
{
	Statistics stats;
	stats.words = words.size();
	stats.instructions = countInstructions(words);
	try {
		spirv_cross::CompilerGLSL glsl(words.data(), words.size());
		spirv_cross::CompilerGLSL::Options glslOptions;
		glslOptions.vulkan_semantics = false;
		glsl.set_common_options(glslOptions);
		const spirv_cross::ShaderResources resources = glsl.get_shader_resources();
		stats.resources = resources.sampled_images.size() + resources.separate_images.size()
			+ resources.separate_samplers.size() + resources.uniform_buffers.size()
			+ resources.storage_buffers.size() + resources.storage_images.size();
		stats.inputs = resources.stage_inputs.size();
		stats.outputs = resources.stage_outputs.size();
		glsl.build_dummy_sampler_for_combined_images();
		glsl.build_combined_image_samplers();
		stats.glslBytes = glsl.compile().size();
	} catch (const std::exception&) {
		stats.glslBytes = 0;
	}
	try {
		spirv_cross::CompilerHLSL hlsl(words.data(), words.size());
		spirv_cross::CompilerGLSL::Options glslOptions;
		glslOptions.vulkan_semantics = false;
		hlsl.set_common_options(glslOptions);
		spirv_cross::CompilerHLSL::Options hlslOptions;
		hlslOptions.shader_model = 50;
		hlsl.set_hlsl_options(hlslOptions);
		stats.hlslBytes = hlsl.compile().size();
	} catch (const std::exception&) {
		stats.hlslBytes = 0;
	}
	return stats;
}

/** @brief The statistics a saved baseline holds for one module. */
struct BaselineEntry {
	int instructions = 0;      ///< Instruction count when the baseline was written.
	std::size_t words = 0;     ///< Module length in words.
	std::size_t glslBytes = 0; ///< GLSL text size.
	std::size_t hlslBytes = 0; ///< HLSL text size.
};

/** @brief A saved statistics file, keyed by module name. */
using Baseline = std::map<std::string, BaselineEntry>;

/**
 * @brief Reads a statistics file written by `--write-stats`.
 * @param path File to read; an empty path or a missing file yields an empty baseline.
 * @return One entry per line, `name instructions words glsl-bytes hlsl-bytes`.
 */
Baseline readBaseline(const fs::path& path)
{
	Baseline baseline;
	if (path.empty()) {
		return baseline;
	}
	std::ifstream input(path);
	if (!input) {
		return baseline;
	}
	std::string line;
	while (std::getline(input, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		const std::vector<std::string> fields = splitFields(line);
		if (fields.size() != 5) {
			continue;
		}
		BaselineEntry entry;
		entry.instructions = std::atoi(fields[1].c_str());
		entry.words = static_cast<std::size_t>(std::strtoull(fields[2].c_str(), nullptr, 10));
		entry.glslBytes = static_cast<std::size_t>(std::strtoull(fields[3].c_str(), nullptr, 10));
		entry.hlslBytes = static_cast<std::size_t>(std::strtoull(fields[4].c_str(), nullptr, 10));
		baseline[fields[0]] = entry;
	}
	return baseline;
}

/**
 * @brief Writes this run's statistics in the format @ref readBaseline parses.
 * @param path File to write.
 * @param entries Manifest entries, in manifest order.
 * @param statistics One @ref Statistics per entry.
 */
void writeBaseline(const fs::path& path, const std::vector<Entry>& entries,
				   const std::vector<Statistics>& statistics)
{
	std::ofstream out(path);
	out << "# ShaderGen statistics - generated by --write-stats, read by --baseline\n"
		<< "# name instructions words glsl-bytes hlsl-bytes\n";
	for (std::size_t index = 0; index < entries.size(); ++index) {
		out << entries[index].name << ' ' << statistics[index].instructions << ' '
			<< statistics[index].words << ' ' << statistics[index].glslBytes << ' '
			<< statistics[index].hlslBytes << '\n';
	}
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

std::vector<std::string> splitNamespace(const std::string& ns)
{
	std::vector<std::string> parts;
	std::size_t pos = 0;
	while (pos < ns.size()) {
		const std::size_t next = ns.find("::", pos);
		const std::string part = next == std::string::npos ? ns.substr(pos) : ns.substr(pos, next - pos);
		if (!part.empty()) {
			parts.push_back(part);
		}
		if (next == std::string::npos) {
			break;
		}
		pos = next + 2;
	}
	return parts;
}

std::string includeGuardOf(const std::string& stem)
{
	std::string guard;
	guard.reserve(stem.size() + 4);
	for (const char ch : stem) {
		if (std::isalnum(static_cast<unsigned char>(ch))) {
			guard.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
		} else {
			guard.push_back('_');
		}
	}
	guard.append("_HPP");
	return guard;
}

void writeHeader(const fs::path& path, const Options& options)
{
	const std::string guard = includeGuardOf(options.outputStem);
	const std::vector<std::string> nsParts = splitNamespace(options.namespaceName);
	const bool isDefaultLotte = options.outputStem == "LotteShaders"
		&& options.namespaceName == "Lotte::Gfx::detail"
		&& options.symbolPrefix == "kEmbeddedShader";
	const std::string arraySym = options.symbolPrefix + "s";
	const std::string countSym = options.symbolPrefix + "Count";
	const std::string tagSym = options.symbolPrefix + "ToolchainTag";

	std::ofstream out(path);
	out << "/**\n * @file " << options.outputStem << ".hpp\n"
		<< " * @brief Generated by ShaderGen - do not edit.\n */\n"
		<< "#ifndef " << guard << "\n"
		<< "#define " << guard << "\n"
		<< "#include <Lotte/GFX/LteEmbeddedShader.hpp>\n"
		<< "#include <cstddef>\n";
	if (!isDefaultLotte) {
		out << "#include <span>\n";
	}
	out << "\n";
	for (const std::string& part : nsParts) {
		out << "namespace " << part << " {\n";
	}
	out << "\n"
		<< "/** @brief Every embedded module, in manifest order. */\n"
		<< "extern const ::Lotte::Gfx::EmbeddedShader " << arraySym << "[];\n"
		<< "/** @brief Number of entries in " << arraySym << ". */\n"
		<< "extern const std::size_t " << countSym << ";\n"
		<< "/** @brief The compilers that produced the modules. */\n"
		<< "extern const char " << tagSym << "[];\n";
	if (!isDefaultLotte) {
		out << "\n/** @brief Convenience view ready for `Lotte::Gfx::ShaderLibrary::registerEmbeddedTable`. */\n"
			<< "inline std::span<const ::Lotte::Gfx::EmbeddedShader> embeddedShaders() noexcept\n"
			<< "{\n"
			<< "\treturn { " << arraySym << ", " << countSym << " };\n"
			<< "}\n";
	}
	out << "\n";
	for (auto it = nsParts.rbegin(); it != nsParts.rend(); ++it) {
		out << "} // namespace " << *it << "\n";
	}
	out << "\n#endif // " << guard << "\n";
}

void writeSource(const fs::path& path, const std::vector<Entry>& entries,
				 const std::string& tag, const Options& options)
{
	const std::vector<std::string> nsParts = splitNamespace(options.namespaceName);
	const std::string arraySym = options.symbolPrefix + "s";
	const std::string countSym = options.symbolPrefix + "Count";
	const std::string tagSym = options.symbolPrefix + "ToolchainTag";

	std::ofstream out(path);
	out << "/**\n"
		<< " * @file " << options.outputStem << ".cpp\n"
		<< " * @brief Generated by ShaderGen - do not edit.\n"
		<< " *\n"
		<< " * Each module is a `const std::uint32_t` array, so it lives in read-only data\n"
		<< " * and needs neither a file, an allocator nor an initializer at run time.\n"
		<< " */\n"
		<< "#include \"" << options.outputStem << ".hpp\"\n\n";
	for (const std::string& part : nsParts) {
		out << "namespace " << part << " {\n";
	}
	out << "\nnamespace {\n\n";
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
	out << "extern const ::Lotte::Gfx::EmbeddedShader " << arraySym << "[] = {\n";
	for (std::size_t index = 0; index < entries.size(); ++index) {
		const Entry& entry = entries[index];
		const std::string symbol = symbolOf(entry.name, index);
		out << "\t{ " << quote(entry.name) << ", " << kaldiStage(entry.stage) << ", " << quote(entry.entry)
			<< ", " << quote(entry.language) << ", " << symbol << ", sizeof(" << symbol
			<< ") / sizeof(std::uint32_t) },\n";
	}
	out << "};\n\n"
		<< "extern const std::size_t " << countSym << " = sizeof(" << arraySym << ") / sizeof(" << arraySym << "[0]);\n\n"
		<< "extern const char " << tagSym << "[] = " << quote(tag) << ";\n\n";
	for (auto it = nsParts.rbegin(); it != nsParts.rend(); ++it) {
		out << "} // namespace " << *it << "\n";
	}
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
		} else if (argument == "--spv-only") {
			options.spvOnly = true;
		} else if (argument == "--output-stem" && index + 1 < argc) {
			options.outputStem = argv[++index];
		} else if (argument == "--namespace" && index + 1 < argc) {
			options.namespaceName = argv[++index];
		} else if (argument == "--symbol-prefix" && index + 1 < argc) {
			options.symbolPrefix = argv[++index];
		} else if (argument == "--baseline" && index + 1 < argc) {
			options.baseline = argv[++index];
		} else if (argument == "--write-stats" && index + 1 < argc) {
			options.writeStats = argv[++index];
		} else if (argument == "--help" || argument == "-h") {
			std::printf("usage: ShaderGen <manifest> <output-dir> [--dxc <path>] [--naga <path>] "
						"[--debug-info] [--spv-only] [--output-stem <name>] [--namespace <ns>] "
						"[--symbol-prefix <prefix>] [--baseline <stats-file>] [--write-stats <stats-file>]\n");
			return 0;
		} else {
			positional.push_back(argument);
		}
	}
	if (positional.size() != 2) {
		std::fprintf(stderr, "usage: ShaderGen <manifest> <output-dir> [--dxc <path>] [--naga <path>] "
							"[--debug-info] [--spv-only] [--output-stem <name>] [--namespace <ns>] "
							"[--symbol-prefix <prefix>] [--baseline <stats-file>] [--write-stats <stats-file>]\n");
		return 1;
	}
	options.manifest = positional[0];
	options.outputDirectory = positional[1];

	try {
		std::vector<Entry> entries = readManifest(options.manifest);
		const Baseline baseline = readBaseline(options.baseline);
		std::vector<Statistics> statistics(entries.size());
		const fs::path sourceDirectory = options.manifest.parent_path();
		const fs::path spirvDirectory = options.spvOnly
			? options.outputDirectory : (options.outputDirectory / "spirv");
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
			const Statistics analysed = analyse(entry.words);
			statistics[&entry - entries.data()] = analysed;
			std::printf("  %-16s %-9s %6zu -> %6zu bytes  %5zu w  %5d instr  %3zu res  %2zu in  "
						"%2zu out  %6zu glsl  %6zu hlsl",
						entry.name.c_str(), entry.stage.c_str(), entry.rawBytes,
						entry.words.size() * sizeof(std::uint32_t), analysed.words, analysed.instructions,
						analysed.resources, analysed.inputs, analysed.outputs, analysed.glslBytes,
						analysed.hlslBytes);
			// The delta against a saved baseline is printed for review and never a gate.
			if (const auto found = baseline.find(entry.name); found != baseline.end()) {
				std::printf("  (%+d instr, %+lld glsl, %+lld hlsl)",
							analysed.instructions - found->second.instructions,
							static_cast<long long>(analysed.glslBytes)
								- static_cast<long long>(found->second.glslBytes),
							static_cast<long long>(analysed.hlslBytes)
								- static_cast<long long>(found->second.hlslBytes));
			}
			std::printf("\n");
		}
		if (!options.writeStats.empty()) {
			writeBaseline(options.writeStats, entries, statistics);
			std::printf("ShaderGen: statistics written to %s\n",
						options.writeStats.string().c_str());
		}

		std::string tag = dxcVersion.empty() ? std::string("dxc") : dxcVersion;
		tag.append(" + ");
		tag.append(optimizerTag);
		if (options.debugInfo)
			tag.append(" + debug-info");
		std::size_t totalInstructions = 0;
		for (const Statistics& analysed : statistics) {
			totalInstructions += static_cast<std::size_t>(analysed.instructions);
		}
		if (options.spvOnly) {
			std::printf("ShaderGen: %zu module(s), %zu bytes, %zu instructions written to %s\n",
						entries.size(), totalBytes, totalInstructions,
						spirvDirectory.string().c_str());
		} else {
			const fs::path headerPath = options.outputDirectory / (options.outputStem + ".hpp");
			const fs::path sourcePath = options.outputDirectory / (options.outputStem + ".cpp");
			writeHeader(headerPath, options);
			writeSource(sourcePath, entries, tag, options);
			std::printf("ShaderGen: %zu module(s), %zu bytes, %zu instructions embedded into %s\n",
						entries.size(), totalBytes, totalInstructions,
						sourcePath.string().c_str());
		}
	} catch (const std::exception& error) {
		std::fprintf(stderr, "%s\n", error.what());
		return 1;
	}
	return 0;
}

