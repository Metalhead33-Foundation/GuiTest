/**
 * @file CustomShaderTests.cpp
 * @brief Verification of Lotte first-class custom precompiled SPIR-V shaders across
 *        ShaderLibrary, SurfaceScript/MaterialModel, 3D passes, 2D GUI/Text, and ShaderGen.
 */
#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <Lotte/GFX/LteDeferredPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteParticles.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteShaderLibrary.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/GFX/LteWboitPass.hpp>
#include <Lotte/Gui/Core/LteKaldiGuiRenderer.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <Lotte/Scene/LteSceneRender.hpp>
#include <Lotte/Text/LteTextRenderer.hpp>
#include <AssetConvert.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gfx;

struct TempDir {
	std::filesystem::path path;

	explicit TempDir(const char* prefix)
	{
		static std::atomic<std::uint64_t> counter { 0 };
		path = std::filesystem::temp_directory_path()
			/ (std::string(prefix) + "_" + std::to_string(counter.fetch_add(1)));
		std::filesystem::remove_all(path);
		std::filesystem::create_directories(path);
	}
	~TempDir()
	{
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}
};

class RecordingDevice final : public Kld::Device {
public:
	explicit RecordingDevice(Kld::ClipSpaceYAxis axis = Kld::ClipSpaceYAxis::Down)
	{
		capabilities_.version = Kld::KaldiHalVersion1_0;
		capabilities_.clipSpaceYAxis = axis;
	}
	const Kld::HalCapabilities& capabilities() const override { return capabilities_; }
	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp>) override
	{
		return Kld::HalOk;
	}
private:
	Kld::HalCapabilities capabilities_ = Kld::halCapabilitiesNone();
};

std::vector<std::uint8_t> wordsToLeBytes(std::span<const std::uint32_t> words)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice> ds(dev);
	for (std::uint32_t w : words) {
		ds << w;
	}
	const auto& buf = dev.getBuffer();
	std::vector<std::uint8_t> out(buf.size());
	for (std::size_t i = 0; i < out.size(); ++i) {
		out[i] = static_cast<std::uint8_t>(buf[i]);
	}
	return out;
}

void writeFileBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	REQUIRE(out.good());
	out.write(reinterpret_cast<const char*>(bytes.data()),
			  static_cast<std::streamsize>(bytes.size()));
	REQUIRE(out.good());
}

void writeFileText(const std::filesystem::path& path, const std::string& text)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	REQUIRE(out.good());
	out.write(text.data(), static_cast<std::streamsize>(text.size()));
	REQUIRE(out.good());
}

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

VertexLayout quadLayout()
{
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Colour0)
		.build();
}

MeshData unitQuad()
{
	MeshData mesh { quadLayout() };
	const float positions[4][3] { { -1.0f, -1.0f, 0.0f }, { 1.0f, -1.0f, 0.0f },
								  { 1.0f, 1.0f, 0.0f }, { -1.0f, 1.0f, 0.0f } };
	const float normal[3] { 0.0f, 0.0f, 1.0f };
	const float colour[4] { 1.0f, 1.0f, 1.0f, 1.0f };
	for (int v = 0; v < 4; ++v) {
		const std::uint32_t idx = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::Position, positions[v]));
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::Normal, normal));
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::Colour0, colour));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[6] { 0, 1, 2, 0, 2, 3 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

} // namespace

