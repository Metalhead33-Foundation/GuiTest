/**
 * @file KaldiGuiRendererTests.cpp
 * @brief End-to-end check of `Lotte::Gui::KaldiGuiRenderer`'s clip-space transform.
 *
 * The renderer never touches `Kld::HalCapabilities` itself: it asks the resource
 * factory for its @ref Lotte::Gfx::ClipSpaceConventions and applies them while
 * building the vertex cache. These tests drive a device that reports a chosen axis,
 * record one quad, and read the uploaded vertices back - so they cover the whole
 * chain from "which backend is this" to "which clip-space numbers reach the GPU"
 * without needing one. The helper's own matrix/winding/rectangle behaviour is
 * covered by `ClipSpaceConventionsTests.cpp`; the live frame is smoke-tested by the
 * Sandbox against the Vulkan and OpenGL backends.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteGuiTransform.hpp>
#include <Lotte/Gui/Core/LteKaldiGuiRenderer.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <optional>
#include <span>
#include <vector>

namespace {

/** @brief A device that records submissions and reports a chosen clip-space y axis. */
class AxisRecordingDevice final : public Kld::Device {
public:
	explicit AxisRecordingDevice(Kld::ClipSpaceYAxis axis)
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

/** @brief Copies the dispatcher's write buffer. */
std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

/**
 * @brief Renders one coloured quad and returns the first uploaded vertex.
 *
 * The renderer uploads its CPU vertex cache through `CreateBufferObject`, so the
 * recorded payload is exactly the clip-space geometry that would reach the GPU.
 * @param axis Axis the fake device reports.
 * @param overrideAxis Optional explicit settings override, which must win.
 */
Lotte::Gui::ColouredGuiVertex firstUploadedVertex(
	Kld::ClipSpaceYAxis axis,
	std::optional<Kld::ClipSpaceYAxis> overrideAxis = std::nullopt)
{
	Lotte::CommandBuffer dispatcher;
	AxisRecordingDevice device(axis);
	Lotte::Gfx::ResourceFactory factory(dispatcher, &device);
	Lotte::Gui::KaldiGuiRendererSettings settings{ 640, 480 };
	settings.clipSpaceYAxis = overrideAxis;
	Lotte::Gui::KaldiGuiRenderer renderer(factory, settings);

	Lotte::Gui::ColouredQuad quad;
	quad.topLeft = glm::fvec2(10.0f, 20.0f);
	quad.bottomRight = glm::fvec2(110.0f, 70.0f);
	quad.colour = glm::fvec4(1.0f);
	renderer.beginFrame();
	renderer.render(quad);
	renderer.flush();

	for (const Kld::GfxOp& op : writeOps(dispatcher)) {
		if (op.opcode == Kld::Opcode::CreateBufferObject &&
		    op.opt.opCreateBufferObject.policy == Kld::BUFFER_USAGE_VERTEX &&
		    op.opt.opCreateBufferObject.data != nullptr) {
			return static_cast<const Lotte::Gui::ColouredGuiVertex*>(
				       op.opt.opCreateBufferObject.data)[0];
		}
	}
	return Lotte::Gui::ColouredGuiVertex{};
}

} // namespace

TEST_CASE("The renderer takes its clip-space y axis from the device", "[gui][clip-space]")
{
	// Vulkan: pixel (10, 20) becomes x = 2*10/640 - 1, y = 2*20/480 - 1 (y-down).
	const Lotte::Gui::ColouredGuiVertex vulkanVertex =
		firstUploadedVertex(Kld::ClipSpaceYAxis::Down);
	CHECK(vulkanVertex.position.x == Catch::Approx(2.0f * 10.0f / 640.0f - 1.0f));
	CHECK(vulkanVertex.position.y == Catch::Approx(2.0f * 20.0f / 480.0f - 1.0f));
	// The top-left pixel must be above the bottom-right pixel in clip space too.
	CHECK(vulkanVertex.position.y < 0.0f);

	// OpenGL/Direct3D: the same pixel maps to the mirrored y.
	const Lotte::Gui::ColouredGuiVertex glVertex =
		firstUploadedVertex(Kld::ClipSpaceYAxis::Up);
	CHECK(glVertex.position.x == Catch::Approx(vulkanVertex.position.x));
	CHECK(glVertex.position.y == Catch::Approx(-vulkanVertex.position.y));
	CHECK(glVertex.position.y > 0.0f);
}

