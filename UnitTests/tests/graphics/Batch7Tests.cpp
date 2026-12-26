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
#include <Lotte/Scene/LteScenePose.hpp>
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

// ---------------------------------------------------------------------------
// Feature 7.2 — Runtime pose blending, masks, root motion, IK & look-at
// ---------------------------------------------------------------------------

TEST_CASE("RigPose, BoneMask, PoseCrossfade, additive blend, and previousPalette work", "[scene][pose][lotte]") {
	SceneGraph graph;
	auto root = std::make_shared<SceneTransform>("root");
	auto spine = std::make_shared<SceneTransform>("spine");
	auto arm = std::make_shared<SceneTransform>("arm");
	spine->setPosition({ 0.0, 1.0, 0.0 });
	arm->setPosition({ 0.5, 0.0, 0.0 });
	root->addChild(spine);
	spine->addChild(arm);
	auto skin = std::make_shared<SceneSkinNode>("skin");
	skin->setJoints({ root, spine, arm });
	graph.addChild(root);
	graph.addChild(skin);

	SceneUpdateContext ctx {};
	skin->update(ctx);
	const glm::mat4 firstPalette0 = skin->palette().matrices()[0];
	root->setPosition({ 2.0, 0.0, 0.0 });
	skin->update(ctx);
	REQUIRE(skin->previousPalette().matrices()[0] == firstPalette0);
	REQUIRE(skin->palette().matrices()[0][3].x == Catch::Approx(2.0f));
	skin->rememberPreviousPalette();
	REQUIRE(skin->previousPalette().matrices()[0] == skin->palette().matrices()[0]);

	RigPose base = RigPose::captureFromSkin(*skin);
	RigPose overlay = base;
	overlay.joint(0).translation = { 10.0, 0.0, 0.0 }; // lower body / root
	overlay.joint(1).translation = { 0.0, 3.0, 0.0 };  // spine
	overlay.joint(2).translation = { 1.5, 0.0, 0.0 };  // arm

	const BoneMask upperMask = BoneMask::fromBranch(*skin, spine->id(), 1.0f, 0.0f);
	REQUIRE(upperMask.weightAt(0) == Catch::Approx(0.0f));
	REQUIRE(upperMask.weightAt(1) == Catch::Approx(1.0f));
	REQUIRE(upperMask.weightAt(2) == Catch::Approx(1.0f));

	const RigPose masked = blendPoses(base, overlay, 1.0f, &upperMask);
	REQUIRE(masked.joint(0).translation.x == Catch::Approx(2.0));
	REQUIRE(masked.joint(1).translation.y == Catch::Approx(3.0));
	REQUIRE(masked.joint(2).translation.x == Catch::Approx(1.5));

	// Crossfade smoothstep midpoint.
	PoseCrossfade fade;
	fade.start(1.0, true);
	REQUIRE(fade.active());
	fade.advance(0.5);
	REQUIRE(fade.weight() == Catch::Approx(0.5f));
	const RigPose mid = fade.evaluate(base, overlay);
	REQUIRE(mid.joint(0).translation.x == Catch::Approx(6.0));
	fade.advance(0.5);
	REQUIRE_FALSE(fade.active());
	REQUIRE(fade.weight() == Catch::Approx(1.0f));

	// Additive blend relative to reference pose.
	RigPose ref = base;
	RigPose addPose = base;
	addPose.joint(1).translation.y += 2.0;
	const RigPose added = blendPoses(base, addPose, 0.5f, nullptr, true, &ref);
	REQUIRE(added.joint(1).translation.y == Catch::Approx(base.joint(1).translation.y + 1.0));
}

