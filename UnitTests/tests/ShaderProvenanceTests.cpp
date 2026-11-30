/**
 * @file ShaderProvenanceTests.cpp
 * @brief Re-runs the shader-provenance study as tests, including the failures it documents.
 *
 * `docs/graphics/SHADER_PROVENANCE.md` asked five producers - dxc, glslang (twice: GLSL and
 * HLSL), naga and slangc - plus two LLVM routes to compile the same three probes, then
 * measured what came out. This file turns those measurements into assertions:
 *
 * - the probe sources are checked in under `UnitTests/shaders/provenance/`, in every
 *   language the study measured (HLSL, GLSL, WGSL, Slang and LLVM IR), so "why not both?"
 *   has a file-level answer;
 * - `UnitTests.pro` compiles each probe with each producer the host actually has, exactly
 *   as the note documents (`dxc -T cs_/vs_/ps_6_0`, `glslang -S ...`, `naga --spirv-version
 *   1.0`, `slangc -profile spirv_1_0`, `llc`, `llvm-spirv`), into
 *   `build/.../UnitTests/shaders/provenance/`;
 * - these tests then read the artefacts and check the note's matrix: the module version,
 *   the source language, the capabilities, the SSBO's reflected `(set, binding)`, and the
 *   SPIR-V -> GLSL 4.50 / ESSL 3.10 / HLSL SM 5.0 translations, all in process.
 *
 * ## Failures are the finding
 *
 * Some of these checks describe behaviour that is *broken in the producer*, not in this
 * tree. Slang emits a source-language enumerator and (for the vertex probe) a module version
 * that a Vulkan 1.0 validator rejects; the LLVM routes emit a 1.4 module and an
 * OpenCL-flavoured one. Those cases carry Catch2's `[!shouldfail]` marker:
 *
 * - the suite stays green, because a suite that is red *by design* stops being a signal;
 * - the test turns **red the day the behaviour is fixed**, which is the prompt to update the
 *   note instead of leaving a stale verdict in a Markdown table.
 *
 * Nothing here compiles a shader at run time and nothing here ships: the compilers are host
 * tools invoked at build time by the test project only (`SHADERS.md` rule 4), and a host
 * without one of them simply skips that producer's rows.
 */
#include <catch2/catch_test_macros.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross/spirv.hpp>
#include <spirv_cross/spirv_hlsl.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

/** @brief SPIR-V magic number from the Khronos specification. */
constexpr std::uint32_t spirvMagic = 0x07230203u;
/** @brief Version word the study's Vulkan 1.0 target requires. */
constexpr std::uint32_t spirvVersion10 = 0x00010000u;
/** @brief `OpSource`, whose first operand is the source language. */
constexpr std::uint16_t opSource = 3u;
/** @brief `OpCapability`, whose first operand is the capability. */
constexpr std::uint16_t opCapability = 17u;
/** @brief `Addresses`, OpenCL-only, which Vulkan does not allow. */
constexpr std::uint32_t capabilityAddresses = 4u;
/** @brief `Kernel`, OpenCL-only, which Vulkan does not allow. */
constexpr std::uint32_t capabilityKernel = 6u;

/**
 * @brief One producer the study measured.
 *
 * The two LLVM routes are separate producers because they fail differently: `llc` emits the
 * wrong module *version*, while `llvm-spirv` emits a 1.0 module with the wrong *flavour*
 * (the OpenCL `Kernel`/`Addresses` capabilities).
 */
enum class Producer : std::uint8_t {
	Dxc,         ///< HLSL through Microsoft's dxc, the tree's primary language.
	GlslangGlsl, ///< GLSL through glslang.
	GlslangHlsl, ///< HLSL through glslang's deprecated front end.
	Naga,        ///< WGSL through naga, the second supported language.
	Slang,       ///< Slang, the study's "not a drop-in" candidate.
	Llc,         ///< LLVM IR through `llc`'s SPIR-V backend.
	LlvmSpirv,   ///< LLVM IR through `llvm-spirv`.
	Rust         ///< Rust through rust-gpu's `cargo gpu build` (opt-in, §5.6).
};

