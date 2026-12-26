/**
 * @file Batch7Tests.cpp
 * @brief Batch 7 tests for Lotte immediate 3D debug draw, pose blending/IK, PBR GPU skinning, and dynamic motion vectors.
 */
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <Lotte/GFX/LteDebugDraw.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneSkin.hpp>
#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <memory>

namespace {

using namespace Lotte::Gfx;
using namespace Lotte::Scene;

bool allFinite(std::span<const DebugLineVertex> verts) {
	for (const DebugLineVertex& v : verts) {
		if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z))
			return false;
	}
	return true;
}

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& dispatcher) {
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

} // namespace

TEST_CASE("DebugDrawBuffer emits finite primitives across depth buckets and projects labels", "[debugdraw][lotte]") {
	DebugDrawBuffer buf;
	REQUIRE(buf.empty());

	buf.line({ 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0, 1 });
	buf.axes(glm::translate(glm::mat4(1.0f), glm::vec3(1, 2, 3)), 0.5f);
	buf.aabb(Elv::Util::Aabb { { -1, -1, -1 }, { 1, 1, 1 } }, { 0, 1, 0, 1 });
	buf.obb(Elv::Util::Obb { { 0, 0, 0 }, glm::mat3(1.0f), { 1, 2, 3 } }, { 0, 1, 1, 1 });
	buf.sphere(Elv::Util::Sphere { { 0, 0, 0 }, 2.0f }, { 1, 1, 0, 1 }, 12u);
	buf.capsule(Elv::Util::Capsule { { 0, -1, 0 }, { 0, 1, 0 }, 0.5f }, { 1, 0, 1, 1 }, 8u);
	buf.cone({ 0, 2, 0 }, { 0, -1, 0 }, 3.0f, 0.4f, { 1, 0.5f, 0, 1 }, 12u);
	buf.ray(Elv::Util::Ray { { 0, 0, 0 }, { 0, 0, -1 } }, 5.0f, { 1, 1, 1, 1 });

	Camera cam;
	cam.lookAt({ 0, 0, 5 }, { 0, 0, 0 });
	cam.setPerspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);
	buf.frustum(glm::inverse(cam.canonicalViewProjection()), { 0.8f, 0.8f, 0.8f, 1.0f });

	Lotte::Material::PunctualLight point;
	point.kind = Lotte::Material::LightKind::Point;
	point.range = 4.0f;
	buf.lightGizmo(point, { 1, 1, 0, 1 });

	Lotte::Material::PunctualLight spot;
	spot.kind = Lotte::Material::LightKind::Spot;
	spot.range = 6.0f;
	spot.outerConeRadians = 0.5f;
	buf.lightGizmo(spot, { 1, 0.5f, 0.2f, 1 });

	Lotte::Material::IrradianceProbeGrid grid({ -2, -2, -2 }, { 2, 2, 2 }, { 2, 2, 2 });
	buf.probeGrid(grid, { 0.5f, 0.5f, 1, 1 });

	auto root = std::make_shared<SceneTransform>("root");
	auto child = std::make_shared<SceneTransform>("child");
	child->setPosition({ 0.0, 1.0, 0.0 });
	root->addChild(child);
	SceneSkinNode skin("skin");
	skin.setJoints({ root, child });
	buf.skeleton(skin, { 1, 0, 0, 1 });

	REQUIRE_FALSE(buf.empty());
	REQUIRE(buf.depthTestedVertices().size() % 2u == 0u);
	REQUIRE(buf.overlayVertices().size() % 2u == 0u);
	REQUIRE(buf.overlayVertices().size() >= 2u); // skeleton bone + joint crosses
	REQUIRE(allFinite(buf.depthTestedVertices()));
	REQUIRE(allFinite(buf.overlayVertices()));

	buf.label({ 0, 0, 0 }, "origin");
	buf.label({ 0, 0, 20 }, "behind");
	const auto projected = buf.projectLabels(cam, { 1280.0f, 720.0f });
	REQUIRE(projected.size() == 2u);
	REQUIRE(projected[0].visible);
	REQUIRE(projected[0].screenPosition.x == Catch::Approx(640.0f).margin(1.0f));
	REQUIRE(projected[0].screenPosition.y == Catch::Approx(360.0f).margin(1.0f));
	REQUIRE_FALSE(projected[1].visible);

	buf.clear();
	REQUIRE(buf.empty());
	REQUIRE(buf.lineCount() == 0u);
}