TEST_CASE("The settings switch wins over the device axis", "[gui][clip-space]")
{
	// A Vulkan device rendering with an explicit y-up override is the offline
	// recording / test hook: it must produce the mirrored geometry, not the device's.
	const Lotte::Gui::ColouredGuiVertex deviceAxis =
		firstUploadedVertex(Kld::ClipSpaceYAxis::Down);
	const Lotte::Gui::ColouredGuiVertex overridden =
		firstUploadedVertex(Kld::ClipSpaceYAxis::Down, Kld::ClipSpaceYAxis::Up);

	CHECK(overridden.position.y == Catch::Approx(-deviceAxis.position.y));
	CHECK(overridden.position.y > 0.0f);
	CHECK(overridden.position.x == Catch::Approx(deviceAxis.position.x));
}

TEST_CASE("Mesh draw ranges convert index offsets to byte offsets", "[gfx][mesh]")
{
	Lotte::CommandBuffer dispatcher;
	Lotte::Gfx::MeshView mesh;
	mesh.vertexBuffer = 1;
	mesh.indexBuffer = 2;
	mesh.layout = &Lotte::Gui::ColouredGuiVertex::getVertexDescriptor();
	mesh.vertexCount = 16;
	mesh.indexCount = 18;
	mesh.indexType = Kld::IndexType::Uint32;

	Lotte::Gfx::MeshDrawRange range;
	range.indexOffset = 10;
	range.indexCount = 6;
	range.vertexOffset = 2;
	Lotte::Gfx::recordDraw(dispatcher, mesh, range);

	std::vector<Kld::GfxOp> ops = writeOps(dispatcher);
	REQUIRE(ops.size() == 1);
	REQUIRE(ops[0].opcode == Kld::Opcode::DrawIndexedTriangles);
	CHECK(ops[0].opt.opDrawIndexedTriangles.indexOffset == 40); // 10 * 4
	CHECK(ops[0].opt.opDrawIndexedTriangles.indexCount == 6);
	CHECK(ops[0].opt.opDrawIndexedTriangles.vertexOffset == 2);

	mesh.indexType = Kld::IndexType::Uint16;
	Lotte::Gfx::recordDraw(dispatcher, mesh, range);
	ops = writeOps(dispatcher);
	REQUIRE(ops.size() == 2);
	CHECK(ops[1].opt.opDrawIndexedTriangles.indexOffset == 20); // 10 * 2

	Lotte::Gfx::recordDrawInstanced(dispatcher, mesh, range);
	ops = writeOps(dispatcher);
	REQUIRE(ops.size() == 3);
	REQUIRE(ops[2].opcode == Kld::Opcode::DrawIndexedTrianglesInstanced);
	CHECK(ops[2].opt.opDrawIndexedTrianglesInstanced.indexOffset == 20);
	CHECK(ops[2].opt.opDrawIndexedTrianglesInstanced.instanceCount == 1);
}

TEST_CASE("GuiGeometryBatch converts its index ranges to byte offsets", "[gui][batch]")
{
	Lotte::CommandBuffer dispatcher;
	Lotte::Gui::GuiGeometryBatch<Lotte::Gui::ColouredGuiVertex> batch;
	const Lotte::Gui::ColouredGuiVertex vertex;
	batch.appendLine(vertex, vertex);
	batch.appendLine(vertex, vertex);
	batch.recordUpload(dispatcher);
	batch.recordBind(dispatcher);
	batch.recordDrawLines(dispatcher, 1.0f,
						  Lotte::Gui::GuiGeometryBatch<Lotte::Gui::ColouredGuiVertex>::Range{
							  2, 2, 0 });

	bool sawDraw = false;
	for (const Kld::GfxOp& op : writeOps(dispatcher)) {
		if (op.opcode != Kld::Opcode::DrawIndexedLines) {
			continue;
		}
		sawDraw = true;
		CHECK(op.opt.opDrawIndexedLines.indexOffset == 8); // 2 * 4
		CHECK(op.opt.opDrawIndexedLines.indexCount == 2);
	}
	CHECK(sawDraw);
}

