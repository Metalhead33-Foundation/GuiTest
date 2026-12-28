/**
 * @file EmbeddedShaderTests.cpp
 * @brief Verifies the offline shader table (`offline-shaders-experiment`).
 *
 * The run-time compiler is gone, so what a test can and must check changed with it:
 * not "does Naga accept this source" but "is what the build embedded valid, complete
 * and translatable". Three properties carry the experiment:
 *
 *  - every module validates as Vulkan 1.0 SPIR-V, with the same SPIRV-Tools the
 *    generator used (a module that only its own compiler likes is not portable);
 *  - every module survives the SPIR-V -> GLSL translation the OpenGL backends run,
 *    which is the one compile step that cannot move offline;
 *  - the names the GUI and text renderers ask for exist, and a wrong name fails
 *    loudly instead of rendering nothing.
 */
#include <catch2/catch_test_macros.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <spirv-tools/libspirv.hpp>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

/** @brief SPIR-V magic number from the Khronos specification. */
constexpr std::uint32_t spirvMagic = 0x07230203u;

/**
 * @brief Modules every build must contain.
 *
 * These are the six entry points of Lotte's two GUI pipelines and its text pipeline, plus the two
 * of the Lambert surface pass (`Gfx::ForwardPass`) and its hard-skinned vertex variant. `KaldiGuiRenderer`, `TextRenderer` and
 * `ForwardPass` look them up by these exact names, so a rename that misses one of them breaks the
 * sandbox at start-up, not at build time.
 */
/**
 * @brief One module every renderer needs, and the stage it must be compiled for.
 *
 * The stage is written down rather than inferred from the name: `smaa.resolve` is a *compute*
 * module whose name carries no `.comp`, and inferring it made a stage silently uncheckable.
 */
struct RequiredModule {
	std::string_view name; ///< The name `embeddedShader()` is called with.
	Kld::ShaderStage stage; ///< The stage the module must have been compiled for.
};