TEST_CASE("DebugDrawSettings integrate with Elv::Util::RuntimeSettings", "[debugdraw][lotte]") {
	Elv::Util::RuntimeSettings settings;
	registerDebugDrawSettings(settings, "debug.draw.");
	REQUIRE(settings.has("debug.draw.enabled"));
	REQUIRE(settings.has("debug.draw.depth_tested"));
	REQUIRE(settings.has("debug.draw.overlay"));
	REQUIRE(settings.has("debug.draw.labels"));

	const auto initial = readDebugDrawSettings(settings);
	REQUIRE(initial.enabled);
	REQUIRE(initial.depthTestedEnabled);
	REQUIRE(initial.overlayEnabled);
	REQUIRE(initial.labelsEnabled);

	REQUIRE(settings.set("debug.draw.overlay", false) == Elv::Util::SetResult::Ok);
	REQUIRE(settings.set("debug.draw.labels", false) == Elv::Util::SetResult::Ok);
	const auto updated = readDebugDrawSettings(settings);
	REQUIRE(updated.enabled);
	REQUIRE(updated.depthTestedEnabled);
	REQUIRE_FALSE(updated.overlayEnabled);
	REQUIRE_FALSE(updated.labelsEnabled);
}

TEST_CASE("DebugDrawPass records depth-tested and overlay DrawLines commands", "[debugdraw][lotte]") {
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	DebugDrawPass pass = DebugDrawPass::create(factory);
	REQUIRE(pass.isValid());

	RenderTargetDescription desc;
	desc.width = 64;
	desc.height = 64;
	desc.colorFormat = Kld::TextureFormat::RGBA16F;
	desc.depth = true;
	RenderTarget target = RenderTarget::create(factory, desc);

	Camera cam;
	cam.lookAt({ 0, 0, 5 }, { 0, 0, 0 });
	DebugDrawBuffer buf;
	buf.line({ -1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0, 1 }, DebugDrawDepthMode::DepthTested);
	buf.line({ 0, -1, 0 }, { 0, 1, 0 }, { 0, 1, 0, 1 }, DebugDrawDepthMode::Overlay);

	const std::size_t beforeDisabled = writeOps(commands).size();
	DebugDrawSettings disabled;
	disabled.enabled = false;
	pass.record(target, cam, buf, disabled);
	REQUIRE(writeOps(commands).size() == beforeDisabled);

	DebugDrawSettings enabled;
	enabled.lineThickness = 2.0f;
	pass.record(target, cam, buf, enabled);
	const auto ops = writeOps(commands);
	std::size_t lineDraws = 0;
	std::size_t depthStates = 0;
	bool sawDepthTestOn = false;
	bool sawDepthTestOff = false;
	for (std::size_t i = beforeDisabled; i < ops.size(); ++i) {
		const auto& cmd = ops[i];
		if (cmd.opcode == Kld::Opcode::DrawLines) {
			++lineDraws;
			CHECK(cmd.opt.opDrawLines.thickness == Catch::Approx(2.0f));
		} else if (cmd.opcode == Kld::Opcode::SetDepthStencilState) {
			++depthStates;
			if (cmd.opt.opSetDepthStencilState.depthTestEnabled) sawDepthTestOn = true;
			else sawDepthTestOff = true;
		}
	}
	REQUIRE(lineDraws == 2u);
	REQUIRE(depthStates == 2u);
	REQUIRE(sawDepthTestOn);
	REQUIRE(sawDepthTestOff);
}
