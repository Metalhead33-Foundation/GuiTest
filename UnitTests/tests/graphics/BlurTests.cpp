/**
 * @file BlurTests.cpp
 * @brief The separable box/Gaussian references and the reusable blur pass.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteBlur.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {

using namespace Lotte::Gfx;

std::vector<glm::fvec3> impulseImage(std::uint32_t width, std::uint32_t height)
{
	std::vector<glm::fvec3> image(std::size_t(width) * height, glm::fvec3(0.0f));
	image[std::size_t(height / 2) * width + width / 2] = glm::fvec3(1.0f);
	return image;
}

float integral(const std::vector<glm::fvec3>& image)
{
	float sum = 0.0f;
	for (const glm::fvec3& texel : image)
		sum += texel.r;
	return sum;
}

} // namespace

TEST_CASE("Box and Gaussian blurs preserve an impulse integral", "[blur][gfx]")
{
	const std::uint32_t width = 9;
	const std::uint32_t height = 9;
	const std::vector<glm::fvec3> source = impulseImage(width, height);

	BlurSettings box;
	box.kind = BlurKind::Box;
	box.radius = 2.0f;
	const std::vector<glm::fvec3> boxed = blurImage(source, width, height, box);
	CHECK(integral(boxed) == Catch::Approx(1.0f).margin(1e-5f));
	CHECK(boxed[std::size_t(height / 2) * width + width / 2].r
		== Catch::Approx(1.0f / 25.0f).margin(1e-5f));

	BlurSettings gaussian;
	gaussian.kind = BlurKind::Gaussian;
	gaussian.radius = 3.0f;
	gaussian.sigma = 1.5f;
	const std::vector<glm::fvec3> blurred = blurImage(source, width, height, gaussian);
	CHECK(integral(blurred) == Catch::Approx(1.0f).margin(1e-4f));
	// A Gaussian is symmetric around the impulse and puts less weight at the far edge than the box.
	CHECK(blurred[std::size_t(height / 2) * width + width / 2].r
		> blurred[std::size_t(height / 2) * width + width / 2 + 1].r);
	CHECK(blurred[std::size_t(height / 2) * width + width / 2].r
		> blurred[std::size_t(height / 2) * width + width / 2 + 3].r);
	// Clamped edges keep a constant field constant even when the kernel reaches the border.
	const std::vector<glm::fvec3> constant(9, glm::fvec3(0.37f));
	const std::vector<glm::fvec3> edge = blurImage(constant, 3, 3, box);
	for (const glm::fvec3& texel : edge)
		CHECK(texel.r == Catch::Approx(0.37f).margin(1e-6f));
}

TEST_CASE("A blur pass is invalid until created and refuses empty extents", "[blur][gfx]")
{
	BlurPass pass;
	CHECK_FALSE(pass.isValid());
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(BlurPass::create(factory, 0, 16));
	CHECK_THROWS(BlurPass::create(factory, 16, 0));

	BlurPass created = BlurPass::create(factory, 16, 16);
	CHECK(created.isValid());
	CHECK(created.resultImage() != 0);
	created.record(12345);
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::DrawTriangles;
	}) == 2);
}