/// @brief File-name suffix the build gives a producer's module.
const char* producerSuffix(Producer producer)
{
	switch (producer) {
		case Producer::Dxc: return ".dxc.spv";
		case Producer::GlslangGlsl: return ".glslang.spv";
		case Producer::GlslangHlsl: return ".glslanghlsl.spv";
		case Producer::Naga: return ".naga.spv";
		case Producer::Slang: return ".slang.spv";
		case Producer::Llc: return ".llc.spv";
		case Producer::LlvmSpirv: return ".llvmspirv.spv";
		case Producer::Rust: return ".rust.spv";
	}
	return "";
}

/// @brief Name used in the diagnostics, matching the note's wording.
const char* producerName(Producer producer)
{
	switch (producer) {
		case Producer::Dxc: return "dxc (HLSL)";
		case Producer::GlslangGlsl: return "glslang (GLSL)";
		case Producer::GlslangHlsl: return "glslang (HLSL)";
		case Producer::Naga: return "naga (WGSL)";
		case Producer::Slang: return "slangc (Slang)";
		case Producer::Llc: return "llc (LLVM IR)";
		case Producer::LlvmSpirv: return "llvm-spirv (LLVM IR)";
		case Producer::Rust: return "rust-gpu (Rust)";
	}
	return "";
}

/**
 * @brief Reports whether the build compiled this producer's modules.
 * @return False when the tool was not installed, which skips the producer's rows.
 */
bool producerBuilt(Producer producer)
{
	switch (producer) {
#ifdef KALDI_TEST_HAS_PROVENANCE_DXC
		case Producer::Dxc: return true;
#endif
#ifdef KALDI_TEST_HAS_PROVENANCE_GLSLANG
		case Producer::GlslangGlsl: return true;
		case Producer::GlslangHlsl: return true;
#endif
#ifdef KALDI_TEST_HAS_PROVENANCE_NAGA
		case Producer::Naga: return true;
#endif
#ifdef KALDI_TEST_HAS_PROVENANCE_SLANG
		case Producer::Slang: return true;
#endif
#ifdef KALDI_TEST_HAS_PROVENANCE_LLC
		case Producer::Llc: return true;
#endif
#ifdef KALDI_TEST_HAS_PROVENANCE_LLVM_SPIRV
		case Producer::LlvmSpirv: return true;
#endif
#ifdef KALDI_TEST_HAS_PROVENANCE_RUST
		case Producer::Rust: return true;
#endif
		default: return false;
	}
}

/**
 * @brief One row of the study's matrix, as the note states it.
 *
 * `version` and `sourceLanguage` are what the module header and `OpSource` must say today;
 * `sourceLanguage` is `-1` when the producer emits no `OpSource` at all (naga does not).
 * The three translation flags are the note's §4 columns.
 */
struct Claim {
	Producer producer;     ///< Who produced the module.
	const char* stage;     ///< `comp`, `vert` or `frag`.
	std::uint32_t version; ///< Expected SPIR-V header version word.
	int sourceLanguage;    ///< Expected `OpSource` language, or -1 for none.
	bool vulkan10;         ///< The note's `spirv-val --target-env vulkan1.0` column.
	bool glsl450;          ///< The note's GLSL 4.50 column.
	bool essl320;          ///< The note's ESSL 3.20 column.
	bool hlsl50;           ///< The note's HLSL SM 5.0 column.
};