constexpr RequiredModule requiredModules[] = {
	{ "gui.colour.vert", Kld::ShaderStage::Vertex },
	{ "gui.colour.frag", Kld::ShaderStage::Fragment },
	{ "debug_line.vert", Kld::ShaderStage::Vertex },
	{ "debug_line.frag", Kld::ShaderStage::Fragment },
	{ "velocity_dynamic.vert", Kld::ShaderStage::Vertex },
	{ "velocity_dynamic_skinned.vert", Kld::ShaderStage::Vertex },
	{ "velocity_dynamic.frag", Kld::ShaderStage::Fragment },
	{ "gui.textured.vert", Kld::ShaderStage::Vertex },
	{ "gui.textured.frag", Kld::ShaderStage::Fragment },
	{ "text.vert", Kld::ShaderStage::Vertex },
	{ "text.frag", Kld::ShaderStage::Fragment },
	// The Lambert surface pass, its hard-skinned and instanced vertex variants, and the shadow
	// depth-only pass. The skinned variants come in the four palette pairs `skin_common.hlsl`
	// defines: matrix/dual-quaternion payload times storage-buffer/texture binding.
	{ "lambert.vert", Kld::ShaderStage::Vertex },
	{ "lambert_skinned.vert", Kld::ShaderStage::Vertex },
	{ "lambert_skinned_tex.vert", Kld::ShaderStage::Vertex },
	{ "lambert_skinned_dq.vert", Kld::ShaderStage::Vertex },
	{ "lambert_skinned_dq_tex.vert", Kld::ShaderStage::Vertex },
	{ "lambert_instanced.vert", Kld::ShaderStage::Vertex },
	{ "lambert_instanced_skinned.vert", Kld::ShaderStage::Vertex },
	{ "lambert_instanced_morph_skinned.vert", Kld::ShaderStage::Vertex },
	{ "lambert_morph.vert", Kld::ShaderStage::Vertex },
	{ "lambert_morph_skinned.vert", Kld::ShaderStage::Vertex },
	{ "lambert_morph_skinned_tex.vert", Kld::ShaderStage::Vertex },
	{ "lambert_morph_skinned_dq.vert", Kld::ShaderStage::Vertex },
	{ "lambert_morph_skinned_dq_tex.vert", Kld::ShaderStage::Vertex },
	{ "lambert.frag", Kld::ShaderStage::Fragment },
	// The stochastic transparency coverage probe: a forward surface fragment that writes the
	// per-sample coverage mask (`SV_Coverage` / `gl_SampleMask`).
	{ "coverage_probe.frag", Kld::ShaderStage::Fragment },
	// The moment-based OIT tier: the absorbance-moment emit, the transmittance-weighted
	// composite and the resolve.
	{ "moment_emit.frag", Kld::ShaderStage::Fragment },
	{ "moment_composite.frag", Kld::ShaderStage::Fragment },
	{ "moment.resolve", Kld::ShaderStage::Compute },
	{ "shadow.vert", Kld::ShaderStage::Vertex },
	{ "shadow_instanced_skinned.vert", Kld::ShaderStage::Vertex },
	{ "shadow_skinned.vert", Kld::ShaderStage::Vertex },
	{ "shadow_skinned_tex.vert", Kld::ShaderStage::Vertex },
	{ "shadow_skinned_dq.vert", Kld::ShaderStage::Vertex },
	{ "shadow_skinned_dq_tex.vert", Kld::ShaderStage::Vertex },
	{ "shadow_morph.vert", Kld::ShaderStage::Vertex },
	{ "shadow_morph_skinned.vert", Kld::ShaderStage::Vertex },
	{ "shadow_morph_skinned_tex.vert", Kld::ShaderStage::Vertex },
	{ "shadow_morph_skinned_dq.vert", Kld::ShaderStage::Vertex },
	{ "shadow_morph_skinned_dq_tex.vert", Kld::ShaderStage::Vertex },
	{ "shadow.frag", Kld::ShaderStage::Fragment },
	// The framebuffer effects: every fullscreen post pass is a compute stage.
	{ "grade.composite", Kld::ShaderStage::Compute },
	{ "bloom.prefilter", Kld::ShaderStage::Compute },
	{ "ibl.irradiance", Kld::ShaderStage::Compute },
	{ "ibl.prefilter", Kld::ShaderStage::Compute },
	{ "ibl.brdf", Kld::ShaderStage::Compute },
	{ "fog.fill", Kld::ShaderStage::Compute },
	{ "bloom.downsample", Kld::ShaderStage::Compute },
	{ "bloom.combine", Kld::ShaderStage::Compute },
	{ "smaa.edge", Kld::ShaderStage::Compute },
	{ "smaa.weights", Kld::ShaderStage::Compute },
	{ "smaa.resolve", Kld::ShaderStage::Compute },
	{ "fxaa.resolve", Kld::ShaderStage::Compute },
	{ "blur.comp", Kld::ShaderStage::Compute },
	{ "taa.comp", Kld::ShaderStage::Compute },
	{ "dof.comp", Kld::ShaderStage::Compute },
	{ "bokeh_coc.comp", Kld::ShaderStage::Compute },
	{ "bokeh_fill.comp", Kld::ShaderStage::Compute },
	{ "bokeh_gather.comp", Kld::ShaderStage::Compute },
	{ "bokeh_composite.comp", Kld::ShaderStage::Compute },
	{ "exposure_histogram.comp", Kld::ShaderStage::Compute },
	{ "exposure_adapt.comp", Kld::ShaderStage::Compute },
	{ "shell.vert", Kld::ShaderStage::Vertex },
	{ "shell.frag", Kld::ShaderStage::Fragment },
	{ "grass_scatter.comp", Kld::ShaderStage::Compute },
	{ "grass.vert", Kld::ShaderStage::Vertex },
	{ "grass.frag", Kld::ShaderStage::Fragment },
	{ "ocean_spectrum.comp", Kld::ShaderStage::Compute },
	{ "ocean_evolve.comp", Kld::ShaderStage::Compute },
	{ "ocean_fft.comp", Kld::ShaderStage::Compute },
	{ "ocean_assemble.comp", Kld::ShaderStage::Compute },
	{ "ocean_foam.comp", Kld::ShaderStage::Compute },
	{ "water.vert", Kld::ShaderStage::Vertex },
	{ "water.frag", Kld::ShaderStage::Fragment },
	{ "water_tess.vert", Kld::ShaderStage::Vertex },
	{ "water_tess.hull", Kld::ShaderStage::TessControl },
	{ "water_tess.domain", Kld::ShaderStage::TessEvaluation },
	{ "grass_cull.comp", Kld::ShaderStage::Compute },
	{ "grass_compact.comp", Kld::ShaderStage::Compute },
	{ "grass_shadow.vert", Kld::ShaderStage::Vertex },
	{ "grass_shadow.frag", Kld::ShaderStage::Fragment },
	{ "shell_shadow.vert", Kld::ShaderStage::Vertex },
	{ "shell_shadow.frag", Kld::ShaderStage::Fragment },
	{ "motion_blur.comp", Kld::ShaderStage::Compute },
	{ "lens_flare.comp", Kld::ShaderStage::Compute },
	{ "velocity.comp", Kld::ShaderStage::Compute },
	{ "wboit.resolve", Kld::ShaderStage::Compute },
	{ "ssao.comp", Kld::ShaderStage::Compute },
	{ "fog.comp", Kld::ShaderStage::Compute },
	{ "transmission.resolve", Kld::ShaderStage::Compute },
	{ "ssr.comp", Kld::ShaderStage::Compute },
	{ "depth_hierarchy.comp", Kld::ShaderStage::Compute },
	{ "hiz_trace.comp", Kld::ShaderStage::Compute },
	{ "hiz_trace_mip.comp", Kld::ShaderStage::Compute },
	{ "decal.comp", Kld::ShaderStage::Compute },
	{ "skybox.comp", Kld::ShaderStage::Compute },
};

} // namespace