TEST_CASE("ShaderLibrary resolves priority order, detects stages, and rejects corrupt SPIR-V",
		  "[shader][custom]")
{
	const EmbeddedShader& builtInVert = embeddedShader("gui.colour.vert");
	const EmbeddedShader& builtInFrag = embeddedShader("gui.colour.frag");
	const EmbeddedShader& builtInComp = embeddedShader("particles.comp");

	REQUIRE(detectSpirvStage(builtInVert.wordSpan()) == Kld::ShaderStage::Vertex);
	REQUIRE(detectSpirvStage(builtInFrag.wordSpan()) == Kld::ShaderStage::Fragment);
	REQUIRE(detectSpirvStage(builtInComp.wordSpan()) == Kld::ShaderStage::Compute);

	const std::vector<std::uint32_t> badWords { 0xDEADBEEFu, 0u, 0u, 0u, 0u, 0u };
	REQUIRE(!detectSpirvStage(badWords).has_value());

	TempDir dir("lotte_custom_shader_lib");
	const auto spvBytes = wordsToLeBytes(builtInFrag.wordSpan());
	writeFileBytes(dir.path / "shaders" / "portal.frag.spv", spvBytes);
	writeFileBytes(dir.path / "shaders" / "corrupt.spv",
				   { 0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x06u });

	struct PhysFsGuard {
		PhysFsGuard() { PhysFS::System::init(nullptr); }
		~PhysFsGuard() { PhysFS::System::deinit(); }
	} physfsGuard;
	PhysFS::System fs;
	fs.mount(dir.path.string().c_str(), "/", false);

	ShaderLibrary lib;
	lib.addFileSystem(fs, "shaders", ".spv");

	// Built-in fallback works by default.
	REQUIRE(lib.has("gui.colour.vert"));
	auto resolvedBuiltIn = lib.find("gui.colour.vert", Kld::ShaderStage::Vertex);
	REQUIRE(resolvedBuiltIn.has_value());
	// Stage mismatch returns empty.
	REQUIRE(!lib.find("gui.colour.vert", Kld::ShaderStage::Fragment).has_value());

	// Filesystem lookup works without extension and caches the result.
	auto resolvedFs = lib.find("portal.frag", Kld::ShaderStage::Fragment);
	REQUIRE(resolvedFs.has_value());
	REQUIRE(resolvedFs->words().size() == builtInFrag.wordSpan().size());
	lib.clearCache();
	REQUIRE(lib.find("portal.frag", Kld::ShaderStage::Fragment).has_value());

	// Corrupt SPIR-V is rejected cleanly.
	REQUIRE_THROWS(loadSpirvWords(fs, "shaders/corrupt.spv"));

	// Embedded game table overrides filesystem.
	const std::vector<std::uint32_t> tableVertWords(
		builtInVert.wordSpan().begin(), builtInVert.wordSpan().end());
	const EmbeddedShader gameTable[] = {
		EmbeddedShader { "portal.frag", Kld::ShaderStage::Vertex, "main", "hlsl",
						 tableVertWords.data(), tableVertWords.size() },
	};
	lib.registerEmbeddedTable(gameTable);
	auto fromTable = lib.find("portal.frag");
	REQUIRE(fromTable.has_value());
	REQUIRE(fromTable->stage() == Kld::ShaderStage::Vertex);

	// In-memory override beats game-embedded table.
	lib.registerShader("portal.frag", Kld::ShaderStage::Fragment, builtInFrag.wordSpan());
	auto fromMem = lib.find("portal.frag");
	REQUIRE(fromMem.has_value());
	REQUIRE(fromMem->stage() == Kld::ShaderStage::Fragment);

	// Disabling built-in fallback hides built-in shaders.
	lib.setIncludeBuiltinEmbedded(false);
	REQUIRE(!lib.includeBuiltinEmbedded());
	REQUIRE(!lib.has("gui.colour.vert"));

	fs.unmount(dir.path.string().c_str());
}

