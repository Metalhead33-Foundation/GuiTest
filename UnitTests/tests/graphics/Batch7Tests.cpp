/**
 * @file Batch7Tests.cpp
 * @brief Batch 7 tests for Lotte immediate 3D debug draw, pose blending/IK, PBR GPU skinning, and dynamic motion vectors.
 */
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <Lotte/GFX/LteDebugDraw.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteMorphUpload.hpp>
#include <Lotte/GFX/LteMotionBlurPass.hpp>
#include <Lotte/GFX/LteOutlinePass.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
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

// ---------------------------------------------------------------------------
// Feature 7.3 — Full textured PBR GPU skinning, instanced skinning & outlines
// ---------------------------------------------------------------------------

namespace {

VertexLayout fullPbrSkinnedLayout() {
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.with(VertexChannel::Joints0)
		.with(VertexChannel::Weights0)
		.build();
}

MeshData fullPbrSkinnedQuad() {
	MeshData mesh { fullPbrSkinnedLayout() };
	const float positions[4][3] { { -1, -1, 0 }, { 1, -1, 0 }, { 1, 1, 0 }, { -1, 1, 0 } };
	const float normal[3] { 0, 0, 1 };
	const float tangent[4] { 1, 0, 0, 1 };
	const float colour[4] { 1, 1, 1, 1 };
	const float uv[4][2] { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	const float joints[4] { 0, 0, 0, 0 };
	const float weights[4] { 1, 0, 0, 0 };
	for (int i = 0; i < 4; ++i) {
		const std::uint32_t v = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(v, VertexChannel::Position, positions[i]));
		REQUIRE(mesh.setVertexChannel(v, VertexChannel::Normal, normal));
		REQUIRE(mesh.setVertexChannel(v, VertexChannel::Tangent, tangent));
		REQUIRE(mesh.setVertexChannel(v, VertexChannel::Colour0, colour));
		REQUIRE(mesh.setVertexChannel(v, VertexChannel::TexCoord0, uv[i]));
		REQUIRE(mesh.setVertexChannel(v, VertexChannel::TexCoord1, uv[i]));
		REQUIRE(mesh.setVertexChannel(v, VertexChannel::Joints0, joints));
		REQUIRE(mesh.setVertexChannel(v, VertexChannel::Weights0, weights));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[6] { 0, 1, 2, 0, 2, 3 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

Pipeline makeVertFragPipeline(const VertexLayout& layout, const char* vsName, const char* fsName) {
	const EmbeddedShader& vs = embeddedShader(vsName);
	const EmbeddedShader& fs = embeddedShader(fsName);
	return Pipeline({ ShaderBinary(vs.stage, vs.wordSpan()), ShaderBinary(fs.stage, fs.wordSpan()) },
		layout.attributes(), layout.stride());
}

} // namespace

TEST_CASE("Skinned PBR vertex shaders emit UVs and tangents in cross-compiled GLSL", "[forwardpass][skin][lotte]") {
	GL::GlslOptions options;
	options.version = 430;
	options.es = false;
	for (const char* name : { "lambert_skinned.vert", "lambert_morph_skinned.vert",
			"lambert_instanced_skinned.vert", "lambert_instanced_morph_skinned.vert" }) {
		const EmbeddedShader& vs = embeddedShader(name);
		const std::string glsl = GL::spirvToGlsl(vs.descriptor(), options);
		CHECK(glsl.find("out vec2") != std::string::npos); // UV0 / UV1 outputs
		CHECK(glsl.find("out vec4") != std::string::npos); // tangent / colour outputs
	}
}

TEST_CASE("Textured PBR skinned, instanced-skinned, shadow, and outline passes record cleanly", "[forwardpass][skin][outline][lotte]") {
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	const VertexLayout layout = fullPbrSkinnedLayout();
	const MeshData mesh = fullPbrSkinnedQuad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	MeshDrawRange range = drawRangesOf(mesh).front();
	range.instanceCount = 2u;

	RenderTargetDescription desc;
	desc.width = 32;
	desc.height = 32;
	desc.colorFormat = Kld::TextureFormat::RGBA16F;
	desc.depth = true;
	RenderTarget target = RenderTarget::create(factory, desc);

	UploadedSkinPalette palette(1);
	palette.recordCreate(commands);
	std::vector<InstanceRecord> instanceRecords(2);
	InstanceBuffer instances = InstanceBuffer::create(factory, instanceRecords);
	REQUIRE(instances.isValid());

	FrameUniforms frame;
	Lotte::Material::SurfaceConstants surface;
	MaterialTextureHandles textures;
	const std::array<Kld::HandleId, 3> shadows { 0, 0, 0 };

	// Textured PBR skinned forward draw.
	{
		ForwardPass fwd = ForwardPass::createSkinned(factory,
			makeVertFragPipeline(layout, "lambert_skinned.vert", "lambert.frag"),
			SkinPaletteForm::Matrix, SkinPaletteBinding::StorageBuffer);
		REQUIRE(fwd.isValid());
		MeshDrawRange single = range;
		single.instanceCount = 1u;
		fwd.record(target, frame, surface, view, single, palette, shadows, textures);
	}

	// Instanced + skinned forward draw.
	{
		ForwardPass fwd = ForwardPass::createInstancedSkinned(factory,
			makeVertFragPipeline(layout, "lambert_instanced_skinned.vert", "lambert.frag"));
		REQUIRE(fwd.isValid());
		fwd.setInstanceBuffer(instances.handle(), instances.count());
		fwd.record(target, frame, surface, view, range, palette, shadows, textures);
		const auto ops = writeOps(commands);
		bool sawInstanced = false;
		for (const auto& op : ops) {
			if (op.opcode == Kld::Opcode::DrawIndexedTrianglesInstanced) sawInstanced = true;
		}
		REQUIRE(sawInstanced);
	}

	// Instanced + morph + skinned forward draw.
	{
		ForwardPass fwd = ForwardPass::createInstancedMorphedSkinned(factory,
			makeVertFragPipeline(layout, "lambert_instanced_morph_skinned.vert", "lambert.frag"));
		REQUIRE(fwd.isValid());
		fwd.setInstanceBuffer(instances.handle(), instances.count());
		fwd.record(target, frame, surface, view, range, palette, shadows, textures);
	}

	// Instanced + skinned shadow caster.
	{
		ShadowPass shadow = ShadowPass::createInstancedSkinned(factory,
			makeVertFragPipeline(layout, "shadow_instanced_skinned.vert", "shadow.frag"));
		REQUIRE(shadow.isValid());
		shadow.record(target, glm::mat4(1.0f), view, range, palette, instances);
	}

	// Skinned selection outline mask.
	{
		OutlinePass outline = OutlinePass::create(factory, 32, 32, factory.conventions(),
			target.depthImage().id());
		REQUIRE(outline.isValid());
		outline.setSkinnedMaskPipeline(
			makeVertFragPipeline(layout, "lambert_skinned.vert", "outline.frag"),
			SkinPaletteBinding::StorageBuffer);
		REQUIRE(outline.hasSkinnedMaskPipeline());
		MeshDrawRange single = range;
		single.instanceCount = 1u;
		OutlineDraw draw;
		draw.mesh = view;
		draw.range = single;
		draw.skinPalette = &palette;
		const std::array<OutlineDraw, 1> draws { draw };
		outline.recordMask(frame, draws);
	}
}

// ---------------------------------------------------------------------------
// Feature 7.4 — Dynamic per-object, skinned & morphed motion vectors
// ---------------------------------------------------------------------------

TEST_CASE("dynamicScreenVelocity matches stationary camera and detects object motion", "[motionblur][velocity][lotte]") {
	Camera cam;
	cam.lookAt({ 0, 0, 5 }, { 0, 0, 0 });
	cam.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const glm::mat4 vp = cam.canonicalViewProjection();

	// Stationary object + stationary camera -> zero velocity.
	const glm::fvec2 zeroVel = dynamicScreenVelocity({ 0, 0, 0 }, { 0, 0, 0 }, vp, vp);
	CHECK(zeroVel.x == Catch::Approx(0.0f).margin(1e-6f));
	CHECK(zeroVel.y == Catch::Approx(0.0f).margin(1e-6f));

	// Moving object to +X with stationary camera -> positive X velocity.
	const glm::fvec2 moved = dynamicScreenVelocity({ 1, 0, 0 }, { 0, 0, 0 }, vp, vp);
	CHECK(moved.x > 0.05f);
	CHECK(moved.y == Catch::Approx(0.0f).margin(1e-5f));

	// Point behind camera clamps safely to zero.
	const glm::fvec2 behind = dynamicScreenVelocity({ 0, 0, 20 }, { 0, 0, 0 }, vp, vp);
	CHECK(behind.x == 0.0f);
	CHECK(behind.y == 0.0f);

	// Parity with screenVelocity for static world points under both y-up and y-down.
	Camera prevCam = cam;
	prevCam.lookAt({ 0.5f, 0.25f, 5.0f }, { 0, 0, 0 });
	const glm::mat4 prevVp = prevCam.canonicalViewProjection();
	const glm::fvec2 yDownVel = dynamicScreenVelocity({ 0.2f, 0.1f, 0.0f }, { 0.2f, 0.1f, 0.0f },
		vp, prevVp, ClipSpaceConventions::fromYAxis(Kld::ClipSpaceYAxis::Down));
	const glm::fvec2 yUpVel = dynamicScreenVelocity({ 0.2f, 0.1f, 0.0f }, { 0.2f, 0.1f, 0.0f },
		vp, prevVp, ClipSpaceConventions::fromYAxis(Kld::ClipSpaceYAxis::Up));
	CHECK(yDownVel.x == Catch::Approx(yUpVel.x).margin(1e-5f));
	CHECK(yDownVel.y == Catch::Approx(-yUpVel.y).margin(1e-5f));
}

TEST_CASE("VelocityPass records rigid, skinned, and morphed-skinned dynamic motion vectors", "[motionblur][velocity][lotte]") {
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	RenderTargetDescription desc;
	desc.width = 32;
	desc.height = 32;
	desc.colorFormat = Kld::TextureFormat::RGBA16F;
	desc.depth = true;
	RenderTarget scene = RenderTarget::create(factory, desc);

	VelocityPass velocity = VelocityPass::create(factory, 32, 32, factory.conventions(),
		scene.depthImage().id());
	REQUIRE(velocity.isValid());

	const VertexLayout layout = fullPbrSkinnedLayout();
	const MeshData mesh = fullPbrSkinnedQuad();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();

	velocity.setDynamicPipelines(
		makeVertFragPipeline(layout, "velocity_dynamic.vert", "velocity_dynamic.frag"),
		makeVertFragPipeline(layout, "velocity_dynamic_skinned.vert", "velocity_dynamic.frag"));
	REQUIRE(velocity.hasDynamicPipelines());
	REQUIRE(velocity.hasSkinnedDynamicPipeline());

	UploadedSkinPalette curSkin(1);
	UploadedSkinPalette prevSkin(1);
	curSkin.recordCreate(commands);
	prevSkin.recordCreate(commands);

	MorphTargetSet morphSet;
	morphSet.setVertexCount(4u);
	MorphTarget target;
	target.positions.assign(4u, glm::fvec3(0.0f, 0.5f, 0.0f));
	REQUIRE(morphSet.addTarget(target, 0.8f));
	morphSet.rememberWeights();
	morphSet.setWeight(0u, 0.2f);
	UploadedMorphTargets uploadedMorph = UploadedMorphTargets::create(factory, morphSet);
	MorphPreviousWeights prevMorph = MorphPreviousWeights::create(factory, morphSet);

	Camera cam;
	cam.lookAt({ 0, 0, 5 }, { 0, 0, 0 });
	const glm::mat4 vp = cam.canonicalViewProjection();

	const std::size_t before = writeOps(commands).size();
	velocity.record(scene.depthImage().id(), glm::inverse(vp), vp);

	DynamicVelocityDraw rigid;
	rigid.mesh = view;
	rigid.range = range;
	rigid.currentModel = glm::translate(glm::mat4(1.0f), glm::vec3(0.5f, 0.0f, 0.0f));

	DynamicVelocityDraw skinned;
	skinned.mesh = view;
	skinned.range = range;
	skinned.currentSkin = &curSkin;
	skinned.previousSkin = &prevSkin;
	skinned.morphTargets = &uploadedMorph;
	skinned.previousMorphWeights = &prevMorph;

	const std::array<DynamicVelocityDraw, 2> draws { rigid, skinned };
	velocity.recordDynamic(vp, vp, draws);

	const auto ops = writeOps(commands);
	std::size_t indexedDraws = 0;
	bool sawPrevSkinSlot = false;
	bool sawPrevMorphSlot = false;
	for (std::size_t i = before; i < ops.size(); ++i) {
		if (ops[i].opcode == Kld::Opcode::DrawIndexedTriangles) ++indexedDraws;
		if (ops[i].opcode == Kld::Opcode::BindStorageBuffer) {
			if (ops[i].opt.opBindStorageBuffer.slot == 1u) sawPrevSkinSlot = true;
			if (ops[i].opt.opBindStorageBuffer.slot == 7u) sawPrevMorphSlot = true;
		}
	}
	REQUIRE(indexedDraws == 2u);
	REQUIRE(sawPrevSkinSlot);
	REQUIRE(sawPrevMorphSlot);
}