/// @brief The measured matrix: five producers x three stages, plus the two LLVM routes.
const Claim claims[] = {
	// Producer, stage, version, source language, Vulkan 1.0, GLSL 4.50, ESSL 3.20, HLSL SM 5.0
	{ Producer::GlslangGlsl, "comp", spirvVersion10, 2, true, true, true, true },
	{ Producer::GlslangGlsl, "vert", spirvVersion10, 2, true, true, true, true },
	{ Producer::GlslangGlsl, "frag", spirvVersion10, 2, true, true, true, true },
	{ Producer::GlslangHlsl, "comp", spirvVersion10, 5, true, true, true, true },
	{ Producer::GlslangHlsl, "vert", spirvVersion10, 5, true, true, true, true },
	{ Producer::GlslangHlsl, "frag", spirvVersion10, 5, true, true, true, true },
	{ Producer::Dxc, "comp", spirvVersion10, 5, true, true, true, true },
	{ Producer::Dxc, "vert", spirvVersion10, 5, true, true, true, true },
	{ Producer::Dxc, "frag", spirvVersion10, 5, true, true, true, true },
	{ Producer::Naga, "comp", spirvVersion10, -1, true, true, true, true },
	{ Producer::Naga, "vert", spirvVersion10, -1, true, true, true, true },
	{ Producer::Naga, "frag", spirvVersion10, -1, true, true, true, true },
	// Slang: the compute and fragment modules are valid Vulkan 1.0 with a current validator,
	// even though their `OpSource` names enumerator 11 (see the portability test below). The
	// vertex module is 1.3 because `SV_VertexID` makes it use `BaseVertex`
	// (`OpCapability DrawParameters`), and that is also why it cannot become ESSL.
	{ Producer::Slang, "comp", spirvVersion10, 11, true, true, true, true },
	{ Producer::Slang, "vert", 0x00010300u, 11, false, true, false, true },
	{ Producer::Slang, "frag", spirvVersion10, 11, true, true, true, true },
	// The two LLVM routes, which the note rejects outright.
	{ Producer::Llc, "comp", 0x00010400u, 0, false, true, true, true },
	{ Producer::LlvmSpirv, "comp", spirvVersion10, 0, false, false, false, false },
	// rust-gpu 0.11, opt-in: it always adds `SPV_KHR_vulkan_memory_model`, so the module is
	// 1.3 and belongs to the Vulkan 1.1 tier; `spirv-unknown-vulkan1.0` does not compile at
	// all with an SSBO. It has no `OpSource`, and it translates to all three targets.
	{ Producer::Rust, "comp", 0x00010300u, -1, false, true, true, true },
};

/// @brief Loads one probe module the build emitted.
std::vector<std::uint32_t> loadProbe(const char* stage, Producer producer)
{
	const std::string path = std::string(KALDI_TEST_PROVENANCE_DIR) + "probe." + stage +
							 producerSuffix(producer);
	INFO("module: " << path);
	std::ifstream file(path, std::ios::binary);
	if (!file.good()) {
		FAIL("the build did not produce " << path
										  << " (the producer is missing or its rule was skipped)");
	}
	const std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
								  std::istreambuf_iterator<char>());
	REQUIRE(bytes.size() % sizeof(std::uint32_t) == 0u);
	std::vector<std::uint32_t> words(bytes.size() / sizeof(std::uint32_t));
	std::memcpy(words.data(), bytes.data(), bytes.size());
	return words;
}

/// @brief Walks the instruction stream once, collecting what the header checks need.
class ModuleView
{
public:
	/// @brief Parses a module; the words must already be known to be non-empty.
	///
	/// The words are **copied** on purpose: every use in this file is
	/// `ModuleView view(loadProbe(...))`, and a reference member would dangle the moment that
	/// temporary died (which it did, and produced a "version 75" that no producer emitted).
	explicit ModuleView(std::vector<std::uint32_t> words) : words_(std::move(words))
	{
		for (std::size_t index = 5; index < words_.size();) {
			const std::uint32_t instruction = words_[index];
			const std::uint16_t wordCount = static_cast<std::uint16_t>(instruction >> 16);
			const std::uint16_t opcode = static_cast<std::uint16_t>(instruction & 0xFFFFu);
			if (wordCount == 0 || index + wordCount > words_.size()) break;
			if (opcode == opSource && wordCount >= 3) sourceLanguage_ = words_[index + 1];
			if (opcode == opCapability && wordCount >= 2) capabilities_.push_back(words_[index + 1]);
			index += wordCount;
		}
	}

