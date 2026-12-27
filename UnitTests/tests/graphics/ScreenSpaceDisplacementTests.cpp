/**
 * @file ScreenSpaceDisplacementTests.cpp
 * @brief Tests for Screen Space Displacement (SSD) CPU references, GPU command recording, and
 *        HdrChain integration.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LteScreenSpaceDisplacement.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <vector>

namespace {

using Lotte::CommandBuffer;

std::vector<Kld::GfxOp> writeOps(CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

} // namespace

TEST_CASE("Screen Space Displacement shader is embedded", "[postchain][ssd]")
{
	const Lotte::Gfx::EmbeddedShader* shader = Lotte::Gfx::findEmbeddedShader("ssd.comp");
	REQUIRE(shader != nullptr);
	CHECK(shader->stage == Kld::ShaderStage::Compute);
	CHECK(shader->wordCount > 0u);
}

TEST_CASE("Screen Space Displacement CPU reference helpers behave consistently",
	"[postchain][ssd]")
{
	using namespace Lotte::Gfx;

	CHECK(ssdEdgeFadeFactor(glm::fvec2(0.5f, 0.5f), 0.04f) == Catch::Approx(1.0f));
	CHECK(ssdEdgeFadeFactor(glm::fvec2(0.0f, 0.5f), 0.04f) == Catch::Approx(0.0f));
	CHECK(ssdEdgeFadeFactor(glm::fvec2(0.02f, 0.5f), 0.04f) == Catch::Approx(0.5f));
	CHECK(ssdEdgeFadeFactor(glm::fvec2(0.0f, 0.0f), 0.0f) == Catch::Approx(1.0f));

	const ScreenSpaceDisplacementSettings defaults;
	CHECK(defaults.scale == Catch::Approx(0.015f));
	CHECK(defaults.maxScreenPixels == Catch::Approx(8.0f));
	CHECK(defaults.creviceOcclusion == Catch::Approx(0.18f));
	CHECK(defaults.fadeStart == Catch::Approx(12.0f));
	CHECK(defaults.fadeEnd == Catch::Approx(35.0f));
	CHECK(defaults.silhouetteThreshold == Catch::Approx(0.08f));

	CHECK(ssdDistanceFadeFactor(10.0f, 20.0f, 60.0f) == Catch::Approx(1.0f));
	CHECK(ssdDistanceFadeFactor(40.0f, 20.0f, 60.0f) == Catch::Approx(0.5f));
	CHECK(ssdDistanceFadeFactor(80.0f, 20.0f, 60.0f) == Catch::Approx(0.0f));

	const float flat = ssdDeriveHeight(glm::fvec3(0.5f), glm::fvec3(0.5f));
	const float peak = ssdDeriveHeight(glm::fvec3(1.5f), glm::fvec3(0.2f));
	const float valley = ssdDeriveHeight(glm::fvec3(0.1f), glm::fvec3(1.0f));
	CHECK(peak > flat);
	CHECK(flat > valley);
	CHECK(peak <= 1.0f);
	CHECK(valley >= 0.0f);

	const glm::fvec3 displaced = ssdDisplacedWorldPosition(
		glm::fvec3(1.0f, 2.0f, 3.0f), glm::fvec3(0.0f, 1.0f, 0.0f), 0.5f, 0.2f);
	CHECK(displaced.x == Catch::Approx(1.0f));
	CHECK(displaced.y == Catch::Approx(2.1f));
	CHECK(displaced.z == Catch::Approx(3.0f));

	const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const glm::mat4 view = glm::lookAt(glm::vec3(0.0f, 0.0f, 2.0f), glm::vec3(0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::fvec2 viewport(640.0f, 480.0f);
	const glm::fvec2 clamped = ssdProjectDisplacement(proj * view,
		glm::fvec3(0.0f), glm::fvec3(1.0f, 0.0f, 0.0f), 10.0f, viewport, 20.0f);
	CHECK(glm::length(clamped * viewport) == Catch::Approx(20.0f).margin(0.05f));
}

TEST_CASE("ScreenSpaceDisplacementPass records expected compute bindings and barriers",
	"[postchain][ssd]")
{
	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::ScreenSpaceDisplacementPass::create(factory, 0, 16));

	Lotte::Gfx::ScreenSpaceDisplacementPass pass =
		Lotte::Gfx::ScreenSpaceDisplacementPass::create(factory, 32, 24);
	REQUIRE(pass.isValid());
	CHECK(pass.resultColorImage() != 0u);
	CHECK(pass.resultDepthImage() != 0u);
	CHECK(pass.resultNormalImage() != 0u);
	CHECK(pass.resultAmbientImage() != 0u);

	const std::size_t before = writeOps(commands).size();
	Lotte::Gfx::ScreenSpaceDisplacementSettings settings;
	settings.enabled = true;
	const glm::mat4 vp = glm::perspectiveRH_ZO(glm::radians(60.0f), 4.0f / 3.0f, 0.1f, 100.0f);
	pass.record(101u, 102u, 103u, 104u, glm::inverse(vp), settings);

	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> recorded(
		all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	CHECK(countOps(recorded, Kld::Opcode::UpdateBufferObject) == 1u);
	CHECK(countOps(recorded, Kld::Opcode::BindComputePipeline) == 1u);
	CHECK(countOps(recorded, Kld::Opcode::BindTexture) == 5u);
	CHECK(countOps(recorded, Kld::Opcode::BindSampler) == 1u);
	CHECK(countOps(recorded, Kld::Opcode::BindUniformBuffer) == 1u);
	CHECK(countOps(recorded, Kld::Opcode::BindStorageImage) == 4u);
	CHECK(countOps(recorded, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(recorded, Kld::Opcode::ImageBarrier) == 4u);

	bool saw192ByteUniform = false;
	for (const Kld::GfxOp& op : recorded) {
		if (op.opcode == Kld::Opcode::BindUniformBuffer
			&& op.opt.opBindUniformBuffer.size == 192u) {
			saw192ByteUniform = true;
		}
	}
	CHECK(saw192ByteUniform);

	const std::size_t beforeSurfaceData = writeOps(commands).size();
	pass.record(101u, 102u, 103u, 104u, glm::inverse(vp), settings, 205u, true);
	const std::vector<Kld::GfxOp> allAfter = writeOps(commands);
	bool sawSurfaceDataSlot4 = false;
	for (std::size_t i = beforeSurfaceData; i < allAfter.size(); ++i) {
		const Kld::GfxOp& op = allAfter[i];
		if (op.opcode == Kld::Opcode::BindTexture
			&& op.opt.opBindTexture.slot == 4u
			&& op.opt.opBindTexture.texture == 205u) {
			sawSurfaceDataSlot4 = true;
			break;
		}
	}
	CHECK(sawSurfaceDataSlot4);
}

TEST_CASE("HdrChain integrates Screen Space Displacement before SSAO and supports lazy enable",
	"[postchain][ssd]")
{
	CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);

	Lotte::Gfx::HdrChainDescription desc;
	desc.width = 32;
	desc.height = 24;
	desc.aoEnabled = true;
	desc.antialias = Lotte::Gfx::AntialiasMode::None;

	Lotte::Gfx::HdrChain chain = Lotte::Gfx::HdrChain::create(factory, desc);
	REQUIRE(chain.isValid());

	Lotte::Gfx::LinearFrameGraph graph;
	chain.buildPlan(graph);
	const auto hasPass = [&graph](const char* name) {
		for (const auto& pass : graph.passes()) {
			if (pass.name == name) {
				return true;
			}
		}
		return false;
	};
	CHECK_FALSE(hasPass("ssd"));

	// Lazy enable through setScreenSpaceDisplacement().
	Lotte::Gfx::ScreenSpaceDisplacementSettings ssd;
	ssd.enabled = true;
	ssd.scale = 0.08f;
	chain.setScreenSpaceDisplacement(ssd);
	CHECK(chain.isValid());
	CHECK(chain.screenSpaceDisplacement().enabled);
	CHECK(chain.screenSpaceDisplacement().scale == Catch::Approx(0.08f));

	chain.buildPlan(graph);
	CHECK(hasPass("ssd"));

	const std::size_t beforeResolve = writeOps(commands).size();
	const glm::mat4 vp = glm::perspectiveRH_ZO(glm::radians(60.0f), 4.0f / 3.0f, 0.1f, 100.0f);
	chain.resolve(Lotte::Gfx::GradeSettings {}, chain.ldrTarget(), 0u, glm::inverse(vp));
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> recorded(
		all.begin() + static_cast<std::ptrdiff_t>(beforeResolve), all.end());
	// SSD emits 4 storage images + 5 sampled textures in one dispatch ahead of SSAO.
	CHECK(countOps(recorded, Kld::Opcode::BindStorageImage) >= 5u);
	bool sawSsdDispatch = false;
	bool sawSurfaceDataHeight = false;
	const Kld::HandleId expectedSurfaceData = chain.sceneTarget().colorImage(3).id();
	for (const Kld::GfxOp& op : recorded) {
		if (op.opcode == Kld::Opcode::BindStorageImage
			&& op.opt.opBindStorageImage.slot == 3u) {
			sawSsdDispatch = true;
		}
		if (op.opcode == Kld::Opcode::BindTexture
			&& op.opt.opBindTexture.slot == 4u
			&& op.opt.opBindTexture.texture == expectedSurfaceData) {
			sawSurfaceDataHeight = true;
		}
	}
	CHECK(sawSsdDispatch);
	CHECK(sawSurfaceDataHeight);
}
