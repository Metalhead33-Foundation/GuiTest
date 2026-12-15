/**
 * @file IconGpuTests.cpp
 * @brief SDF rasteriser and bounded icon-painter compute seams: CPU reference twins, packing,
 *        paint core and op-stream dispatch.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/Procedural/LteIconGpu.hpp>
#include <algorithm>
#include <vector>

namespace {

using namespace Lotte::Procedural;

IconSdfView makeGreyView(std::vector<Euph::Media::Image::PixelGreyscale_U8>& pixels)
{
	pixels.assign(16, Euph::Media::Image::PixelGreyscale_U8 { 0 });
	for (std::uint32_t y = 0; y < 4; ++y) {
		for (std::uint32_t x = 0; x < 4; ++x) {
			const bool inside = x >= 1 && x <= 2 && y >= 1 && y <= 2;
			pixels[std::size_t(y) * 4 + x].pixel = inside ? 230u : 30u;
		}
	}
	IconSdfView view;
	view.format = IconSdfFormat::Grey8;
	view.width = 4;
	view.height = 4;
	view.metrics.distanceRangeX = 4.0f;
	view.metrics.distanceRangeY = 4.0f;
	view.grey = pixels.data();
	return view;
}

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

} // namespace

TEST_CASE("The icon SDF rasteriser CPU reference samples the payload like the icon view",
		  "[procedural][icon][gpu]")
{
	std::vector<Euph::Media::Image::PixelGreyscale_U8> pixels;
	const IconSdfView view = makeGreyView(pixels);
	IconLayerSpec layer;
	layer.field = view;
	glm::fmat3 placement(1.0f);
	placement[0][0] = 4.0f;
	placement[1][1] = 4.0f;
	const IconGpuRasterParams params = makeIconRasterParams(layer, placement, 0.0f, 4, 4);
	const std::vector<glm::fvec2> field = rasteriseIconField(view, params);
	REQUIRE(field.size() == 16u);
	for (std::uint32_t y = 0; y < 4; ++y) {
		for (std::uint32_t x = 0; x < 4; ++x) {
			const float u = (float(x) + 0.5f) * 0.25f;
			const float v = (float(y) + 0.5f) * 0.25f;
			const IconSdfSample sample = view.sample(glm::fvec2(u * 4.0f, v * 4.0f));
			const float expected = (sample.sharp - 0.5f) * 4.0f;
			CHECK(field[std::size_t(y) * 4 + x].x == Catch::Approx(expected).margin(1e-4f));
			CHECK(field[std::size_t(y) * 4 + x].y == Catch::Approx(expected).margin(1e-4f));
		}
	}
	CHECK(packIconSdfPayload(view).size() == 16u);
	CHECK(packIconSdfPayload(IconSdfView {}).empty());
}

TEST_CASE("The bounded icon painter fills and outlines from a field", "[procedural][icon][gpu]")
{
	const std::uint32_t width = 4;
	const std::uint32_t height = 4;
	std::vector<glm::fvec2> inside(16, glm::fvec2(4.0f, 4.0f));
	IconLayerStyle style;
	style.fill = IconFillMode::Solid;
	style.blend = IconBlendMode::Normal;
	style.hi = glm::fvec3(1.0f, 0.0f, 0.0f);
	style.lo = glm::fvec3(0.0f, 0.0f, 1.0f);
	style.opacity = 1.0f;
	style.outlineWidth = 0.0f;
	style.bevelStrength = 0.0f;
	style.specular = 0.0f;
	style.gloss = 0.0f;
	style.metalness = 0.0f;
	style.rimWidth = 0.0f;
	const IconGpuPaintParams params = makeIconPaintParams(style, glm::uvec4(0u, 0u, width, height),
		4.0f, glm::fvec4(0.0f, 0.0f, 1.0f, 0.0f), 0.3f, glm::uvec2(width, height));
	const glm::fvec4 filled = paintIconPixel(inside, width, height, params, 2, 2);
	CHECK(filled.x == Catch::Approx(1.0f));
	CHECK(filled.y == Catch::Approx(0.0f));
	CHECK(filled.w == Catch::Approx(1.0f));

	std::vector<glm::fvec2> outside(16, glm::fvec2(-4.0f, -4.0f));
	CHECK(paintIconPixel(outside, width, height, params, 2, 2).w == Catch::Approx(0.0f));

	style.fill = IconFillMode::VerticalGradient;
	style.lo = glm::fvec3(0.0f, 0.0f, 1.0f);
	const IconGpuPaintParams gradient = makeIconPaintParams(style,
		glm::uvec4(0u, 0u, width, height), 4.0f, glm::fvec4(0.0f, 0.0f, 1.0f, 0.0f), 0.3f,
		glm::uvec2(width, height));
	const glm::fvec4 bottom = paintIconPixel(inside, width, height, gradient, 1, 3);
	const glm::fvec4 top = paintIconPixel(inside, width, height, gradient, 1, 0);
	CHECK(bottom.b > top.b);
}

TEST_CASE("The icon compute pass records raster and paint dispatches",
		  "[procedural][icon][gpu]")
{
	std::vector<Euph::Media::Image::PixelGreyscale_U8> pixels;
	const IconSdfView view = makeGreyView(pixels);
	IconLayerSpec layer;
	layer.field = view;
	glm::fmat3 placement(1.0f);
	placement[0][0] = 4.0f;
	placement[1][1] = 4.0f;
	const IconGpuRasterParams raster = makeIconRasterParams(layer, placement, 0.0f, 8, 8);
	IconLayerStyle style;
	const IconGpuPaintParams paint = makeIconPaintParams(style, glm::uvec4(0u, 0u, 8u, 8u),
		4.0f, glm::fvec4(0.0f, 0.0f, 1.0f, 0.0f), 0.3f, glm::uvec2(8, 8));

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(IconComputePass::create(factory, 0, 8, 64));
	IconComputePass pass = IconComputePass::create(factory, 8, 8, 64);
	REQUIRE(pass.isValid());
	pass.recordRasterise(commands, view, raster);
	pass.recordPaint(commands, paint);
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 6u);
	CHECK(pass.fieldBytes() == 8u * 8u * 8u);
	CHECK(pass.paintBytes() == 8u * 8u * 16u);
	CHECK(Lotte::Gfx::embeddedShader("icon_sdf_raster.comp").stage == Kld::ShaderStage::Compute);
	CHECK(Lotte::Gfx::embeddedShader("icon_paint.comp").stage == Kld::ShaderStage::Compute);
	IconComputePass small = IconComputePass::create(factory, 8, 8, 4);
	CHECK_THROWS(small.recordRasterise(commands, view, raster));
}