	/// @brief The header's version word (`0x00010000` for SPIR-V 1.0).
	std::uint32_t version() const { return words_.size() > 1 ? words_[1] : 0u; }
	/// @brief The header's schema word, which is zero for every module a producer emits.
	std::uint32_t schema() const { return words_.size() > 4 ? words_[4] : 0xFFFFFFFFu; }
	/// @brief The `OpSource` language, or `std::nullopt` when the module has no `OpSource`.
	std::optional<std::uint32_t> sourceLanguage() const { return sourceLanguage_; }
	/// @brief Every capability the module declares.
	const std::vector<std::uint32_t>& capabilities() const { return capabilities_; }
	/// @brief True when the module declares @p capability.
	bool hasCapability(std::uint32_t capability) const
	{
		return std::find(capabilities_.begin(), capabilities_.end(), capability) !=
			   capabilities_.end();
	}

private:
	std::vector<std::uint32_t> words_;            ///< The module being viewed, owned.
	std::optional<std::uint32_t> sourceLanguage_; ///< `OpSource` operand, when present.
	std::vector<std::uint32_t> capabilities_;     ///< `OpCapability` operands.
};

/// @brief The result of one translation, with the failure swallowed so a test can assert it.
struct Translation {
	bool ok = false;  ///< True when the cross-compiler accepted the module.
	std::string text; ///< The emitted source, when @ref ok.
};

/**
 * @brief Cross-compiles a module the way the study's `spirv-cross` command does.
 * @param words Module to translate.
 * @param stage Execution model to declare.
 * @param version GLSL version to emit.
 * @param es Emit ESSL instead of desktop GLSL.
 * @return Whether it succeeded, and the text.
 */
Translation translateGlsl(const std::vector<std::uint32_t>& words, Kld::ShaderStage stage,
						  std::uint32_t version, bool es)
{
	const Kld::ShaderBinaryDescriptor binary { stage, words.data(), words.size() };
	GL::GlslOptions options;
	options.version = version;
	options.es = es;
	// The study asks whether the translation succeeds and the slot survives, not what the
	// picture looks like, so the clip-space rewrite stays off and GL semantics are used (which
	// is what `spirv-cross --version 450` does by default).
	options.fixupClipspace = false;
	options.vulkanSemantics = false;
	try {
		return Translation { true, GL::spirvToGlsl(binary, options) };
	} catch (const std::exception&) {
		return Translation {};
	}
}

/// @brief Cross-compiles a module to HLSL Shader Model 5.0 (the note's D3D11 column).
Translation translateHlsl(const std::vector<std::uint32_t>& words)
{
	try {
		spirv_cross::CompilerHLSL compiler(words);
		spirv_cross::CompilerHLSL::Options options;
		options.shader_model = 50;
		compiler.set_hlsl_options(options);
		return Translation { true, compiler.compile() };
	} catch (const std::exception&) {
		return Translation {};
	}
}

/// @brief The result of one validator run, with the first diagnostic kept.
struct Validation {
	bool ok = false;      ///< True when `spirv-val --target-env vulkan1.0` would pass.
	std::string message;  ///< The first diagnostic, when @ref ok is false.
};

/**
 * @brief Validates a module the way `spirv-val --target-env vulkan1.0` does, in process.
 * @param words Module to validate.
 * @return The verdict and, on failure, the validator's first line.
 *
 * This is the same SPIRV-Tools the embedded-shader tests use, so "is it valid Vulkan 1.0" is
 * answered by the validator rather than inferred from the header. That matters: the module
 * version and the source-language enumerator are only two of the things the validator checks,
 * and a claim about validity should come from the thing that decides it.
 */