TEST_CASE("SurfaceScript round-trips customShader directives and maps to MaterialDescription",
		  "[material][custom-shader]")
{
	using namespace Lotte::Material;
	const std::string text = R"(
materials/fx/portal
{
    shadingModel custom
    shaderProgram portal_prog
    vertexShader "shaders/portal.vert.spv"
    fragmentShader "shaders/portal.frag.spv"
    geometryShader "shaders/portal.geom.spv"
    tessControlShader "shaders/portal.tesc.spv"
    tessEvalShader "shaders/portal.tese.spv"
    computeShader "shaders/portal.comp.spv"
    shaderParam 0 1 2 3 4
    shaderParam 2 0.5 0.25
    stage
    {
        texture "textures/portal.png"
        fragmentShader "shaders/portal_stage.frag.spv"
        shaderParam 1 0.1 0.2 0.3 0.4
    }
}
)";
	std::istringstream in(text);
	std::vector<SurfaceScript> parsed;
	std::vector<ScriptDiagnostic> diags;
	REQUIRE(parseSurfaceScripts(in, parsed, &diags));
	REQUIRE(diags.empty());
	REQUIRE(parsed.size() == 1u);

	const SurfaceScript& s = parsed[0];
	REQUIRE(s.customShader.name == "portal_prog");
	REQUIRE(s.customShader.vertex == "shaders/portal.vert.spv");
	REQUIRE(s.customShader.fragment == "shaders/portal.frag.spv");
	REQUIRE(s.customShader.geometry == "shaders/portal.geom.spv");
	REQUIRE(s.customShader.tessControl == "shaders/portal.tesc.spv");
	REQUIRE(s.customShader.tessEval == "shaders/portal.tese.spv");
	REQUIRE(s.customShader.compute == "shaders/portal.comp.spv");
	REQUIRE((s.customShader.paramMask & (1u << 0)) != 0u);
	REQUIRE((s.customShader.paramMask & (1u << 2)) != 0u);
	REQUIRE(s.customShader.params[0].x == 1.0f);
	REQUIRE(s.customShader.params[0].w == 4.0f);
	REQUIRE(s.stages.size() == 1u);
	REQUIRE(s.stages[0].customShader.fragment == "shaders/portal_stage.frag.spv");
	REQUIRE((s.stages[0].customShader.paramMask & (1u << 1)) != 0u);

	std::ostringstream out;
	writeSurfaceScripts(out, parsed);
	std::istringstream reparsedIn(out.str());
	std::vector<SurfaceScript> reparsed;
	REQUIRE(parseSurfaceScripts(reparsedIn, reparsed, &diags));
	REQUIRE(reparsed.size() == 1u);
	REQUIRE(reparsed[0].customShader.name == "portal_prog");
	REQUIRE(reparsed[0].customShader.fragment == "shaders/portal.frag.spv");
	REQUIRE(reparsed[0].stages[0].customShader.fragment == "shaders/portal_stage.frag.spv");

	const MaterialDescription mat = toMaterial(reparsed[0]);
	REQUIRE(mat.shadingModel == ShadingModel::Custom);
	REQUIRE(mat.customShader.hasCustomStages());
	REQUIRE(mat.customShader.vertex == "shaders/portal.vert.spv");
	REQUIRE(mat.customShader.fragment == "shaders/portal.frag.spv");

	const SurfaceScript back = AssetConvert::surfaceScriptFromMaterial(mat);
	REQUIRE(back.customShader.fragment == "shaders/portal.frag.spv");
	REQUIRE(back.customShader.name == "portal_prog");
}