TEST_CASE("A pushed clip intersects and reaches the scissor in HAL coordinates", "[gui][clip]")
{
	Lotte::CommandBuffer dispatcher;
	AxisRecordingDevice device(Kld::ClipSpaceYAxis::Down);
	Lotte::Gfx::ResourceFactory factory(dispatcher, &device);
	Lotte::Gui::KaldiGuiRenderer renderer(factory, Lotte::Gui::KaldiGuiRendererSettings{ 640, 480 });

	// A recording renderer in a test does not clip, but this one does - and says so, because a
	// scroll area asks before it promises a viewport.
	CHECK(renderer.supportsClipping());
	CHECK(renderer.clipDepth() == 0);
	CHECK(renderer.clipRect().width == 640.0f);
	CHECK(renderer.clipRect().height == 480.0f);

	renderer.beginFrame();
	renderer.pushClip(Lotte::Gfx::PixelRect { 100.0f, 50.0f, 200.0f, 100.0f });
	CHECK(renderer.clipDepth() == 1);
	CHECK(renderer.clipRect().x == 100.0f);
	CHECK(renderer.clipRect().y == 50.0f);

	// Clips nest by intersection: the second is wider in x but starts lower and narrower in y.
	renderer.pushClip(Lotte::Gfx::PixelRect { 150.0f, 60.0f, 300.0f, 300.0f });
	CHECK(renderer.clipDepth() == 2);
	CHECK(renderer.clipRect().x == 150.0f);
	CHECK(renderer.clipRect().y == 60.0f);
	CHECK(renderer.clipRect().width == 150.0f);  // 150 .. 300
	CHECK(renderer.clipRect().height == 90.0f); // 60 .. 150
	renderer.popClip();
	renderer.popClip();
	renderer.popClip(); // unmatched: a no-op, not an underflow
	CHECK(renderer.clipDepth() == 0);

	// Render one quad inside a clip and read the state that was recorded for it. The HAL measures
	// the scissor from the bottom edge, so y = 480 - (50 + 100) = 330.
	renderer.pushClip(Lotte::Gfx::PixelRect { 100.0f, 50.0f, 200.0f, 100.0f });
	Lotte::Gui::ColouredQuad quad;
	quad.topLeft = glm::fvec2(120.0f, 70.0f);
	quad.bottomRight = glm::fvec2(160.0f, 90.0f);
	quad.colour = glm::fvec4(1.0f);
	renderer.render(quad);
	renderer.popClip();
	renderer.flush();

	bool sawClippedScissor = false;
	for (const Kld::GfxOp& op : writeOps(dispatcher)) {
		if (op.opcode != Kld::Opcode::SetScissor) {
			continue;
		}
		const Kld::OpSetScissor& scissor = op.opt.opSetScissor;
		if (scissor.width != 200u) {
			continue;
		}
		sawClippedScissor = true;
		CHECK(scissor.x == 100);
		CHECK(scissor.y == 330);
		CHECK(scissor.height == 100u);
	}
	CHECK(sawClippedScissor);
}

TEST_CASE("A clip only affects the geometry drawn inside it", "[gui][clip]")
{
	Lotte::CommandBuffer dispatcher;
	AxisRecordingDevice device(Kld::ClipSpaceYAxis::Down);
	Lotte::Gfx::ResourceFactory factory(dispatcher, &device);
	Lotte::Gui::KaldiGuiRenderer renderer(factory, Lotte::Gui::KaldiGuiRendererSettings{ 640, 480 });

	Lotte::Gui::ColouredQuad quad;
	quad.topLeft = glm::fvec2(10.0f, 10.0f);
	quad.bottomRight = glm::fvec2(20.0f, 20.0f);
	quad.colour = glm::fvec4(1.0f);

	renderer.beginFrame();
	renderer.render(quad);   // outside the clip: full viewport scissor
	renderer.pushClip(Lotte::Gfx::PixelRect { 0.0f, 0.0f, 64.0f, 32.0f });
	renderer.render(quad);   // inside the clip
	renderer.popClip();
	renderer.render(quad);   // back to the full viewport
	renderer.flush();

	// The clip pair closes a batch on each side, so three scissors are recorded: the full
	// viewport, the clip, and the full viewport again.
	std::vector<std::pair<std::uint32_t, std::uint32_t>> scissorSizes;
	for (const Kld::GfxOp& op : writeOps(dispatcher)) {
		if (op.opcode == Kld::Opcode::SetScissor) {
			scissorSizes.emplace_back(op.opt.opSetScissor.width, op.opt.opSetScissor.height);
		}
	}
	REQUIRE(scissorSizes.size() == 3);
	CHECK(scissorSizes[0] == std::make_pair(640u, 480u));
	CHECK(scissorSizes[1] == std::make_pair(64u, 32u));
	CHECK(scissorSizes[2] == std::make_pair(640u, 480u));

	// A frame is the reset point: an unpopped clip cannot leak into the next one.
	renderer.beginFrame();
	CHECK(renderer.clipDepth() == 0);
	CHECK(renderer.clipRect().width == 640.0f);
	CHECK_FALSE(renderer.activeClip().has_value());
}