TEST_CASE("Every embedded module is valid Vulkan SPIR-V 1.0", "[shader][embedded]")
{
	using namespace Lotte::Gfx;

	const std::span<const EmbeddedShader> modules = embeddedShaders();
	REQUIRE(modules.size() >= 6);

	spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_0);
	std::string diagnostics;
	validator.SetMessageConsumer([&diagnostics](spv_message_level_t, const char*, const spv_position_t& position,
												const char* message) {
		diagnostics.append(std::to_string(position.line));
		diagnostics.append(": ");
		diagnostics.append(message != nullptr ? message : "");
		diagnostics.push_back('\n');
	});

	for (const EmbeddedShader& module : modules) {
		CAPTURE(module.name);
		REQUIRE(module.words != nullptr);
		REQUIRE(module.wordCount > 5);
		CHECK(module.words[0] == spirvMagic);
		CHECK(module.byteSize() == module.wordCount * sizeof(std::uint32_t));
		CHECK(std::string_view(module.entryPoint) == "main");
		const std::string_view language(module.sourceLanguage);
		CHECK((language == "hlsl" || language == "wgsl"));
		CHECK(module.descriptor().spirv == module.words);
		CHECK(module.descriptor().wordCount == module.wordCount);
		CHECK(module.descriptor().stage == module.stage);

		diagnostics.clear();
		const bool valid = validator.Validate(module.words, module.wordCount);
		INFO("spirv-val said:\n" << diagnostics);
		CHECK(valid);
	}
	CHECK_FALSE(embeddedShaderToolchainTag().empty());
}

TEST_CASE("Every embedded module translates to GLSL", "[shader][embedded]")
{
	using namespace Lotte::Gfx;

	// The offline step stops at Vulkan SPIR-V; GL and GLES still cross-compile, so a
	// module that SPIRV-Cross cannot consume would break two of three backends while
	// validating perfectly.
	for (const EmbeddedShader& module : embeddedShaders()) {
		CAPTURE(module.name);
		std::string glsl;
		CHECK_NOTHROW(glsl = GL::spirvToGlsl(module.descriptor()));
		CHECK(glsl.find("#version") != std::string::npos);
		CHECK(glsl.find("void main") != std::string::npos);
	}
}

