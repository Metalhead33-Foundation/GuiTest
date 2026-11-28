/**
 * @file LtePipeline.cpp
 * @brief Implements shader compilation and pipeline ownership declared in LtePipeline.hpp.
 *
 * Shader compilation is a call into the Naga C ABI
 * (`NagaBridge/include/NagaBridge.h`). Naga is the WGSL front end of the wgpu
 * project; the bridge is the only Rust in the build, and this file is the only
 * place in Lotte that touches it.
 *
 * Three details are easy to get wrong and are therefore stated here:
 *
 *  - **One stage per call.** Naga's SPIR-V writer takes a `PipelineOptions` that
 *    selects a single entry point, so `compileShaderProgram()` runs the bridge
 *    once per stage instead of linking stages together. A WGSL module is one
 *    stage; there is nothing to link.
 *  - **No coordinate flip.** The bridge clears Naga's `ADJUST_COORDINATE_SPACE`
 *    writer flag, because `Gfx::ClipSpaceConventions` already maps the engine's
 *    top-left pixel space onto each backend. Letting Naga flip `y` as well draws
 *    the GUI upside down on Vulkan.
 *  - **`#include` is Lotte's job.** WGSL has no preprocessor, so the includes are
 *    expanded here, before the source reaches Naga.
 */
#include "LtePipeline.hpp"
#include "LteShaderCache.hpp"
#include "LteSpirvOptimizer.hpp"
#include <NagaBridge.h>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace Lotte {
namespace Gfx {

ShaderIncludeResolver::~ShaderIncludeResolver() = default;

IoShaderIncludeResolver::IoShaderIncludeResolver(Elv::Io::System& iosys, std::string_view directory)
	: iosys_(&iosys)
	, directory_(directory)
{
}

bool IoShaderIncludeResolver::resolve(std::string_view name, std::string_view, std::string& outSource)
{
	std::string path(directory_);
	path.append(name);
	if (!iosys_->exists(path.c_str())) {
		return false;
	}
	// The I/O device owns the bytes; copy them into the caller's string so the
	// resolver stays independent of device lifetime.
	auto device = iosys_->openUnique(path.c_str(), Elv::Io::Mode::READ);
	if (!device) {
		return false;
	}
	const std::vector<std::byte> bytes = device->readAllAsVector<std::byte>();
	outSource.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	return true;
}

ShaderBinary::ShaderBinary()
	: stage_(Kld::ShaderStage::Vertex)
{
}

ShaderBinary::ShaderBinary(Kld::ShaderStage stage, std::vector<uint32_t> words)
	: stage_(stage)
	, words_(std::move(words))
{
}

Kld::ShaderBinaryDescriptor ShaderBinary::descriptor() const noexcept
{
	Kld::ShaderBinaryDescriptor descriptor{};
	descriptor.stage = stage_;
	descriptor.spirv = words_.data();
	descriptor.wordCount = words_.size();
	return descriptor;
}

Pipeline::Pipeline() = default;

Pipeline::Pipeline(std::vector<ShaderBinary> shaderBinaries,
				   std::vector<Kld::AttributeDescriptor> attributes,
				   std::size_t stride)
	: shaderBinaries_(std::move(shaderBinaries))
	, attributes_(std::move(attributes))
	, stride_(stride)
{
}

Kld::VertexDescriptor Pipeline::vertexInput() const noexcept
{
	Kld::VertexDescriptor descriptor{};
	descriptor.stride = stride_;
	descriptor.descriptors = std::span<const Kld::AttributeDescriptor>(attributes_.data(), attributes_.size());
	return descriptor;
}

void Pipeline::setVertexAttributes(std::vector<Kld::AttributeDescriptor> attributes, std::size_t stride)
{
	attributes_ = std::move(attributes);
	stride_ = stride;
}

std::vector<Kld::ShaderBinaryDescriptor> Pipeline::shaderDescriptors() const
{
	std::vector<Kld::ShaderBinaryDescriptor> descriptors;
	descriptors.reserve(shaderBinaries_.size());
	for (const ShaderBinary& binary : shaderBinaries_) {
		descriptors.push_back(binary.descriptor());
	}
	return descriptors;
}

const ShaderBinary* Pipeline::findStage(Kld::ShaderStage stage) const noexcept
{
	for (const ShaderBinary& binary : shaderBinaries_) {
		if (binary.stage() == stage) {
			return &binary;
		}
	}
	return nullptr;
}

namespace {

// ─────────────────────────────────────────────────────────────────────────────
// Naga plumbing
// ─────────────────────────────────────────────────────────────────────────────

/**
 * @brief Maps a Kaldi stage onto the bridge's stage ids.
 * @return @c false for a stage Naga cannot express (geometry, tessellation).
 */
bool toNagaStage(Kld::ShaderStage stage, uint32_t& outStage)
{
	switch (stage) {
		case Kld::ShaderStage::Vertex: outStage = NAGA_BRIDGE_STAGE_VERTEX; return true;
		case Kld::ShaderStage::Fragment: outStage = NAGA_BRIDGE_STAGE_FRAGMENT; return true;
		case Kld::ShaderStage::Compute: outStage = NAGA_BRIDGE_STAGE_COMPUTE; return true;
		case Kld::ShaderStage::Geometry:
		case Kld::ShaderStage::TessControl:
		case Kld::ShaderStage::TessEvaluation:
			return false;
	}
	return false;
}

/** @brief Copies the bridge's diagnostic into a string and releases it. */
std::string takeMessage(NagaBridgeResult& result)
{
	std::string message;
	if (result.message != nullptr) {
		message.assign(result.message);
		naga_bridge_free_string(result.message);
		result.message = nullptr;
	}
	return message;
}

/** @brief Deepest `#include` nesting accepted before the expansion gives up. */
constexpr int maxIncludeDepth = 16;

/**
 * @brief Expands Lotte's `#include` lines into @p out.
 *
 * WGSL has no preprocessor, so this is the only include mechanism: a line whose
 * first token is `#include "name"` or `#include <name>` is replaced by the
 * resolver's text, recursively. Everything else is copied verbatim.
 *
 * @return @c false when a directive is malformed, no resolver exists, the name
 *         cannot be resolved or the nesting exceeds @ref maxIncludeDepth.
 */
bool expandIncludes(std::string_view source, std::string_view requestingFile,
					ShaderIncludeResolver* resolver, int depth, std::string& out)
{
	if (depth > maxIncludeDepth) {
		return false;
	}
	std::size_t begin = 0;
	while (begin < source.size()) {
		std::size_t end = source.find('\n', begin);
		if (end == std::string_view::npos) {
			end = source.size();
		}
		const std::string_view line = source.substr(begin, end - begin);
		begin = end + 1;

		std::string_view directive = line;
		while (!directive.empty() && (directive.front() == ' ' || directive.front() == '\t'
									  || directive.front() == '\r')) {
			directive.remove_prefix(1);
		}
		if (!directive.starts_with("#include")) {
			out.append(line);
			out.push_back('\n');
			continue;
		}

		std::string_view rest = directive.substr(std::strlen("#include"));
		while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
			rest.remove_prefix(1);
		}
		if (rest.size() < 2) {
			return false;
		}
		const char open = rest.front();
		const char close = open == '"' ? '"' : (open == '<' ? '>' : '\0');
		if (close == '\0') {
			return false;
		}
		const std::size_t closing = rest.find(close, 1);
		if (closing == std::string_view::npos) {
			return false;
		}
		if (resolver == nullptr) {
			return false;
		}
		const std::string_view name = rest.substr(1, closing - 1);
		std::string included;
		if (!resolver->resolve(name, requestingFile, included)) {
			return false;
		}
		if (!expandIncludes(included, name, resolver, depth + 1, out)) {
			return false;
		}
	}
	return true;
}

} // namespace