TEST_CASE("activeClip reflects nested intersections and multi-flush keeps upload pointers valid", "[gui][clip]")
{
	Lotte::CommandBuffer dispatcher;
	AxisRecordingDevice device(Kld::ClipSpaceYAxis::Down);
	Lotte::Gfx::ResourceFactory factory(dispatcher, &device);
	Lotte::Gui::KaldiGuiRenderer renderer(factory, Lotte::Gui::KaldiGuiRendererSettings{ 640, 480 });

	renderer.beginFrame();
	CHECK_FALSE(renderer.activeClip().has_value());
	renderer.pushClip(Lotte::Gfx::PixelRect { 10.0f, 20.0f, 100.0f, 80.0f });
	REQUIRE(renderer.activeClip().has_value());
	CHECK(renderer.activeClip()->x == Catch::Approx(10.0f));
	CHECK(renderer.activeClip()->y == Catch::Approx(20.0f));
	renderer.pushClip(Lotte::Gfx::PixelRect { 50.0f, 40.0f, 200.0f, 30.0f });
	REQUIRE(renderer.activeClip().has_value());
	CHECK(renderer.activeClip()->x == Catch::Approx(50.0f));
	CHECK(renderer.activeClip()->y == Catch::Approx(40.0f));
	CHECK(renderer.activeClip()->width == Catch::Approx(60.0f));
	CHECK(renderer.activeClip()->height == Catch::Approx(30.0f));
	renderer.popClip();
	renderer.popClip();
	CHECK_FALSE(renderer.activeClip().has_value());

	// Flush multiple batches in one frame forcing vertex vector growth between flushes.
	Lotte::Gui::ColouredQuad first;
	first.topLeft = glm::fvec2(0.0f, 0.0f);
	first.bottomRight = glm::fvec2(10.0f, 10.0f);
	first.colour = glm::fvec4(1.0f, 0.0f, 0.0f, 1.0f);
	renderer.render(first);
	renderer.flush();

	for (int i = 0; i < 64; ++i) {
		Lotte::Gui::ColouredQuad extra;
		extra.topLeft = glm::fvec2(float(i), 20.0f);
		extra.bottomRight = glm::fvec2(float(i) + 10.0f, 30.0f);
		extra.colour = glm::fvec4(0.0f, 1.0f, 0.0f, 1.0f);
		renderer.render(extra);
	}
	renderer.flush();

	std::size_t drawCount = 0;
	for (const Kld::GfxOp& op : writeOps(dispatcher)) {
		if (op.opcode == Kld::Opcode::DrawIndexedTriangles) {
			++drawCount;
		}
		if (op.opcode == Kld::Opcode::CreateBufferObject &&
			op.opt.opCreateBufferObject.policy == Kld::BUFFER_USAGE_VERTEX &&
			op.opt.opCreateBufferObject.data != nullptr) {
			const auto* verts = static_cast<const Lotte::Gui::ColouredGuiVertex*>(
				op.opt.opCreateBufferObject.data);
			CHECK(verts[0].colour.r == Catch::Approx(1.0f));
			CHECK(verts[0].colour.g == Catch::Approx(0.0f));
		}
	}
	CHECK(drawCount >= 2u);
}