TEST_CASE("The modules the renderers need are part of the build", "[shader][embedded]")
{
	using namespace Lotte::Gfx;

	for (const RequiredModule& required : requiredModules) {
		CAPTURE(required.name);
		const EmbeddedShader* module = findEmbeddedShader(required.name);
		REQUIRE(module != nullptr);
		CHECK(&embeddedShader(required.name) == module);
		CHECK(module->stage == required.stage);
	}

	// Names are unique, otherwise a lookup would return whichever came first.
	const std::span<const EmbeddedShader> modules = embeddedShaders();
	for (std::size_t left = 0; left < modules.size(); ++left) {
		for (std::size_t right = left + 1; right < modules.size(); ++right) {
			CHECK(std::string_view(modules[left].name) != std::string_view(modules[right].name));
		}
	}

	CHECK(findEmbeddedShader("does.not.exist") == nullptr);
	CHECK_THROWS_AS(embeddedShader("does.not.exist"), std::out_of_range);
}

TEST_CASE("The GL combined-sampler map keeps per-binding sampler units",
	  "[shader][embedded][gl][sampler]")
{
	using namespace Lotte::Gfx;
	const std::vector<GL::GlSamplerUnit> units =
		GL::spirvSamplerUnits(embeddedShader("lambert.frag").descriptor());
	const auto unitsFor = [&units](std::uint32_t samplerBinding) {
		std::vector<std::uint32_t> result;
		for (const GL::GlSamplerUnit& unit : units) {
			if (unit.samplerBinding == samplerBinding) {
				result.push_back(unit.textureUnit);
			}
		}
		return result;
	};
	CHECK(unitsFor(0) == std::vector<std::uint32_t> { 0, 7, 8, 9, 11 });
	CHECK(unitsFor(1) == std::vector<std::uint32_t> { 1 });
	CHECK(unitsFor(3) == std::vector<std::uint32_t> { 3 });
	CHECK(unitsFor(6) == std::vector<std::uint32_t> { 10, 12, 13, 14, 32 });
	CHECK(unitsFor(7) == std::vector<std::uint32_t> { 17, 18, 19 });
	CHECK(unitsFor(11) == std::vector<std::uint32_t> { 26, 29 });
	CHECK(unitsFor(13) == std::vector<std::uint32_t> { 30 });
	CHECK(unitsFor(15) == std::vector<std::uint32_t> { 33 });
}

TEST_CASE("The forward shader keeps radiance-cascade SSBO slots clear of the morph buffer",
		  "[shader][embedded][gl]")
{
	using namespace Lotte::Gfx;
	GL::GlslOptions desktop;
	desktop.version = 430;
	desktop.es = false;

	const std::string morphVert =
		GL::spirvToGlsl(embeddedShader("lambert_morph.vert").descriptor(), desktop);
	REQUIRE(morphVert.find("layout(binding = 6, std430)") != std::string::npos);
	CHECK(morphVert.find("morphTexels") != std::string::npos);

	const std::string frag =
		GL::spirvToGlsl(embeddedShader("lambert.frag").descriptor(), desktop);
	// Slot 6 belongs exclusively to the vertex-stage morph buffer; OpenGL shares SSBO binding
	// points across stages, so reusing slot 6 in the fragment shader made float morph weights
	// read as huge cascade level counts (Xid 109 GPU hang).
	CHECK(frag.find("layout(binding = 6, std430)") == std::string::npos);
	CHECK(frag.find("layout(binding = 7, std430) readonly buffer type_StructuredBuffer_CascadeLevelInfo")
		!= std::string::npos);
	CHECK(frag.find("cascadeLadder") != std::string::npos);
	CHECK(frag.find("layout(binding = 8, std430) readonly buffer cascadeIntervals")
		!= std::string::npos);
	// Defensive upper-bound clamp matching ForwardPassCascadeMaxLevels (8).
	CHECK(frag.find("min(cascadeLadder._m0[0u]._layout.x, 8u)") != std::string::npos);
}