TEST_CASE("extractRootMotion handles linear motion and loop wrap-around", "[scene][pose][lotte]") {
	SceneGraph graph;
	auto root = std::make_shared<SceneTransform>("root");
	graph.addChild(root);
	const SceneNodeId ids[1] { root->id() };

	RigPose prev = RigPose::captureFromGraph(graph, ids);
	prev.joint(0).translation = { 1.0, 0.5, 2.0 };
	prev.joint(0).rotation = glm::angleAxis(0.1, glm::dvec3(0.0, 1.0, 0.0));

	RigPose cur = prev;
	cur.joint(0).translation = { 3.0, 0.7, 5.0 };
	cur.joint(0).rotation = glm::angleAxis(0.4, glm::dvec3(0.0, 1.0, 0.0));

	RootMotionSettings s;
	s.extractHorizontalTranslation = true;
	s.extractVerticalTranslation = false;
	s.extractYawRotation = true;
	s.zeroExtractedOnPose = true;

	const RootMotionDelta linear = extractRootMotion(cur, prev, s);
	CHECK(linear.translationDelta.x == Catch::Approx(2.0));
	CHECK(linear.translationDelta.y == Catch::Approx(0.0));
	CHECK(linear.translationDelta.z == Catch::Approx(3.0));
	CHECK(linear.yawDeltaRadians == Catch::Approx(0.3).margin(1e-6));
	CHECK(cur.joint(0).translation.x == Catch::Approx(0.0));
	CHECK(cur.joint(0).translation.y == Catch::Approx(0.7));
	CHECK(cur.joint(0).translation.z == Catch::Approx(0.0));

	// Wrapped loop: prev at 9.0, end at 10.0, start at 0.0, cur at 1.5 -> delta = 2.5.
	RigPose loopStart = RigPose::captureFromGraph(graph, ids);
	RigPose loopEnd = loopStart;
	loopEnd.joint(0).translation = { 10.0, 0.0, 0.0 };
	prev.joint(0).translation = { 9.0, 0.0, 0.0 };
	cur.joint(0).translation = { 1.5, 0.0, 0.0 };
	const RootMotionDelta wrapped = extractRootMotion(cur, prev, s, true, &loopEnd, &loopStart);
	CHECK(wrapped.translationDelta.x == Catch::Approx(2.5));
}

TEST_CASE("solveTwoBoneIk reaches target and solveLookAt respects clamps", "[scene][pose][lotte]") {
	SceneGraph graph;
	auto shoulder = std::make_shared<SceneTransform>("shoulder");
	auto elbow = std::make_shared<SceneTransform>("elbow");
	auto wrist = std::make_shared<SceneTransform>("wrist");
	elbow->setPosition({ 1.0, 0.0, 0.0 });
	wrist->setPosition({ 1.0, 0.0, 0.0 });
	shoulder->addChild(elbow);
	elbow->addChild(wrist);
	graph.addChild(shoulder);

	TwoBoneIkRequest ik;
	ik.rootJoint = shoulder->id();
	ik.midJoint = elbow->id();
	ik.endJoint = wrist->id();
	ik.targetWorld = { 1.0, 1.0, 0.0 };
	ik.poleWorld = { 0.0, 0.0, 1.0 };
	REQUIRE(solveTwoBoneIk(graph, ik));

	const glm::dvec3 reached(wrist->worldMatrix()[3]);
	CHECK(glm::length(reached - ik.targetWorld) < 1e-3);
	CHECK(elbow->worldMatrix()[3].z > 0.0); // bent toward +Z pole

	// Look-at: unclamped target directly on +X.
	auto head = std::make_shared<SceneTransform>("head");
	graph.addChild(head);
	LookAtRequest look;
	look.joint = head->id();
	look.targetWorld = { 5.0, 0.0, 0.0 };
	look.maxYawRadians = glm::radians(45.0);
	REQUIRE(solveLookAt(graph, look));
	const glm::dvec3 aimed = head->rotation() * glm::dvec3(0.0, 0.0, 1.0);
	const double yaw = std::atan2(aimed.x, aimed.z);
	CHECK(yaw == Catch::Approx(glm::radians(45.0)).margin(1e-4)); // clamped to 45 deg
}