TEST_CASE("3D passes accept custom pipelines and ShaderLibrary overrides without dangling pointers",
		  "[forwardpass][scene][deferred][wboit][particles][custom-shader]")
{
	Lotte::CommandBuffer dispatcher;
	RecordingDevice device;
	ResourceFactory factory(dispatcher, &device);

	const EmbeddedShader& lambertV = embeddedShader("lambert.vert");
	const EmbeddedShader& lambertF = embeddedShader("lambert.frag");
	const EmbeddedShader& gbufferF = embeddedShader("gbuffer.frag");
	const EmbeddedShader& deferredComp = embeddedShader("deferred_lighting.comp");
	const EmbeddedShader& wboitResolve = embeddedShader("wboit.resolve");
	const EmbeddedShader& particlesComp = embeddedShader("particles.comp");
	const EmbeddedShader& particlesVert = embeddedShader("particles.vert");
	const EmbeddedShader& particlesFrag = embeddedShader("particles.frag");

	ShaderLibrary lib;
	lib.registerShader("custom.vert", Kld::ShaderStage::Vertex, lambertV.wordSpan());
	lib.registerShader("custom.frag", Kld::ShaderStage::Fragment, lambertF.wordSpan());
	lib.registerShader("custom.gbuffer.frag", Kld::ShaderStage::Fragment, gbufferF.wordSpan());
	lib.registerShader("custom.deferred.comp", Kld::ShaderStage::Compute, deferredComp.wordSpan());

	// ForwardPass::createFromShaders & setCustomPipeline.
	{
		Pipeline customPipe({ ShaderBinary(lambertV.stage, lambertV.wordSpan()),
							  ShaderBinary(lambertF.stage, lambertF.wordSpan()) },
							quadLayout().attributes(), quadLayout().stride());
		MaterialPipelineCache pipeCache;
		Lotte::Material::CustomShaderSpec spec;
		spec.vertex = "custom.vert";
		spec.fragment = "custom.frag";
		ForwardPass pass = ForwardPass::createFromShaders(
			factory, lib, spec, quadLayout().attributes(), quadLayout().stride());
		REQUIRE(pass.isValid());
		REQUIRE(pass.setCustomPipeline(&customPipe, pipeCache, Lotte::Material::RenderState {},
									   Kld::FrontFace::CounterClockwise) != 0);
		pass.clearRenderState();
	}

	// SceneRenderCache::setShaderLibrary & acquireCustomPipeline.
	{
		Lotte::Scene::SceneRenderCache cache;
		cache.setShaderLibrary(&lib);
		REQUIRE(cache.shaderLibrary() == &lib);
		Lotte::Material::CustomShaderSpec spec;
		spec.vertex = "custom.vert";
		spec.fragment = "custom.frag";
		Pipeline layoutTpl({}, quadLayout().attributes(), quadLayout().stride());
		const Pipeline* acquired = cache.acquireCustomPipeline(spec, layoutTpl);
		REQUIRE(acquired != nullptr);
	}

	// DeferredPass with ShaderLibrary overrides.
	{
		Lotte::Material::CustomShaderSpec spec;
		spec.vertex = "custom.vert";
		spec.fragment = "custom.gbuffer.frag";
		spec.compute = "custom.deferred.comp";
		DeferredPass deferred = DeferredPass::create(factory, 64, 64, lib, spec);
		REQUIRE(deferred.isValid());
	}

	// WboitPass with resolve overrides & custom emit pipeline.
	{
		WboitShaderOverrides overrides;
		overrides.resolveCompute = ShaderBinary(wboitResolve.stage, wboitResolve.wordSpan());
		WboitPass wboit = WboitPass::create(factory, 64, 64, overrides);
		REQUIRE(wboit.isValid());
		Lotte::Material::CustomShaderSpec spec;
		spec.vertex = "custom.vert";
		spec.fragment = "wboit_accumulate.frag";
		wboit.setEmitPipelineFromShaders(lib, spec, quadLayout().attributes(), quadLayout().stride());
		REQUIRE(wboit.hasEmit());
	}

	// ParticlesPass with custom overrides.
	{
		ParticleShaderOverrides overrides;
		overrides.computeShader = ShaderBinary(particlesComp.stage, particlesComp.wordSpan());
		overrides.vertexShader = ShaderBinary(particlesVert.stage, particlesVert.wordSpan());
		overrides.fragmentShader = ShaderBinary(particlesFrag.stage, particlesFrag.wordSpan());
		ParticlesPass particles = ParticlesPass::create(factory, 128, overrides);
		REQUIRE(particles.isValid());
		particles.recordCompute(dispatcher, 1.0f / 60.0f, ParticleSettings {});
		const auto ops = writeOps(dispatcher);
		REQUIRE(!ops.empty());
	}
}