const char* shaderSourceLanguageName(ShaderSourceLanguage language) noexcept
{
	switch (language) {
		case ShaderSourceLanguage::Wgsl: return "wgsl";
		case ShaderSourceLanguage::Glsl: return "glsl";
	}
	return "wgsl";
}

const char* shaderStageName(Kld::ShaderStage stage) noexcept
{
	switch (stage) {
		case Kld::ShaderStage::Vertex: return "vertex";
		case Kld::ShaderStage::Fragment: return "fragment";
		case Kld::ShaderStage::Geometry: return "geometry";
		case Kld::ShaderStage::TessControl: return "tess-control";
		case Kld::ShaderStage::TessEvaluation: return "tess-evaluation";
		case Kld::ShaderStage::Compute: return "compute";
	}
	return "unknown";
}

std::string shaderToolchainTag()
{
	// Everything that decides how a module is written: the bridge ABI, the Naga
	// version behind it, and the target the writer is pinned to. `naga_bridge_abi_version`
	// is what would catch a *layout* change in the C ABI, which no version string
	// can; the Naga version catches a compiler upgrade.
	std::string tag("naga ");
	tag.append(naga_bridge_version());
	tag.append(" bridge-abi ");
	tag.append(std::to_string(naga_bridge_abi_version()));
	tag.append(" vulkan-spirv1.0 ");
	// The optimizer is part of the identity: an SPIRV-Tools upgrade changes the
	// bytes of every module, so it has to invalidate the entries the old one wrote.
	tag.append(spirvOptimizerTag());
	return tag;
}