TEST_CASE("The coverage probe writes the sample mask and GL gates it on sample shading",
		  "[shader][embedded][gl][msaa]")
{
	using namespace Lotte::Gfx;
	const EmbeddedShader* probe = findEmbeddedShader("coverage_probe.frag");
	REQUIRE(probe != nullptr);
	CHECK(probe->stage == Kld::ShaderStage::Fragment);
	// The reflection that drives `GL_SAMPLE_SHADING`: the probe uses the sample variables, the
	// forward surface shader and its vertex stage do not.
	CHECK(GL::spirvUsesSampleVariables(probe->descriptor()));
	CHECK_FALSE(GL::spirvUsesSampleVariables(embeddedShader("lambert.frag").descriptor()));
	CHECK_FALSE(GL::spirvUsesSampleVariables(embeddedShader("lambert.vert").descriptor()));
	// Both GL dialects translate it with the sample mask and the sample index in place.
	GL::GlslOptions desktop;
	desktop.version = 430;
	desktop.es = false;
	const std::string glsl = GL::spirvToGlsl(probe->descriptor(), desktop);
	CHECK(glsl.find("gl_SampleMask") != std::string::npos);
	CHECK(glsl.find("gl_SampleID") != std::string::npos);
	GL::GlslOptions es;
	es.version = 320;
	es.es = true;
	const std::string essl = GL::spirvToGlsl(probe->descriptor(), es);
	CHECK(essl.find("gl_SampleMask") != std::string::npos);
	CHECK(essl.find("gl_SampleID") != std::string::npos);
}

TEST_CASE("Tessellated water stages only apply GL clip-space fixup on the domain shader",
		  "[shader][embedded][gl][tess]")
{
	using namespace Lotte::Gfx;
	GL::GlslOptions desktop;
	desktop.version = 430;
	desktop.es = false;
	GL::GlslOptions es;
	es.version = 320;
	es.es = true;

	for (const GL::GlslOptions& opts : { desktop, es }) {
		CAPTURE(opts.version, opts.es);
		const std::string vert =
			GL::spirvToGlsl(embeddedShader("water_tess.vert").descriptor(), opts);
		const std::string hull =
			GL::spirvToGlsl(embeddedShader("water_tess.hull").descriptor(), opts);
		const std::string domain =
			GL::spirvToGlsl(embeddedShader("water_tess.domain").descriptor(), opts);
		CHECK(vert.find("gl_Position") == std::string::npos);
		CHECK(hull.find("gl_Position") == std::string::npos);
		CHECK(domain.find("gl_Position.z = 2.0 * gl_Position.z - gl_Position.w")
			!= std::string::npos);
	}
}

TEST_CASE("A pipeline built from embedded modules keeps their words", "[shader][embedded]")
{
	using namespace Lotte::Gfx;

	const EmbeddedShader& vertex = embeddedShader("gui.colour.vert");
	const EmbeddedShader& fragment = embeddedShader("gui.colour.frag");
	Pipeline pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
						ShaderBinary(fragment.stage, fragment.wordSpan()) },
					  {}, 0);
	REQUIRE(pipeline.shaderBinaries().size() == 2);
	// The embedded table is static, the pipeline owns a copy: both must agree.
	CHECK(pipeline.shaderBinaries()[0].words()
		  == std::vector<std::uint32_t>(vertex.wordSpan().begin(), vertex.wordSpan().end()));
	CHECK(pipeline.shaderBinaries()[0].byteSize() == vertex.byteSize());

	const std::vector<Kld::ShaderBinaryDescriptor> descriptors = pipeline.shaderDescriptors();
	REQUIRE(descriptors.size() == 2);
	CHECK(descriptors[0].stage == Kld::ShaderStage::Vertex);
	CHECK(descriptors[0].spirv == pipeline.shaderBinaries()[0].words().data());
	CHECK(descriptors[0].wordCount == vertex.wordCount);
	CHECK(descriptors[1].stage == Kld::ShaderStage::Fragment);

	CHECK(pipeline.findStage(Kld::ShaderStage::Fragment) != nullptr);
	CHECK(pipeline.findStage(Kld::ShaderStage::Compute) == nullptr);
	CHECK(pipeline.vertexInput().descriptors.empty());
}