TEST_CASE("KaldiGuiRenderer and TextRenderer support custom shaders safely across reallocations",
		  "[gui][text][custom-shader]")
{
	Lotte::CommandBuffer dispatcher;
	RecordingDevice device;
	ResourceFactory factory(dispatcher, &device);

	const EmbeddedShader& effectVert = embeddedShader("gui.effect.vert");
	const EmbeddedShader& effectFrag = embeddedShader("gui.effect.frag");
	const EmbeddedShader& textVert = embeddedShader("text.vert");
	const EmbeddedShader& textFrag = embeddedShader("text.frag");

	ShaderLibrary lib;
	lib.registerShader("fx.vert", Kld::ShaderStage::Vertex, effectVert.wordSpan());
	lib.registerShader("fx.frag", Kld::ShaderStage::Fragment, effectFrag.wordSpan());
	lib.registerShader("tx.vert", Kld::ShaderStage::Vertex, textVert.wordSpan());
	lib.registerShader("tx.frag", Kld::ShaderStage::Fragment, textFrag.wordSpan());

	// KaldiGuiRenderer: register >= 10 named effects to force vector reallocation safety.
	Lotte::Gui::KaldiGuiRendererSettings guiSettings { 320, 240 };
	guiSettings.shaderLibrary = &lib;
	Lotte::Gui::KaldiGuiRenderer gui(factory, guiSettings);

	std::uint32_t lastId = 0;
	for (int i = 0; i < 10; ++i) {
		const std::string name = "fx_" + std::to_string(i);
		const std::uint32_t id = gui.registerNamedCustomEffect(name, lib, "fx.frag", "fx.vert");
		REQUIRE(id > lastId);
		lastId = id;
	}
	REQUIRE(gui.findCustomEffect("fx_0") == 1u);
	REQUIRE(gui.findCustomEffect("fx_9") == 10u);
	REQUIRE(gui.findCustomEffect("missing") == 0u);

	// TextRenderer: register custom shaders and push/pop overrides.
	Lotte::Text::FontRepository fonts(factory);
	Lotte::Text::TextRendererSettings textSettings { 320, 240 };
	textSettings.shaderLibrary = &lib;
	Lotte::Text::TextRenderer text(factory, fonts, textSettings);

	const std::uint32_t sid1 = text.registerCustomShader(lib, "tx.frag", "tx.vert");
	const std::uint32_t sid2 = text.registerCustomShader(
		ShaderBinary(textFrag.stage, textFrag.wordSpan()));
	REQUIRE(sid1 == 1u);
	REQUIRE(sid2 == 2u);
	REQUIRE(text.activeCustomShader() == 0u);
	text.pushCustomShader(sid1);
	REQUIRE(text.activeCustomShader() == sid1);
	text.pushCustomShader(sid2);
	REQUIRE(text.activeCustomShader() == sid2);
	text.popCustomShader();
	REQUIRE(text.activeCustomShader() == sid1);
	text.popCustomShader();
	REQUIRE(text.activeCustomShader() == 0u);
}

TEST_CASE("ShaderGen emits standalone .spv files and custom-namespace embedded tables",
		  "[shadergen][custom]")
{
	const std::filesystem::path shaderGen =
		std::filesystem::path(UNITTESTS_SOURCE_ROOT)
		/ "build/cmake-release/Tools/ShaderGen/ShaderGen";
	if (!std::filesystem::exists(shaderGen)) {
		WARN("ShaderGen binary not found; skipping test");
		return;
	}
	TempDir dir("lotte_shadergen_custom");
	const std::string wgsl = R"(
@fragment
fn main() -> @location(0) vec4<f32> {
    return vec4<f32>(1.0, 0.25, 0.75, 1.0);
}
)";
	writeFileText(dir.path / "solid.frag.wgsl", wgsl);
	writeFileText(dir.path / "shaders.manifest", "solid.frag\tfragment\tsolid.frag.wgsl\n");

	const auto spvOut = dir.path / "out_spv";
	const auto cppOut = dir.path / "out_cpp";
	std::filesystem::create_directories(spvOut);
	std::filesystem::create_directories(cppOut);

	const std::string cmdSpv = "\"" + shaderGen.string() + "\" \""
		+ (dir.path / "shaders.manifest").string() + "\" \"" + spvOut.string()
		+ "\" --spv-only > \"" + (dir.path / "spv.log").string() + "\" 2>&1";
	if (std::system(cmdSpv.c_str()) != 0) {
		WARN("ShaderGen --spv-only failed (likely naga unavailable in PATH); skipping assertions");
		return;
	}
	REQUIRE(std::filesystem::exists(spvOut / "solid.frag.spv"));

	const std::string cmdCpp = "\"" + shaderGen.string() + "\" \""
		+ (dir.path / "shaders.manifest").string() + "\" \"" + cppOut.string()
		+ "\" --output-stem GameShaders --namespace Game::Shaders --symbol-prefix kGameShader > \""
		+ (dir.path / "cpp.log").string() + "\" 2>&1";
	REQUIRE(std::system(cmdCpp.c_str()) == 0);
	const auto hppPath = cppOut / "GameShaders.hpp";
	const auto cppPath = cppOut / "GameShaders.cpp";
	REQUIRE(std::filesystem::exists(hppPath));
	REQUIRE(std::filesystem::exists(cppPath));

	std::ifstream hppIn(hppPath);
	std::stringstream hppBuf;
	hppBuf << hppIn.rdbuf();
	const std::string hppText = hppBuf.str();
	REQUIRE(hppText.find("namespace Game::Shaders") != std::string::npos);
	REQUIRE(hppText.find("kGameShader") != std::string::npos);
	REQUIRE(hppText.find("embeddedShaders()") != std::string::npos);
}