Validation validateVulkan10(const std::vector<std::uint32_t>& words)
{
	spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_0);
	std::string diagnostics;
	validator.SetMessageConsumer([&diagnostics](spv_message_level_t, const char*,
												const spv_position_t&, const char* message) {
		if (diagnostics.empty() && message != nullptr) diagnostics = message;
	});
	const bool ok = validator.Validate(words.data(), words.size());
	return Validation { ok, diagnostics };
}

/// @brief One reflected descriptor.
struct DescriptorBinding {
	std::uint32_t set = 0;     ///< Vulkan descriptor set.
	std::uint32_t binding = 0; ///< Binding within the set.
};

/// @brief The first storage buffer's `(set, binding)`, or `std::nullopt` when it has none.
std::optional<DescriptorBinding> firstStorageBuffer(const std::vector<std::uint32_t>& words)
{
	try {
		spirv_cross::Compiler compiler(words);
		const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
		if (resources.storage_buffers.empty()) return std::nullopt;
		const spirv_cross::Resource& buffer = resources.storage_buffers.front();
		return DescriptorBinding { compiler.get_decoration(buffer.id, spv::DecorationDescriptorSet),
								   compiler.get_decoration(buffer.id, spv::DecorationBinding) };
	} catch (const std::exception&) {
		return std::nullopt;
	}
}

/// @brief The execution model a probe stage names.
Kld::ShaderStage stageOf(const char* stage)
{
	if (std::strcmp(stage, "vert") == 0) return Kld::ShaderStage::Vertex;
	if (std::strcmp(stage, "frag") == 0) return Kld::ShaderStage::Fragment;
	return Kld::ShaderStage::Compute;
}

} // namespace

TEST_CASE("provenance: every built producer emits a SPIR-V module", "[shader][provenance]")
{
	for (const Claim& claim : claims) {
		if (!producerBuilt(claim.producer)) continue;
		INFO(producerName(claim.producer) << " " << claim.stage);
		const std::vector<std::uint32_t> words = loadProbe(claim.stage, claim.producer);
		REQUIRE(words.size() >= 5u);
		CHECK(words.front() == spirvMagic);
		CHECK(ModuleView(words).schema() == 0u);
	}
}

TEST_CASE("provenance: the module headers match the study's matrix", "[shader][provenance]")
{
	for (const Claim& claim : claims) {
		if (!producerBuilt(claim.producer)) continue;
		INFO(producerName(claim.producer) << " " << claim.stage);
		const ModuleView view(loadProbe(claim.stage, claim.producer));
		CHECK(view.version() == claim.version);
		if (claim.sourceLanguage < 0) {
			// naga emits no `OpSource`; the note's row is about the module, not the language.
CHECK_FALSE(view.sourceLanguage().has_value());
} else {
REQUIRE(view.sourceLanguage().has_value());
CHECK(*view.sourceLanguage() == static_cast<std::uint32_t>(claim.sourceLanguage));
}
}
}

TEST_CASE("provenance: the three translations match the study", "[shader][provenance]")
{
for (const Claim& claim : claims) {
if (!producerBuilt(claim.producer)) continue;
INFO(producerName(claim.producer) << " " << claim.stage);
const std::vector<std::uint32_t> words = loadProbe(claim.stage, claim.producer);
const Kld::ShaderStage stage = stageOf(claim.stage);

const Translation glsl = translateGlsl(words, stage, 450, false);
CHECK(glsl.ok == claim.glsl450);
if (glsl.ok) CHECK(glsl.text.find("#version 450") != std::string::npos);

// 320 is not arbitrary: `defaultGlslOptions()` picks 4.30 for desktop and 3.20 for the ES
// dialect, and `GlContext` asks EGL for a 3.2 context - so this column is the production
// configuration, not a hypothetical one.
const Translation essl = translateGlsl(words, stage, 320, true);
CHECK(essl.ok == claim.essl320);
if (essl.ok) CHECK(essl.text.find("#version 320 es") != std::string::npos);

const Translation hlsl = translateHlsl(words);
CHECK(hlsl.ok == claim.hlsl50);
}
}