TEST_CASE("KaldiGuiRenderer applies blend modes, transforms, opacity, tint and Tier 1 primitives", "[gui][tier1]")
{
	Lotte::CommandBuffer dispatcher;
	AxisRecordingDevice device(Kld::ClipSpaceYAxis::Down);
	Lotte::Gfx::ResourceFactory factory(dispatcher, &device);
	Lotte::Gui::KaldiGuiRenderer renderer(factory, Lotte::Gui::KaldiGuiRendererSettings{ 640, 480 });
	const std::uint32_t customId = renderer.registerCustomEffect("gui.effect.frag");
	REQUIRE(customId == 1u);

	renderer.beginFrame();
	renderer.pushBlendMode(Lotte::Gui::GuiBlendMode::Additive);
	CHECK(renderer.blendMode() == Lotte::Gui::GuiBlendMode::Additive);
	Lotte::Gui::ColouredQuad additiveQuad;
	additiveQuad.topLeft = glm::fvec2(0.0f, 0.0f);
	additiveQuad.bottomRight = glm::fvec2(10.0f, 10.0f);
	additiveQuad.colour = glm::fvec4(1.0f, 0.5f, 0.25f, 0.8f);
	renderer.render(additiveQuad);
	renderer.popBlendMode();

	renderer.pushBlendMode(Lotte::Gui::GuiBlendMode::Multiply);
	renderer.pushOpacity(0.5f);
	renderer.pushTint(glm::fvec4(0.5f, 1.0f, 1.0f, 1.0f));
	Lotte::Gui::GuiTransform2D xf;
	xf.translation = glm::fvec2(20.0f, 30.0f);
	xf.scale = glm::fvec2(2.0f, 1.0f);
	renderer.pushTransform(xf.matrix(glm::fvec2(0.0f)));
	renderer.render(additiveQuad);
	renderer.popTransform();
	renderer.popTint();
	renderer.popOpacity();
	renderer.popBlendMode();

	renderer.pushBlendMode(Lotte::Gui::GuiBlendMode::Premultiplied);
	Lotte::Gui::ColouredTexturedTriangle tri;
	tri.position[0] = glm::fvec2(0.0f, 0.0f);
	tri.position[1] = glm::fvec2(10.0f, 0.0f);
	tri.position[2] = glm::fvec2(5.0f, 10.0f);
	tri.binding.texture = 7u;
	renderer.render(tri);

	Lotte::Gui::ColouredTexturedPolygon poly;
	poly.positions = { { 0.0f, 0.0f }, { 10.0f, 0.0f }, { 12.0f, 8.0f }, { 2.0f, 10.0f } };
	poly.uvs = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
	poly.binding.texture = 7u;
	renderer.render(poly);
	renderer.popBlendMode();

	Lotte::Gui::SdfRect rect;
	rect.topLeft = glm::fvec2(10.0f, 10.0f);
	rect.bottomRight = glm::fvec2(110.0f, 60.0f);
	rect.cornerRadii = glm::fvec4(8.0f, 8.0f, 2.0f, 2.0f);
	rect.chamfered = true;
	rect.borderWidth = 2.0f;
	rect.borderColour = glm::fvec4(0.2f, 0.9f, 1.0f, 1.0f);
	renderer.render(rect);

	Lotte::Gui::SdfArc arc;
	arc.centre = glm::fvec2(80.0f, 80.0f);
	arc.innerRadius = 10.0f;
	arc.outerRadius = 24.0f;
	arc.startAngleRadians = 0.0f;
	arc.sweepAngleRadians = 3.14159f;
	renderer.render(arc);

	Lotte::Gui::MaskedTexturedQuad masked;
	masked.topLeft = glm::fvec2(0.0f, 0.0f);
	masked.bottomRight = glm::fvec2(64.0f, 64.0f);
	masked.contentBinding.texture = 9u;
	masked.mode = Lotte::Gui::GuiMaskMode::Circle;
	renderer.render(masked);

	for (auto kind : { Lotte::Gui::GuiEffectKind::BackdropBlur,
					   Lotte::Gui::GuiEffectKind::Scanlines,
					   Lotte::Gui::GuiEffectKind::Hologram,
					   Lotte::Gui::GuiEffectKind::NightVision,
					   Lotte::Gui::GuiEffectKind::Sheen }) {
		Lotte::Gui::GuiEffectQuad fx;
		fx.topLeft = glm::fvec2(0.0f, 0.0f);
		fx.bottomRight = glm::fvec2(32.0f, 32.0f);
		fx.kind = kind;
		renderer.render(fx);
	}

	Lotte::Gui::CustomEffectQuad custom;
	custom.effectId = customId;
	custom.topLeft = glm::fvec2(0.0f, 0.0f);
	custom.bottomRight = glm::fvec2(32.0f, 32.0f);
	renderer.render(custom);
	renderer.flush();

	bool sawAdditive = false;
	bool sawMultiply = false;
	bool sawPremul = false;
	std::size_t drawCount = 0;
	for (const Kld::GfxOp& op : writeOps(dispatcher)) {
		if (op.opcode == Kld::Opcode::SetBlendState) {
			const auto& b = op.opt.opSetBlendState;
			if (b.srcColor == Kld::BlendFactor::SrcAlpha && b.dstColor == Kld::BlendFactor::One) {
				sawAdditive = true;
			}
			if (b.srcColor == Kld::BlendFactor::DstColor && b.dstColor == Kld::BlendFactor::OneMinusSrcAlpha) {
				sawMultiply = true;
			}
			if (b.srcColor == Kld::BlendFactor::One && b.dstColor == Kld::BlendFactor::OneMinusSrcAlpha) {
				sawPremul = true;
			}
		} else if (op.opcode == Kld::Opcode::DrawIndexedTriangles) {
			++drawCount;
		}
	}
	CHECK(sawAdditive);
	CHECK(sawMultiply);
	CHECK(sawPremul);
	CHECK(drawCount >= 6u);
}
