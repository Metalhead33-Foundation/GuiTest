/**
 * @file BlurTests.cpp
 * @brief The separable box/Gaussian references and the reusable blur pass.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteBlur.hpp>
#include <Lotte/GFX/LteDualKawase.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <array>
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

std::vector<glm::fvec3> constantImage(std::uint32_t width, std::uint32_t height, float value)
{
	return std::vector<glm::fvec3>(std::size_t(width) * height, glm::fvec3(value));
}

float integral(const std::vector<glm::fvec3>& image)
{
	float sum = 0.0f;
	for (const glm::fvec3& texel : image)
		sum += texel.r;
	return sum;
}

std::size_t opCount(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
			[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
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
		return op.opcode == Kld::Opcode::DispatchCompute;
	}) == 2);
	CHECK(opCount(ops, Kld::Opcode::BindComputePipeline) == 2);
	CHECK(opCount(ops, Kld::Opcode::BindStorageImage) == 2);
	CHECK(opCount(ops, Kld::Opcode::ImageBarrier) == 2);
}

TEST_CASE("Dual-Kawase level extents and settings clamp", "[blur][kawase]")
{
	CHECK(dualKawaseLevelExtent(0, 1) == 0);
	CHECK(dualKawaseLevelExtent(16, 0) == 16);
	CHECK(dualKawaseLevelExtent(16, 1) == 8);
	CHECK(dualKawaseLevelExtent(16, 4) == 1);
	CHECK(dualKawaseLevelExtent(17, 1) == 9);
	CHECK(dualKawaseLevelExtent(1, 3) == 1);

	DualKawaseSettings settings;
	settings.levels = 0;
	CHECK(dualKawaseLevelCount(settings) == 1);
	settings.levels = 99;
	CHECK(dualKawaseLevelCount(settings) == DualKawaseSettings::MaximumLevels);
	CHECK(dualKawaseSampleDistance(settings) == Catch::Approx(1.0f));

	settings.sampleDistance = 0.0f;
	CHECK(dualKawaseSampleDistance(settings) == Catch::Approx(1e-3f));
	settings.sampleDistance = -2.0f;
	CHECK(dualKawaseSampleDistance(settings) == Catch::Approx(1e-3f));
	settings.sampleDistance = 0.5f;
	CHECK(dualKawaseSampleDistance(settings) == Catch::Approx(0.5f));
}

TEST_CASE("Dual-Kawase preserves constants, down weights and orientation", "[blur][kawase]")
{
	// A constant survives every chain length: both kernels' weights sum to one.
	const std::vector<glm::fvec3> constant = constantImage(8, 8, 0.37f);
	for (std::uint32_t levels = 1; levels <= 4; ++levels) {
		DualKawaseSettings settings;
		settings.levels = levels;
		const std::vector<glm::fvec3> blurred = dualKawaseBlur(constant, 8, 8, settings);
		REQUIRE(blurred.size() == 64);
		for (const glm::fvec3& texel : blurred)
			CHECK(texel.r == Catch::Approx(0.37f).margin(1e-5f));
	}

	// Down halves the extent and keeps a constant constant.
	const std::vector<glm::fvec3> down = dualKawaseDown(constant, 8, 8);
	REQUIRE(down.size() == 16);
	for (const glm::fvec3& texel : down)
		CHECK(texel.r == Catch::Approx(0.37f).margin(1e-5f));

	// Up doubles the extent back and keeps a constant constant.
	const std::vector<glm::fvec3> small = constantImage(2, 2, 0.5f);
	const std::vector<glm::fvec3> up = dualKawaseUp(small, 2, 2, 4, 4);
	REQUIRE(up.size() == 16);
	for (const glm::fvec3& texel : up)
		CHECK(texel.r == Catch::Approx(0.5f).margin(1e-5f));

	// The down kernel's arithmetic, checked against the closed form for an impulse at (1,1)
	// of a 4x4 source: centre 4 * bilinear(0.5, 0.5) and the four diagonal half-texel taps,
	// divided by 8, with clamped edges. The result sums to 1/4 of the source energy (the area
	// ratio), which is why a constant stays exact.
	std::vector<glm::fvec3> impulse = constantImage(4, 4, 0.0f);
	impulse[1 * 4 + 1] = glm::fvec3(1.0f);
	const std::vector<glm::fvec3> downImpulse = dualKawaseDown(impulse, 4, 4);
	REQUIRE(downImpulse.size() == 4);
	CHECK(downImpulse[0].r == Catch::Approx(0.15625f).margin(1e-5f));
	CHECK(downImpulse[1].r == Catch::Approx(0.03125f).margin(1e-5f));
	CHECK(downImpulse[2].r == Catch::Approx(0.03125f).margin(1e-5f));
	CHECK(downImpulse[3].r == Catch::Approx(0.03125f).margin(1e-5f));
	CHECK(integral(downImpulse) == Catch::Approx(0.25f).margin(1e-5f));

	// Orientation: the chain filters in texel coordinates and must not mirror the image. An
	// impulse near the top-left stays there, not at its horizontal or vertical mirror.
	std::vector<glm::fvec3> marked = constantImage(16, 16, 0.0f);
	marked[3 * 16 + 2] = glm::fvec3(1.0f);
	DualKawaseSettings twoLevels;
	twoLevels.levels = 2;
	const std::vector<glm::fvec3> filtered = dualKawaseBlur(marked, 16, 16, twoLevels);
	REQUIRE(filtered.size() == 256);
	CHECK(filtered[3 * 16 + 2].r > 0.0f);
	CHECK(filtered[3 * 16 + 2].r > filtered[3 * 16 + 13].r);
	CHECK(filtered[3 * 16 + 2].r > filtered[12 * 16 + 2].r);
}

TEST_CASE("A dual-Kawase pass records compute dispatches over storage targets", "[blur][kawase]")
{
	DualKawasePass pass;
	CHECK_FALSE(pass.isValid());
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(DualKawasePass::create(factory, 0, 16));
	CHECK_THROWS(DualKawasePass::create(factory, 16, 0));
	CHECK_THROWS(pass.record(1));

	DualKawaseSettings settings;
	settings.levels = 3;
	DualKawasePass created = DualKawasePass::create(factory, 64, 32, settings);
	REQUIRE(created.isValid());
	CHECK(created.levelCount() == 3);
	CHECK(created.levelWidth(0) == 64);
	CHECK(created.levelHeight(0) == 32);
	CHECK(created.levelWidth(1) == 32);
	CHECK(created.levelHeight(1) == 16);
	CHECK(created.levelWidth(2) == 16);
	CHECK(created.levelHeight(2) == 8);
	CHECK(created.levelWidth(3) == 8);
	CHECK(created.levelHeight(3) == 4);
	CHECK(created.levelWidth(4) == 0);
	CHECK(created.levelHeight(4) == 0);
	CHECK(created.resultImage() != 0);
	CHECK(created.resultTarget().width() == 64);

	created.record(12345);
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	CHECK(opCount(ops, Kld::Opcode::DispatchCompute) == 6);
	CHECK(opCount(ops, Kld::Opcode::BindComputePipeline) == 6);
	CHECK(opCount(ops, Kld::Opcode::BindTexture) == 6);
	CHECK(opCount(ops, Kld::Opcode::BindSampler) == 6);
	CHECK(opCount(ops, Kld::Opcode::BindStorageImage) == 6);
	CHECK(opCount(ops, Kld::Opcode::BindStorageBuffer) == 6);
	CHECK(opCount(ops, Kld::Opcode::ImageBarrier) == 6);

	// The down chain halves the extent per pass, then the up chain doubles it back.
	const std::array<std::array<std::uint32_t, 3>, 6> expectedGroups { {
		{ 4, 2, 1 }, { 2, 1, 1 }, { 1, 1, 1 }, { 2, 1, 1 }, { 4, 2, 1 }, { 8, 4, 1 },
	} };
	std::size_t dispatchIndex = 0;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode != Kld::Opcode::DispatchCompute)
			continue;
		REQUIRE(dispatchIndex < expectedGroups.size());
		CHECK(op.opt.opDispatchCompute.groupCountX == expectedGroups[dispatchIndex][0]);
		CHECK(op.opt.opDispatchCompute.groupCountY == expectedGroups[dispatchIndex][1]);
		CHECK(op.opt.opDispatchCompute.groupCountZ == expectedGroups[dispatchIndex][2]);
		++dispatchIndex;
	}
	CHECK(dispatchIndex == expectedGroups.size());

	// Every dispatch binds slot 0 of each kind and follows it with a compute-to-read barrier.
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindStorageImage) {
			CHECK(op.opt.opBindStorageImage.slot == 0u);
			CHECK(op.opt.opBindStorageImage.access == Kld::StorageAccess::WriteOnly);
		}
		if (op.opcode == Kld::Opcode::BindStorageBuffer)
			CHECK(op.opt.opBindStorageBuffer.slot == 0u);
		if (op.opcode == Kld::Opcode::ImageBarrier) {
			CHECK(op.opt.opImageBarrier.sourceStages == Kld::PIPELINE_STAGE_COMPUTE_SHADER);
			CHECK((op.opt.opImageBarrier.destinationStages
				& Kld::PIPELINE_STAGE_FRAGMENT_SHADER) != 0u);
			CHECK(op.opt.opImageBarrier.sourceAccess == Kld::ACCESS_SHADER_WRITE);
			CHECK(op.opt.opImageBarrier.destinationAccess == Kld::ACCESS_SHADER_READ);
		}
	}
}