TEST_CASE("provenance: the validator's verdict matches the study", "[shader][provenance]")
{
	// The note's Vulkan 1.0 column, answered by SPIRV-Tools in process instead of inferred from
	// the header. The version and the source language are only two of the things `spirv-val`
	// checks; validity is decided by the validator.
	for (const Claim& claim : claims) {
		if (!producerBuilt(claim.producer)) continue;
		INFO(producerName(claim.producer) << " " << claim.stage);
		const Validation validation = validateVulkan10(loadProbe(claim.stage, claim.producer));
		INFO("spirv-val said:\n" << validation.message);
		CHECK(validation.ok == claim.vulkan10);
		// A claimed failure without a reason would be as useful as no test at all.
		if (!claim.vulkan10) CHECK_FALSE(validation.message.empty());
	}
}

TEST_CASE("provenance: every descriptor probe reflects set 0, binding 0", "[shader][provenance]")
{
	// The compute and vertex probes carry one SSBO at `set = 0, binding = 0`; the fragment probe
	// has no descriptors, which is why it is not in this loop. The point of the check is §6.1 of
	// the note: the *name* of the buffer is whatever the compiler felt like, but the number the
	// engine binds by survives every producer and every translation.
	const Producer producers[] = { Producer::Dxc,   Producer::GlslangGlsl, Producer::GlslangHlsl,
								   Producer::Naga,  Producer::Slang,       Producer::Rust };
	for (const Producer producer : producers) {
		if (!producerBuilt(producer)) continue;
		for (const char* stage : { "comp", "vert" }) {
			// The Rust probe is compute-only; every other producer has all three stages.
			if (producer == Producer::Rust && std::strcmp(stage, "vert") == 0) continue;
			INFO(producerName(producer) << " " << stage);
			const std::vector<std::uint32_t> words = loadProbe(stage, producer);
			const std::optional<DescriptorBinding> binding = firstStorageBuffer(words);
			REQUIRE(binding.has_value());
			CHECK(binding->set == 0u);
			CHECK(binding->binding == 0u);

			// And the translation keeps it: this is the pair Kaldi's flat slot maps onto GL.
			const Translation glsl = translateGlsl(words, stageOf(stage), 450, false);
			REQUIRE(glsl.ok);
			CHECK(glsl.text.find("binding = 0") != std::string::npos);
		}
	}
}

TEST_CASE("provenance: the study's totals are the totals of its own table", "[shader][provenance]")
{
	// §4 of the note states the headline numbers. They are re-derived here from the same table
	// the other checks use, so the prose and the data cannot drift apart silently.
	int pairs = 0;
	int glsl = 0;
	int essl = 0;
	int vulkan = 0;
	for (const Claim& claim : claims) {
		if (claim.producer == Producer::Llc || claim.producer == Producer::LlvmSpirv ||
			claim.producer == Producer::Rust) {
			continue; // single-module routes, not part of the 15 producer/stage pairs
		}
		++pairs;
		glsl += claim.glsl450 ? 1 : 0;
		essl += claim.essl320 ? 1 : 0;
		// Validity comes from the validator's own verdict, not from a rule about the header.
		// With a current SPIRV-Tools the only Slang module that fails is the vertex one (1.3);
		// an older validator also rejected the compute and fragment modules over their
		// `OpSource` enumerator, which is what revision 1 of the note recorded as 12/15.
		vulkan += claim.vulkan10 ? 1 : 0;
	}
	REQUIRE(pairs == 15);
	REQUIRE(glsl == 15);
	REQUIRE(essl == 14);
	REQUIRE(vulkan == 14);
}

// ─────────────────────────────────────────────────────────────────────────────
// The portability note, and the known failures.
//
// `[!shouldfail]` keeps the suite green while the behaviour is broken and turns the case
// red when it is fixed - which is the prompt to rewrite the note, not a regression.
// ─────────────────────────────────────────────────────────────────────────────