std::vector<ShaderBinary> compileShaderProgram(ShaderIncludeResolver* includes,
											   std::span<const ShaderStageSource> stages,
											   const ShaderCompileOptions& options,
										   ShaderCache* cache)
{
	if (stages.empty()) {
		throw std::invalid_argument("Lotte::Gfx::compileShaderProgram: no shader stages were supplied");
	}

	// The bridge reads these through raw pointers for the duration of one call,
	// so they have to outlive the loop body that fills the request.
	const std::string entryPoint(options.entryPoint);
	const uint32_t language = options.language == ShaderSourceLanguage::Wgsl
								  ? NAGA_BRIDGE_LANGUAGE_WGSL
								  : NAGA_BRIDGE_LANGUAGE_GLSL;
	// Fixed for the lifetime of the process, so it is asked for once instead of
	// once per stage.
	const std::string toolchainTag = cache != nullptr ? shaderToolchainTag() : std::string();

	std::vector<ShaderBinary> binaries;
	binaries.reserve(stages.size());
	std::vector<Kld::ShaderStage> seenStages;
	seenStages.reserve(stages.size());

	for (const ShaderStageSource& stage : stages) {
		if (stage.source.empty()) {
			throw std::invalid_argument(std::string("Lotte::Gfx::compileShaderProgram: empty ") +
										shaderStageName(stage.stage) + " stage source");
		}
		for (Kld::ShaderStage previous : seenStages) {
			if (previous == stage.stage) {
				throw std::invalid_argument(std::string("Lotte::Gfx::compileShaderProgram: duplicate ") +
											shaderStageName(stage.stage) + " stage");
			}
		}
		seenStages.push_back(stage.stage);

		uint32_t nagaStage = 0;
		if (!toNagaStage(stage.stage, nagaStage)) {
			throw std::invalid_argument(std::string("Lotte::Gfx::compileShaderProgram: Naga cannot compile the ") +
										shaderStageName(stage.stage) +
										" stage; it knows vertex, fragment and compute only");
		}

		std::string expanded;
		if (!expandIncludes(stage.source, stage.debugName, includes, 0, expanded)) {
			std::string message = "Lotte::Gfx::compileShaderProgram: could not expand the ";
			message.append(shaderStageName(stage.stage));
			message.append(" stage");
			if (!stage.debugName.empty()) {
				message.append(" (");
				message.append(stage.debugName);
				message.append(")");
			}
			message.append(": an #include directive is unresolved (missing resolver, unknown name "
						   "or nesting deeper than ");
			message.append(std::to_string(maxIncludeDepth));
			message.append(")");
			throw std::runtime_error(message);
		}

		// The cache is keyed by the expanded text, so it can only be consulted
		// after the includes - and the expansion is done once, for both paths.
		ShaderId id;
		if (cache != nullptr) {
			ShaderCacheKey key;
			key.language = options.language;
			key.stage = stage.stage;
			key.entryPoint = entryPoint;
			key.source = expanded;
			key.generateDebugInfo = options.generateDebugInfo;
			key.debugName = stage.debugName;
			id = computeShaderId(key, toolchainTag);

			std::vector<std::byte> cached;
			if (cache->load(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, cached)) {
				// A hit skips Naga completely; the words are the module itself.
				std::vector<uint32_t> words(cached.size() / sizeof(uint32_t));
				std::memcpy(words.data(), cached.data(), cached.size());
				binaries.emplace_back(stage.stage, std::move(words));
				continue;
			}
		}

		const std::string debugName(stage.debugName);
		NagaBridgeCompileRequest request{};
		request.source = expanded.data();
		request.sourceLength = expanded.size();
		request.fileName = debugName.empty() ? nullptr : debugName.c_str();
		request.entryPoint = entryPoint.c_str();
		request.language = language;
		request.stage = nagaStage;
		request.flags = options.generateDebugInfo ? NAGA_BRIDGE_FLAG_DEBUG_INFO : 0u;

		const auto compileStarted = std::chrono::steady_clock::now();
		NagaBridgeResult result = naga_bridge_compile(&request);
		if (cache != nullptr) {
			cache->addCompileTime(std::chrono::duration_cast<std::chrono::nanoseconds>(
				std::chrono::steady_clock::now() - compileStarted));
		}
		if (result.status != NAGA_BRIDGE_STATUS_OK) {
			std::string message = "Lotte::Gfx: failed to compile the ";
			message.append(shaderStageName(stage.stage));
			message.append(" stage");
			if (!debugName.empty()) {
				message.append(" (");
				message.append(debugName);
				message.append(")");
			}
			message.append(":\n");
			message.append(takeMessage(result));
			throw std::runtime_error(message);
		}

		std::vector<uint32_t> words;
		if (result.words != nullptr && result.wordCount != 0) {
			words.assign(result.words, result.words + result.wordCount);
		}
		naga_bridge_free_words(result.words, result.wordCount);
		if (words.empty()) {
			throw std::runtime_error(std::string("Lotte::Gfx::compileShaderProgram: Naga produced no SPIR-V for the ") +
									 shaderStageName(stage.stage) + " stage");
		}
		// Optimize before the cache is offered the bytes: a stored entry is then
		// already optimized, and a warm start never runs spirv-opt either. A module
		// spirv-opt refuses is used as Naga wrote it - optimization is never allowed
		// to fail a compile.
		SpirvOptimization optimization = optimizeSpirv(words);
		if (optimization.optimized) {
			words = std::move(optimization.words);
		}
		if (cache != nullptr) {
			// Offer the fresh module. A store that fails is counted inside the cache
			// and must not fail the compile that produced the bytes.
			cache->store(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV,
						 std::as_bytes(std::span<const uint32_t>(words.data(), words.size())));
		}
		binaries.emplace_back(stage.stage, std::move(words));
	}
	return binaries;
}

}
}

