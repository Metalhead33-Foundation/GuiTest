/**
 * @file RendererAdvancedTests.cpp
 * @brief Renderer advanced-feature tests: forward detail/macro uniforms, procedural detail, SSR Hi-Z,
 *        query occlusion, portal consumer bindings, platform adapters and the occluder depth pass.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteOccluderPass.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LtePortalConsumer.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Procedural/LteProceduralMaterial.hpp>
#include <Procedural/LteProceduralMaterialEval.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Sepha/Platform/SphNullWindow.hpp>
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace {

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& commands)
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

void dummyImageReadback(const void*, std::uint32_t, std::uint16_t, std::uint16_t, std::uint32_t,
		void*)
{
}

} // namespace

TEST_CASE("Forward surface uniforms pack detail quality and macro factors", "[detail][forward]")
{
	using namespace Lotte::Material;
	CHECK(sizeof(Lotte::Gfx::MaterialSurfaceUniforms) == 880u);
	MaterialDescription material;
	material.detail.strength = 0.7f;
	material.detail.scale = 5.0f;
	material.detail.quality = DetailQuality::Off;
	material.macro.strength = 0.4f;
	material.macro.scale = 3.0f;
	Lotte::Gfx::MaterialSurfaceUniforms uniforms = Lotte::Gfx::materialSurfaceUniforms(material);
	CHECK(uniforms.detail == glm::fvec4(0.7f, 5.0f, 0.0f, 0.0f));
	CHECK(uniforms.macro == glm::fvec4(0.4f, 3.0f, 0.0f, 0.0f));
	material.detail.quality = DetailQuality::Cheap;
	uniforms = Lotte::Gfx::materialSurfaceUniforms(material);
	CHECK(uniforms.detail.z == 1.0f);
	material.detail.quality = DetailQuality::Full;
	uniforms = Lotte::Gfx::materialSurfaceUniforms(material);
	CHECK(uniforms.detail.z == 2.0f);
	material.surfaceFlags = static_cast<SurfaceFlags>(SurfaceFlag::Mirror);
	uniforms = Lotte::Gfx::materialSurfaceUniforms(material);
	CHECK(uniforms.portal.x == 1.0f);
	material.surfaceFlags = 0;
	CHECK(Lotte::Gfx::materialSurfaceUniforms(material).portal.x == 0.0f);
}

TEST_CASE("Procedural materials derive a tiling detail multiplier", "[detail][procedural]")
{
	using namespace Lotte::Material;
	const Lotte::Procedural::ProceduralMaterialParams params =
		Lotte::Procedural::proceduralParamsForSand(7u);
	const DetailSettings settings = proceduralDetailSettings(params, 0.5f, 4.0f);
	CHECK(settings.strength == Catch::Approx(0.5f));
	CHECK(settings.scale == Catch::Approx(4.0f));
	CHECK(settings.quality == DetailQuality::Full);
	const glm::fvec3 sample = proceduralDetailSample(params, glm::fvec2(0.2f, 0.3f), settings);
	CHECK(sample.r >= 0.5f);
	CHECK(sample.r <= 1.0f);
	CHECK(sample.g >= 0.5f);
	CHECK(sample.b >= 0.5f);
	const glm::fvec3 base(1.0f, 0.8f, 0.6f);
	const glm::fvec3 blended = blendDetail(base, sample, settings);
	CHECK(blended.x == Catch::Approx(blendDetail(base, sample, settings).x));
	MaterialDescription material;
	applyProceduralDetail(material, params, 0.25f, 2.0f);
	CHECK(material.detail.strength == Catch::Approx(0.25f));
	CHECK(material.detail.scale == Catch::Approx(2.0f));
	CHECK(material.detail.quality == DetailQuality::Full);
	DetailSettings disabled;
	disabled.strength = 0.0f;
	CHECK(proceduralDetailSample(params, glm::fvec2(0.1f), disabled) == glm::fvec3(1.0f));
	applyProceduralDetail(material, params, 0.0f, 2.0f);
	CHECK(material.detail.quality == DetailQuality::Off);
}

TEST_CASE("Screen-space reflection traverses a Hi-Z pyramid built from the same depth",
  "[reflection][ssr][hiz]")
{
	using namespace Lotte::Gfx;
	constexpr std::uint32_t size = 8u;
	std::vector<float> depth(size * size, 0.25f);
	std::vector<glm::fvec3> colour(size * size, glm::fvec3(1.0f, 0.0f, 0.0f));
	ReflectionFrame frame;
	frame.viewProjection = glm::mat4(1.0f);
	frame.width = size;
	frame.height = size;
	frame.depth = depth;
	frame.colour = colour;
	ReflectionSettings settings;
	settings.maxSteps = 10u;
	settings.stepLength = 0.1f;
	settings.hitTolerance = 0.01f;
	settings.thickness = 0.05f;
	settings.maxDistance = 2.0f;
	const glm::vec3 entry(0.0f);
	const glm::vec3 direction(0.0f, 0.0f, 1.0f);
	const ReflectionResult bounded = marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f),
		entry, direction, settings);
	REQUIRE(bounded.hit);
	CHECK(bounded.colour == glm::fvec3(1.0f, 0.0f, 0.0f));

	HierarchicalDepthBuffer pyramid(size, size, DepthPolarity::ZeroIsNear);
	REQUIRE(pyramid.build(depth));
	frame.hierarchy = &pyramid;
	// The ray looks straight down the view axis: it does not move on screen, so no tile can be
	// skipped and the traversal falls back to the bounded steps - and finds the same hit.
	const ReflectionResult hiz = marchScreenSpaceReflection(frame, glm::fvec2(0.5f, 0.5f),
		entry, direction, settings);
	REQUIRE(hiz.hit);
	CHECK(hiz.uv == bounded.uv);
	CHECK(hiz.travelled == Catch::Approx(bounded.travelled));
	CHECK(hiz.colour == bounded.colour);
}

TEST_CASE("Query occlusion gate resolves results and occluder depth builds a pyramid",
  "[occlusion][query][occluder]")
{
	using namespace Lotte::Gfx;
	QueryOcclusionGate gate;
	CHECK_FALSE(gate.isReady());
	gate.reset(4u);
	CHECK(gate.resolvedCount() == 0u);
	gate.setQueryResult(1u, true);
	gate.setQueryResult(2u, false);
	CHECK(gate.resolvedCount() == 2u);
	CHECK(gate.isReady());
	CHECK(gate.testQuery(0u) == OcclusionVerdict::Unknown);
	CHECK(gate.testQuery(1u) == OcclusionVerdict::Visible);
	CHECK(gate.testQuery(2u) == OcclusionVerdict::Occluded);
	CHECK(gate.testQuery(9u) == OcclusionVerdict::Unknown);
	Elv::Util::Aabb bounds;
	bounds.minimum = glm::vec3(-1.0f);
	bounds.maximum = glm::vec3(1.0f);
	CHECK(gate.test(bounds) == OcclusionVerdict::Unknown);
	gate.clearResults();
	CHECK(gate.resolvedCount() == 0u);

	std::array<OccluderTriangle, 1> triangles { OccluderTriangle {
		glm::vec3(-1.0f, -1.0f, 0.5f), glm::vec3(1.0f, -1.0f, 0.5f), glm::vec3(0.0f, 1.0f, 0.5f) } };
	const OccluderDepthImage image = buildOccluderDepthImage(triangles, 4u, 4u, glm::mat4(1.0f));
	REQUIRE(image.depth.size() == 16u);
	CHECK(image.hierarchy.isBuilt());
	bool anyCovered = false;
	for (const float depth : image.depth) {
		if (depth == Catch::Approx(0.5f))
			anyCovered = true;
	}
	CHECK(anyCovered);

	const OccluderDepthImage readBack = readbackOccluderDepthImage(4u, 4u,
[](std::span<float> depth) {
			std::fill(depth.begin(), depth.end(), 0.25f);
			return true;
		});
	REQUIRE(readBack.depth.size() == 16u);
	CHECK(readBack.depth[0] == Catch::Approx(0.25f));
	CHECK(readBack.hierarchy.isBuilt());
	const OccluderDepthImage failed = readbackOccluderDepthImage(4u, 4u,
[](std::span<float>) { return false; });
	CHECK(failed.depth.empty());
	CHECK_FALSE(failed.hierarchy.isValid());
}

TEST_CASE("Portal consumer bindings resolve mirror materials to view targets",
  "[portal][consumer][forward]")
{
	using namespace Lotte::Gfx;
	using namespace Lotte::Material;
	MaterialDescription mirror;
	mirror.surfaceFlags = static_cast<SurfaceFlags>(SurfaceFlag::Mirror);
	MaterialDescription plain;
	const std::array<MaterialDescription, 2> materials { mirror, plain };
	const std::array<glm::mat4, 2> models { glm::mat4(1.0f), glm::mat4(1.0f) };
	const std::array<glm::vec2, 2> extents { glm::vec2(1.0f), glm::vec2(1.0f) };
	PortalChildView view;
	view.valid = true;
	view.depth = 0u;
	view.portal = 0u;
	view.viewProjection = glm::mat4(1.0f);
	const std::array<PortalChildView, 1> views { view };
	const std::array<Kld::HandleId, 1> targets { 77u };
	const std::vector<PortalConsumerBinding> bindings =
		bindPortalConsumers(materials, models, extents, views, targets);
	REQUIRE(bindings.size() == 1u);
	CHECK(bindings[0].material == 0u);
	CHECK(bindings[0].portal == 0u);
	CHECK(bindings[0].kind == PortalKind::Mirror);
	CHECK(bindings[0].targetLevel == 0u);
	CHECK(bindings[0].colourTarget == 77u);
	const std::array<Kld::HandleId, 0> noTargets {};
	const std::vector<PortalConsumerBinding> unbound =
		bindPortalConsumers(materials, models, extents, views, noTargets);
	REQUIRE(unbound.size() == 1u);
	CHECK(unbound[0].colourTarget == 0u);
}

TEST_CASE("PortalTargetPolicy::PerView isolates multiple simultaneous depth-0 portals",
  "[portal][consumer][targets]")
{
	using namespace Lotte::Gfx;
	using namespace Lotte::Material;
	MaterialDescription portalA;
	portalA.surfaceFlags = static_cast<SurfaceFlags>(SurfaceFlag::Portal);
	MaterialDescription portalB = portalA;
	const std::array<MaterialDescription, 2> materials { portalA, portalB };
	const std::array<glm::mat4, 2> models { glm::mat4(1.0f), glm::mat4(1.0f) };
	const std::array<glm::vec2, 2> extents { glm::vec2(1.0f), glm::vec2(1.0f) };

	PortalChildView viewA;
	viewA.valid = true;
	viewA.depth = 0u;
	viewA.portal = 0u;
	viewA.windingFlipped = false;
	viewA.viewProjection = glm::mat4(1.0f);

	PortalChildView viewB = viewA;
	viewB.portal = 1u;
	const std::array<PortalChildView, 2> views { viewA, viewB };

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	PortalViewTargets targets = PortalViewTargets::create(factory, 16, 16, 2);
	REQUIRE(targets.isValid());

	const std::vector<PortalConsumerBinding> bindings = bindPortalConsumers(
		materials, models, extents, views, targets, PortalTargetPolicy::PerView);
	REQUIRE(bindings.size() == 2u);
	CHECK(bindings[0].targetSlot == 0u);
	CHECK(bindings[1].targetSlot == 1u);
	CHECK(bindings[0].colourTarget == targets.colorImage(0));
	CHECK(bindings[1].colourTarget == targets.colorImage(1));
	CHECK(bindings[0].colourTarget != bindings[1].colourTarget);

	std::vector<std::uint32_t> slots;
	std::vector<bool> flipped;
	Elv::Util::Aabb box;
	box.minimum = glm::vec3(-0.5f);
	box.maximum = glm::vec3(0.5f);
	const std::array<Elv::Util::Aabb, 1> bounds { box };
	const std::uint32_t recorded = recordPortalChildViews(
		commands, views, targets, bounds,
		[&](Lotte::CommandBuffer&, const PortalChildPass& pass, std::size_t) {
			slots.push_back(pass.targetSlot);
			flipped.push_back(pass.windingFlipped);
		},
		false, PortalTargetPolicy::PerView);
	CHECK(recorded == 2u);
	REQUIRE(slots.size() == 2u);
	CHECK(slots[0] == 0u);
	CHECK(slots[1] == 1u);
	CHECK_FALSE(flipped[0]);
	CHECK_FALSE(flipped[1]);
}


TEST_CASE("Platform adapter helpers clamp work areas, parse power and codec clipboard paths",
  "[sepha][platform][adapter]")
{
	using namespace Sph;
	MonitorInfo monitor;
	monitor.position = Position { 100, 50 };
	monitor.size = Extent { 800, 600 };
	CHECK(applyNetWorkArea(monitor, 120, 60, 500, 400));
	CHECK(monitor.workAreaPosition.x == 120);
	CHECK(monitor.workAreaSize.width == 500);
	CHECK(applyNetWorkArea(monitor, -50, 0, 2000, 2000));
	CHECK(monitor.workAreaPosition.x == 100);
	CHECK(monitor.workAreaSize.width == 800);
	CHECK(monitor.workAreaSize.height == 600);
	CHECK_FALSE(applyNetWorkArea(monitor, 0, 0, 0, 100));

	const auto charging = parseSysfsPowerStatus(
"POWER_SUPPLY_STATUS=Charging\nPOWER_SUPPLY_CAPACITY=42\n");
	REQUIRE(charging.has_value());
	CHECK(charging->source == PowerSource::Ac);
	CHECK(charging->charging);
	CHECK(charging->batteryPercent == Catch::Approx(0.42f));
	const auto low = parseSysfsPowerStatus(
"POWER_SUPPLY_STATUS=Discharging\nPOWER_SUPPLY_CAPACITY=8\n");
	REQUIRE(low.has_value());
	CHECK(low->source == PowerSource::Battery);
	CHECK(low->lowPower);
	CHECK_FALSE(parseSysfsPowerStatus("POWER_SUPPLY_STATUS=Charging\n").has_value());

	const std::array<std::string, 2> paths { std::string("/tmp/a file.png"),
		std::string("/home/user/level.gltf") };
	const std::string uriList = clipboardUriListFromPaths(paths);
	CHECK(uriList.find("file:///tmp/a%20file.png") != std::string::npos);
	const std::vector<std::string> parsedPaths = clipboardPathsFromUriList(uriList);
	CHECK(parsedPaths == std::vector<std::string> { "/tmp/a file.png", "/home/user/level.gltf" });
	ClipboardPayload payload;
	setClipboardPaths(payload, paths);
	CHECK(payload.hasFormat(ClipboardFormatUriList));
	CHECK(payload.hasFormat(ClipboardFormatFileList));
	CHECK(clipboardPaths(payload) == parsedPaths);

	NullWindow window(WindowDescriptor {});
	REQUIRE(window.clipboard() != nullptr);
	REQUIRE(window.clipboard()->write(payload));
	CHECK(window.clipboard()->read().formats().size() >= 2u);
	CHECK_FALSE(window.beginNativeDrag(ClipboardPayload {}, 1u));
	CHECK(window.beginNativeDrag(payload, 1u));
	CHECK(window.nativeDragActive());
	CHECK(window.lastDragAllowed() == 1u);
	CHECK(window.lastDragPayload().text() == payload.text());
}

TEST_CASE("Occluder depth pass records depth-only draws and image readback",
		  "[occlusion][occluder][pass]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	CommandBuffer commands;
	ResourceFactory factory(commands);
	OccluderDepthPass pass = OccluderDepthPass::create(factory);
	REQUIRE(pass.isValid());
	REQUIRE_NOTHROW(embeddedShader("occluder.vert"));
	REQUIRE_NOTHROW(embeddedShader("occluder.frag"));
	RenderTargetDescription description;
	description.width = 8;
	description.height = 8;
	description.depth = true;
	description.colorFormat = Kld::TextureFormat::RGBA8U;
	RenderTarget target = RenderTarget::create(factory, description);
	const std::array<OccluderTriangle, 2> triangles {
		OccluderTriangle { glm::vec3(-1.0f, -1.0f, 0.5f), glm::vec3(1.0f, -1.0f, 0.5f),
			glm::vec3(0.0f, 1.0f, 0.5f) },
		OccluderTriangle { glm::vec3(-1.0f, 0.0f, 0.6f), glm::vec3(0.0f, 0.0f, 0.6f),
			glm::vec3(0.0f, 1.0f, 0.6f) } };
	CHECK(pass.record(target, glm::mat4(1.0f), triangles) == 2u);
	std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindVertexBuffer) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawTriangles) == 1u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 1u);
	pass.recordReadback(commands, target.depthImage().id(), 8, 8, dummyImageReadback, nullptr);
	ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::ReadImage2D) == 1u);
	CHECK(pass.record(target, glm::mat4(1.0f), std::span<const OccluderTriangle>()) == 0u);
}