#ifdef KALDI_TEST_HAS_PROVENANCE_SLANG
TEST_CASE("provenance: Slang names a source language newer than SPIR-V 1.0",
		  "[shader][provenance]")
{
	// `OpSource` 11 is `Slang`, an enumerator added long after SPIR-V 1.0. SPIRV-Tools
	// 2026.4.1 accepts it, which is why the compute and fragment modules validate; the
	// 2018-era validator this study first used rejected the whole module with
	// "Invalid source language operand: 11", and that is what revision 1 of the note recorded
	// as a hard failure. It is a **portability** fact, not a failure today: a 1.0-era
	// validator - or a strict driver - may still refuse it, so it belongs next to the version
	// rows in the note rather than in a verdict.
	const ModuleView view(loadProbe("comp", Producer::Slang));
	REQUIRE(view.sourceLanguage().has_value());
	CHECK(*view.sourceLanguage() == 11u);
}

TEST_CASE("provenance (known failure): Slang's vertex module validates as Vulkan 1.0",
		  "[shader][provenance][!shouldfail]")
{
	// Reading `SV_VertexID` makes Slang use `BaseVertex`, so it emits `OpCapability
	// DrawParameters` and raises the header to 1.3 even under `-profile spirv_1_0`:
	// "Invalid SPIR-V binary version 1.3 for target environment SPIR-V 1.0".
	const Validation validation = validateVulkan10(loadProbe("vert", Producer::Slang));
	INFO("spirv-val said:\n" << validation.message);
	CHECK(validation.ok);
}

TEST_CASE("provenance (known failure): Slang's vertex module translates to ESSL 3.20",
		  "[shader][provenance][!shouldfail]")
{
	// The same `BaseVertex` is not part of the ES profile, so SPIRV-Cross refuses with
	// "BaseVertex not supported in ES profile." - the other symptom of one cause.
	const std::vector<std::uint32_t> words = loadProbe("vert", Producer::Slang);
	const Translation essl = translateGlsl(words, Kld::ShaderStage::Vertex, 320, true);
	CHECK(essl.ok);
}
#endif // KALDI_TEST_HAS_PROVENANCE_SLANG

#ifdef KALDI_TEST_HAS_PROVENANCE_LLC
TEST_CASE("provenance (known failure): llc emits a Vulkan 1.0 module",
		  "[shader][provenance][!shouldfail]")
{
	// `-mtriple=spirv-unknown-vulkan1.0-compute` does not pin the module version: this LLVM
	// writes 1.4 regardless, and the validator says so.
	const Validation validation = validateVulkan10(loadProbe("comp", Producer::Llc));
	INFO("spirv-val said:\n" << validation.message);
	CHECK(validation.ok);
}
#endif // KALDI_TEST_HAS_PROVENANCE_LLC

#ifdef KALDI_TEST_HAS_PROVENANCE_LLVM_SPIRV
TEST_CASE("provenance (known failure): llvm-spirv emits a graphics shader",
		  "[shader][provenance][!shouldfail]")
{
	// The module is 1.0, but it is OpenCL-flavoured: the validator refuses `Addresses`
	// ("Capability Addresses is not allowed by Vulkan 1.0 specification") and SPIRV-Cross
	// refuses the same module with "Kernel capability not supported."
	const std::vector<std::uint32_t> words = loadProbe("comp", Producer::LlvmSpirv);
	const Validation validation = validateVulkan10(words);
	INFO("spirv-val said:\n" << validation.message);
	CHECK(validation.ok);
	// The two checks below explain *why*; they are expected to fail for the same reason.
	CHECK_FALSE(ModuleView(words).hasCapability(capabilityAddresses));
	CHECK_FALSE(ModuleView(words).hasCapability(capabilityKernel));
	CHECK(translateGlsl(words, Kld::ShaderStage::Compute, 450, false).ok);
}
#endif // KALDI_TEST_HAS_PROVENANCE_LLVM_SPIRV
