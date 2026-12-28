/**
 * @file PostChainTests.cpp
 * @brief The HDR chain: bloom energy, the bright pass, the tonemap at fixed inputs, the AA resolve
 *        and the recorded four-pass plan (`docs/graphics/RENDERING_ROADMAP.md` §7.5).
 *
 * The suite has no device, so the look is asserted through the CPU references - the same arithmetic
 * the shaders transcribe - and the GPU half through the recorded `GfxOp` batch, exactly the way
 * `[grading]` and `[forwardpass]` do it.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <algorithm>
#include <vector>

namespace {

using namespace Lotte::Gfx;

constexpr std::uint32_t kSize = 64;

/// @brief A black image; every test starts from one and puts light into it.
std::vector<glm::fvec3> blackImage()
{
	return std::vector<glm::fvec3>(std::size_t(kSize) * kSize, glm::fvec3(0.0f));
}

/// @brief A square of @p value centred in a black image, @p radius texels either side of centre.
std::vector<glm::fvec3> brightSquare(float value, std::uint32_t radius)
{
	std::vector<glm::fvec3> image = blackImage();
	const std::uint32_t centre = kSize / 2;
	for (std::uint32_t y = centre - radius; y < centre + radius; ++y) {
		for (std::uint32_t x = centre - radius; x < centre + radius; ++x) {
			image[std::size_t(y) * kSize + x] = glm::fvec3(value);
		}
	}
	return image;
}

/// @brief The largest channel anywhere in an image.
float peak(const std::vector<glm::fvec3>& image)
{
	float maximum = 0.0f;
	for (const glm::fvec3& texel : image) {
		maximum = std::max(maximum, std::max(texel.r, std::max(texel.g, texel.b)));
	}
	return maximum;
}

/// @brief How many texels carry at least @p threshold of red - the bloom's footprint.
std::size_t coverage(const std::vector<glm::fvec3>& image, float threshold)
{
	return static_cast<std::size_t>(
		std::count_if(image.begin(), image.end(),
					  [threshold](const glm::fvec3& texel) { return texel.r >= threshold; }));
}

/// @brief Copies the dispatcher's pending command buffer.
std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

/// @brief Number of ops with @p opcode.
std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(
		std::count_if(ops.begin(), ops.end(), [opcode](const Kld::GfxOp& op) {
			return op.opcode == opcode;
		}));
}

} // namespace

TEST_CASE("The bright pass cuts what is under the threshold", "[bloom][postchain]")
{
	BloomSettings settings;
	settings.threshold = 1.0f;
	settings.softKnee = 0.5f;

	// Below the threshold the contribution is exactly zero, not "small": a bright pass that leaks a
	// midtone fogs the whole picture.
	CHECK(bloomPrefilter(glm::fvec3(0.0f), settings).r == Catch::Approx(0.0f));
	CHECK(bloomPrefilter(glm::fvec3(0.5f), settings).r == Catch::Approx(0.0f));
	CHECK(bloomPrefilter(glm::fvec3(1.0f), settings).r == Catch::Approx(0.0f));
	// Above it the curve is monotonic in brightness and never returns more than it was given.
	const glm::fvec3 two = bloomPrefilter(glm::fvec3(2.0f), settings);
	const glm::fvec3 ten = bloomPrefilter(glm::fvec3(10.0f), settings);
	CHECK(two.r > 0.0f);
	CHECK(ten.r > two.r);
	CHECK(ten.r <= 10.0f);
	// Negative radiance is clamped away rather than folded into the threshold test.
	CHECK(bloomPrefilter(glm::fvec3(-5.0f), settings).r == Catch::Approx(0.0f));

	// A hard cut (`softKnee == 0`) keeps only what is above the threshold, unchanged.
	BloomSettings hard;
	hard.threshold = 1.0f;
	hard.softKnee = 0.0f;
	CHECK(bloomPrefilter(glm::fvec3(3.0f), hard).r == Catch::Approx(2.0f));
}

TEST_CASE("The bright pass threshold is in exposed units", "[bloom][postchain][exposure]")
{
	BloomSettings settings;
	settings.threshold = 1.0f;
	settings.softKnee = 0.5f;

	// At exposure 1 the pass is the historical prefilter exactly.
	CHECK(bloomPrefilter(glm::fvec3(2.0f), settings, 1.0f).r
		== Catch::Approx(bloomPrefilter(glm::fvec3(2.0f), settings).r));

	// Half the exposure halves the exposed brightness: a 2-nit radiance lands exactly on the
	// threshold and contributes nothing - stopping down does stop a glow.
	CHECK(bloomPrefilter(glm::fvec3(2.0f), settings, 0.5f).r == Catch::Approx(0.0f));
	// Twice the radiance at half the exposure is the same exposed value, so the contribution
	// ratio is identical and the un-exposed result doubles with the scene radiance.
	const glm::fvec3 atOne = bloomPrefilter(glm::fvec3(2.0f), settings, 1.0f);
	const glm::fvec3 atHalf = bloomPrefilter(glm::fvec3(4.0f), settings, 0.5f);
	CHECK(atOne.r > 0.0f);
	CHECK(atHalf.r == Catch::Approx(2.0f * atOne.r).margin(1e-5f));
	// Zero exposure exposes nothing: no radiance clears the threshold.
	CHECK(bloomPrefilter(glm::fvec3(100.0f), settings, 0.0f).r == Catch::Approx(0.0f));
	// The physical variant follows the same exposure rule.
	BloomSettings physical = settings;
	physical.physical = true;
	CHECK(bloomPrefilter(glm::fvec3(2.0f), physical, 0.5f).r == Catch::Approx(0.0f));
	CHECK(bloomPrefilter(glm::fvec3(4.0f), physical, 0.5f).r > 0.0f);
	// The pyramid's bright pass is the same rule: no energy when the exposed value is under it.
	BloomPyramid dark = BloomPyramid::build(brightSquare(1.5f, 8), kSize, kSize, settings, 0.5f);
	CHECK(dark.energy() == Catch::Approx(0.0f).margin(1e-6f));
	BloomPyramid lit = BloomPyramid::build(brightSquare(1.5f, 8), kSize, kSize, settings, 1.0f);
	CHECK(lit.energy() > 0.0f);
}

TEST_CASE("The bloom bright pass binds the exposure state at slot 1", "[bloom][postchain][exposure]")
{
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	BloomPass pass = BloomPass::create(factory, 32, 16, BloomSettings {});
	REQUIRE(pass.isValid());
	RenderTargetDescription description;
	description.width = 32;
	description.height = 16;
	const RenderTarget scene = RenderTarget::create(factory, description);
	REQUIRE(scene.isValid());
	const std::array<float, 4> state { 0.18f, 2.0f, 0.0f, 1.0f };
	const Kld::HandleId exposureState =
		factory.createTexture2D(Kld::TextureFormat::RGBA32F, 1, 1, state.data());
	REQUIRE(exposureState != 0);

	std::vector<Kld::GfxOp> ops;
	const auto refresh = [&ops, &commands] {
		commands.getCommandBuffer().onWriteBuffer(
			[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	};
	refresh();
	const std::size_t before = ops.size();
	const Kld::HandleId composite = pass.record(scene.colorImage().id(), 1.5f, exposureState);
	refresh();
	REQUIRE(composite != 0);
	CHECK(pass.bloomTexture() == composite);
	bool boundState = false;
	for (std::size_t index = before; index < ops.size(); ++index) {
		const Kld::GfxOp& op = ops[index];
		if (op.opcode == Kld::Opcode::BindTexture && op.opt.opBindTexture.slot == 1u
			&& op.opt.opBindTexture.texture == exposureState)
			boundState = true;
	}
	CHECK(boundState);
	// Without a state image the pass binds its own neutral fallback at the same slot.
	const std::size_t second = ops.size();
	pass.record(scene.colorImage().id(), 1.0f, 0);
	refresh();
	bool boundFallback = false;
	for (std::size_t index = second; index < ops.size(); ++index) {
		const Kld::GfxOp& op = ops[index];
		if (op.opcode == Kld::Opcode::BindTexture && op.opt.opBindTexture.slot == 1u
			&& op.opt.opBindTexture.texture != 0
			&& op.opt.opBindTexture.texture != exposureState)
			boundFallback = true;
	}
	CHECK(boundFallback);
}

TEST_CASE("Bloom energy does not grow with the level count, it only spreads", "[bloom][postchain]")
{
	const std::vector<glm::fvec3> image = brightSquare(10.0f, 4u);
	BloomSettings settings;
	settings.threshold = 1.0f;
	settings.softKnee = 0.5f;

	std::vector<float> energies;
	std::vector<float> peaks;
	std::vector<std::size_t> coverages;
	for (const std::uint8_t mipCount : { 1, 2, 3, 5, 8 }) {
		settings.mipCount = mipCount;
		const BloomPyramid pyramid = BloomPyramid::build(image, kSize, kSize, settings);
		REQUIRE(pyramid.levelCount() > 0);
		CHECK(pyramid.levelWidth(0) == kSize / 2);
		CHECK(pyramid.levelHeight(0) == kSize / 2);
		const std::vector<glm::fvec3> composite = pyramid.composite();
		energies.push_back(pyramid.energy());
		peaks.push_back(peak(composite));
		coverages.push_back(coverage(composite, 0.01f));
	}

	// The property: the total output is the bright pass's energy, whatever the chain's depth. The
	// tolerance is the bilinear upsample's own error (measured: 575.998 of 576.000 between one level
	// and eight), not a tuning knob.
	const float reference = energies.front();
	REQUIRE(reference > 0.0f);
	for (const float energy : energies) {
		CAPTURE(energy, reference);
		CHECK(energy == Catch::Approx(reference).epsilon(0.001));
	}
	// And what *does* change is the spread: a deeper chain has a lower peak and a wider footprint.
	CHECK(peaks.back() < peaks.front());
	for (const float value : peaks) {
		CHECK(value <= peaks.front() + 1e-4f);
	}
	CHECK(coverages.back() > coverages.front());

	// The graded composite scales the result (intensity and tint) but keeps the same total shape.
	settings.mipCount = 3;
	settings.intensity = 2.0f;
	const BloomPyramid plain = BloomPyramid::build(image, kSize, kSize, settings);
	settings.intensity = 1.0f;
	const BloomPyramid unscaled = BloomPyramid::build(image, kSize, kSize, settings);
	CHECK(plain.energy() == Catch::Approx(unscaled.energy()));
	const std::vector<glm::fvec3> graded = plain.gradedComposite();
	float gradedTotal = 0.0f;
	for (const glm::fvec3& texel : graded) {
		gradedTotal += texel.r;
	}
	CHECK(gradedTotal == Catch::Approx(2.0f * plain.energy()).epsilon(1e-4));
}

TEST_CASE("The chain's tonemap maps a fixed HDR value to a pinned display value", "[postchain][grading]")
{
	// A midtone through ACES and the sRGB output transform. The number is frozen because it is the
	// curve: `0.5 * (2.51 * 0.5 + 0.03) / (0.5 * (2.43 * 0.5 + 0.59) + 0.14) = 0.61631`, encoded
	// through the piecewise sRGB transfer, which is 0.80743. Editing a constant on either side of
	// this test is a change to the look, and it should fail here first.
	GradeSettings grade;
	grade.toneMap = ToneMap::Aces;
	grade.exposure = 1.0f;
	const glm::fvec3 display = grade.shade(glm::fvec3(0.5f));
	CHECK(display.x == Catch::Approx(0.80743f).margin(0.002f));
	CHECK(display.x == Catch::Approx(display.y));
	CHECK(display.x == Catch::Approx(display.z));

	// A bloom composite does not change the curve: it adds radiance before the tonemap, so the same
	// input with bloom is *brighter* and still inside the display range.
	GradeSettings bypass;
	bypass.outputSrgb = false;
	BloomSettings bloomSettings;
	bloomSettings.threshold = 1.0f;
	const BloomPyramid pyramid =
		BloomPyramid::build(brightSquare(10.0f, 4u), kSize, kSize, bloomSettings);
	const std::vector<glm::fvec3> bloomTexels = pyramid.gradedComposite();
	const std::size_t centre = std::size_t(kSize / 2) * kSize + kSize / 2;
	const glm::fvec3 withBloom = bypass.shade(glm::fvec3(0.5f) + bloomTexels[centre]);
	const glm::fvec3 withoutBloom = bypass.shade(glm::fvec3(0.5f));
	CHECK(withBloom.x > withoutBloom.x);
	CHECK(withBloom.x <= 1.0f);
}


TEST_CASE("Full SMAA leaves flat areas and softens a staircase edge", "[smaa][postchain]")
{
	// A flat image is untouched: with no luma edge the edge pass writes nothing and the
	// blend pass returns the source texel.
	std::vector<glm::fvec3> flat(std::size_t(kSize) * kSize, glm::fvec3(0.5f));
	const std::vector<glm::fvec3> flatResolved = smaaResolveImage(flat, kSize, kSize);
	REQUIRE(flatResolved.size() == flat.size());
	for (std::size_t i = 0; i < flat.size(); ++i) {
		CHECK(flatResolved[i].x == Catch::Approx(0.5f));
	}

	// A staircase edge (x + 0.5 < y is black, the rest white) is the canonical SMAA case:
	// orthogonal/diagonal pattern searches see crossing edges and produce area weights on both
	// sides of the staircase, while pixels far from it stay untouched.
	std::vector<glm::fvec3> image(std::size_t(kSize) * kSize);
	for (std::uint32_t y = 0; y < kSize; ++y) {
		for (std::uint32_t x = 0; x < kSize; ++x) {
			image[std::size_t(y) * kSize + x] =
				glm::fvec3(float(x) + 0.5f < float(y) ? 0.0f : 1.0f);
		}
	}
	SmaaSettings settings;
	const std::vector<glm::fvec3> resolved = smaaResolveImage(image, kSize, kSize, settings);
	REQUIRE(resolved.size() == image.size());

	CHECK(resolved[std::size_t(10) * kSize + 50].x == Catch::Approx(1.0f));
	CHECK(resolved[std::size_t(50) * kSize + 10].x == Catch::Approx(0.0f));
	std::size_t changed = 0;
	float largestDifference = 0.0f;
	for (std::size_t i = 0; i < image.size(); ++i) {
		const float difference = std::abs(resolved[i].x - image[i].x);
		if (difference > 1e-4f) {
			++changed;
			largestDifference = std::max(largestDifference, difference);
		}
	}
	CHECK(changed > 0);
	CHECK(largestDifference > 0.05f);

	// The single-pixel wrapper is the same reference.
	const glm::fvec3 single = smaaResolve(image, kSize, kSize, 15, 15, settings);
	CHECK(single.x == Catch::Approx(resolved[std::size_t(15) * kSize + 15].x));

	// maxBlend = 0 is the explicit bypass: the final blend scale is zero, so the source survives.
	SmaaSettings bypass;
	bypass.maxBlend = 0.0f;
	const std::vector<glm::fvec3> sharp = smaaResolveImage(image, kSize, kSize, bypass);
	for (std::size_t i = 0; i < image.size(); ++i) {
		CHECK(sharp[i].x == Catch::Approx(image[i].x));
	}

	// The embedded canonical lookup tables are present with their reference extents.
	CHECK(smaaAreaTexels().size() == SmaaAreaTexWidth * SmaaAreaTexHeight * 2u);
	CHECK(smaaSearchTexels().size() == SmaaSearchTexWidth * SmaaSearchTexHeight);
	CHECK(smaaSearchTexels()[0] == 0xfeu);
}

TEST_CASE("SmaaPass records the LUTs, intermediate targets and three dispatches",
	  "[smaa][postchain]")
{
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	SmaaPass pass = SmaaPass::create(factory, 32, 16);
	REQUIRE(pass.isValid());
	CHECK(pass.edgePipeline() != 0u);
	CHECK(pass.weightsPipeline() != 0u);
	CHECK(pass.blendPipeline() != 0u);
	CHECK(pass.edgePipeline() != pass.weightsPipeline());
	CHECK(pass.weightsPipeline() != pass.blendPipeline());
	CHECK(pass.areaTexture() != 0u);
	CHECK(pass.searchTexture() != 0u);
	REQUIRE(pass.edgesTarget().isValid());
	REQUIRE(pass.weightsTarget().isValid());
	CHECK(pass.edgesTarget().width() == 32);
	CHECK(pass.edgesTarget().height() == 16);
	CHECK(pass.edgesTarget().description().colorFormat == Kld::TextureFormat::RGBA8U);
	CHECK_FALSE(pass.edgesTarget().description().depth);
	CHECK(pass.weightsTarget().description().colorFormat == Kld::TextureFormat::RGBA8U);

	const std::vector<Kld::GfxOp> creation = writeOps(commands);
	bool sawArea = false;
	bool sawSearch = false;
	for (const Kld::GfxOp& op : creation) {
		if (op.opcode != Kld::Opcode::CreateTexture2D) {
			continue;
		}
		const Kld::OpCreateTexture2D& texture = op.opt.opCreateTexture2D;
		if (texture.id == pass.areaTexture()) {
			sawArea = true;
			CHECK(texture.format == Kld::TextureFormat::RG8U);
			CHECK(texture.width == SmaaAreaTexWidth);
			CHECK(texture.height == SmaaAreaTexHeight);
		}
		if (texture.id == pass.searchTexture()) {
			sawSearch = true;
			CHECK(texture.format == Kld::TextureFormat::R8U);
			CHECK(texture.width == SmaaSearchTexWidth);
			CHECK(texture.height == SmaaSearchTexHeight);
		}
	}
	CHECK(sawArea);
	CHECK(sawSearch);

	RenderTargetDescription targetDescription;
	targetDescription.width = 32;
	targetDescription.height = 16;
	targetDescription.depth = false;
	const RenderTarget source = RenderTarget::create(factory, targetDescription);
	const RenderTarget destination = RenderTarget::create(factory, targetDescription);
	const std::size_t before = writeOps(commands).size();
	pass.record(source.colorImage().id(), destination.colorImage().id());
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	REQUIRE(ops.size() > before);
	const std::vector<Kld::GfxOp> recorded(
		ops.begin() + static_cast<std::ptrdiff_t>(before), ops.end());
	CHECK(countOps(recorded, Kld::Opcode::BindComputePipeline) == 3u);
	CHECK(countOps(recorded, Kld::Opcode::DispatchCompute) == 3u);
	CHECK(countOps(recorded, Kld::Opcode::BindStorageImage) == 3u);
	CHECK(countOps(recorded, Kld::Opcode::ImageBarrier) == 3u);
	CHECK(countOps(recorded, Kld::Opcode::BindSampler) == 3u);
	CHECK(countOps(recorded, Kld::Opcode::BindUniformBuffer) == 3u);
	CHECK(countOps(recorded, Kld::Opcode::BindTexture) == 6u);
	std::vector<Kld::HandleId> pipelines;
	for (const Kld::GfxOp& op : recorded) {
		if (op.opcode == Kld::Opcode::BindComputePipeline) {
			pipelines.push_back(op.opt.opBindComputePipeline.id);
		}
	}
	REQUIRE(pipelines.size() == 3u);
	CHECK(pipelines[0] == pass.edgePipeline());
	CHECK(pipelines[1] == pass.weightsPipeline());
	CHECK(pipelines[2] == pass.blendPipeline());
	bool boundArea = false;
	bool boundSearch = false;
	for (const Kld::GfxOp& op : recorded) {
		if (op.opcode == Kld::Opcode::BindTexture) {
			boundArea |= op.opt.opBindTexture.texture == pass.areaTexture();
			boundSearch |= op.opt.opBindTexture.texture == pass.searchTexture();
		}
	}
	CHECK(boundArea);
	CHECK(boundSearch);

	SmaaPass empty;
	CHECK_FALSE(empty.isValid());
	CHECK_THROWS(SmaaPass::create(factory, 0, 16));
}

TEST_CASE("FXAA leaves flat areas and softens a hard step", "[fxaa][postchain]")
{
	std::vector<glm::fvec3> image(std::size_t(kSize) * kSize);
	for (std::uint32_t y = 0; y < kSize; ++y) {
		for (std::uint32_t x = 0; x < kSize; ++x) {
			image[std::size_t(y) * kSize + x] = glm::fvec3(x < kSize / 2 ? 0.0f : 1.0f);
		}
	}
	FxaaSettings settings;
	CHECK(fxaaResolve(image, kSize, kSize, 10, 10, settings).x == Catch::Approx(0.0f));
	CHECK(fxaaResolve(image, kSize, kSize, 50, 10, settings).x == Catch::Approx(1.0f));
	const glm::fvec3 darkSide = fxaaResolve(image, kSize, kSize, kSize / 2 - 1, 20, settings);
	const glm::fvec3 lightSide = fxaaResolve(image, kSize, kSize, kSize / 2, 20, settings);
	CHECK(darkSide.x > 0.0f);
	CHECK(darkSide.x <= settings.maxBlend + 1e-5f);
	CHECK(lightSide.x < 1.0f);
	CHECK(lightSide.x >= 1.0f - settings.maxBlend - 1e-5f);
	CHECK(darkSide.x + lightSide.x == Catch::Approx(1.0f));
	// A neighbourhood below the luma thresholds is not an edge.
	std::vector<glm::fvec3> soft(std::size_t(kSize) * kSize, glm::fvec3(0.5f));
	soft[std::size_t(20) * kSize + 20] = glm::fvec3(0.51f);
	CHECK(fxaaResolve(soft, kSize, kSize, 20, 20, settings).x == Catch::Approx(0.51f));
	// A zero maximum blend is the identity.
	FxaaSettings disabled = settings;
	disabled.maxBlend = 0.0f;
	CHECK(fxaaResolve(image, kSize, kSize, kSize / 2 - 1, 20, disabled).x == Catch::Approx(0.0f));
}

TEST_CASE("The HDR chain selects FXAA or no anti-aliasing", "[fxaa][postchain]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 32;
	description.height = 16;
	description.bloom.mipCount = 3;
	description.antialias = AntialiasMode::Fxaa;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());
	LinearFrameGraph graph;
	chain.buildPlan(graph);
	REQUIRE(graph.passes().size() == 4);
	CHECK(graph.passes()[3].name == "fxaa");

	RenderTargetDescription outputDescription;
	outputDescription.width = 32;
	outputDescription.height = 16;
	outputDescription.depth = false;
	const RenderTarget output = RenderTarget::create(factory, outputDescription);
	const std::size_t before = writeOps(commands).size();
	GradeSettings grade;
	chain.resolve(grade, output);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	CHECK(countOps(ops, Kld::Opcode::DrawTriangles) == 0u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 8u);

	HdrChainDescription plain = description;
	plain.antialias = AntialiasMode::None;
	HdrChain noAa = HdrChain::create(factory, plain);
	REQUIRE(noAa.isValid());
	LinearFrameGraph noAaGraph;
	noAa.buildPlan(noAaGraph);
	REQUIRE(noAaGraph.passes().size() == 3);
	CHECK(noAaGraph.passes()[2].name == "tonemap");
	const std::size_t plainBefore = writeOps(commands).size();
	noAa.resolve(grade, output);
	const std::vector<Kld::GfxOp> allPlain = writeOps(commands);
	const std::vector<Kld::GfxOp> plainOps(
		allPlain.begin() + static_cast<std::ptrdiff_t>(plainBefore), allPlain.end());
	CHECK(countOps(plainOps, Kld::Opcode::DrawTriangles) == 0u);
	CHECK(countOps(plainOps, Kld::Opcode::DispatchCompute) == 7u);
}

TEST_CASE("The HDR chain inserts the temporal resolve before bloom", "[taa][postchain]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 32;
	description.height = 16;
	description.bloom.mipCount = 3;
	description.taa.enabled = true;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());
	LinearFrameGraph graph;
	chain.buildPlan(graph);
	REQUIRE(graph.passes().size() == 5);
	CHECK(graph.passes()[0].name == "scene");
	CHECK(graph.passes()[1].name == "taa");
	CHECK(graph.passes()[2].name == "bloom");
	CHECK(graph.passes()[3].name == "tonemap");
	CHECK(graph.passes()[4].name == "smaa");

	RenderTargetDescription outputDescription;
	outputDescription.width = 32;
	outputDescription.height = 16;
	outputDescription.depth = false;
	const RenderTarget output = RenderTarget::create(factory, outputDescription);
	const std::size_t before = writeOps(commands).size();
	GradeSettings grade;
	const glm::mat4 viewProjection = glm::mat4(1.0f);
	chain.resolve(grade, output, 0, glm::inverse(viewProjection), glm::vec3(0.0f),
		viewProjection);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	// One more compute resolve than the default chain with the same bloom and AA settings.
	CHECK(countOps(ops, Kld::Opcode::DrawTriangles) == 0u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 11u);

	// A second resolve swaps the history side and still records one full-screen pass.
	const std::size_t secondBefore = writeOps(commands).size();
	chain.resolve(grade, output, 0, glm::inverse(viewProjection), glm::vec3(0.0f),
		viewProjection);
	const std::vector<Kld::GfxOp> allSecond = writeOps(commands);
	const std::vector<Kld::GfxOp> secondOps(
		allSecond.begin() + static_cast<std::ptrdiff_t>(secondBefore), allSecond.end());
	CHECK(countOps(secondOps, Kld::Opcode::DrawTriangles) == 0u);
	CHECK(countOps(secondOps, Kld::Opcode::DispatchCompute) == 11u);
}

TEST_CASE("The HDR chain inserts the transmission resolve when enabled",
		  "[transmission][postchain]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 32;
	description.height = 16;
	description.bloom.mipCount = 3;
	description.transmissionEnabled = true;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());
	CHECK(chain.sceneTarget().colorAttachmentCount() == 5);
	LinearFrameGraph graph;
	chain.buildPlan(graph);
	REQUIRE(graph.passes().size() == 6);
	CHECK(graph.passes()[0].name == "scene");
	CHECK(graph.passes()[1].name == "depthHierarchy");
	CHECK(graph.passes()[2].name == "transmission");
	CHECK(graph.passes()[3].name == "bloom");
	CHECK(graph.passes()[4].name == "tonemap");
	CHECK(graph.passes()[5].name == "smaa");

	// The chain owns the scene's Hi-Z chain (six levels for 32 x 16) and the transmission march
	// skips with its farthest image: the resolve builds it once, before the transmission pass.
	CHECK(chain.depthHierarchyNearestImage() != 0u);
	CHECK(chain.depthHierarchyFarthestImage() != 0u);
	CHECK(chain.depthHierarchyFarthestImage() != chain.depthHierarchyNearestImage());
	CHECK(chain.depthHierarchyLevels() == 6u);

	RenderTargetDescription outputDescription;
	outputDescription.width = 32;
	outputDescription.height = 16;
	outputDescription.depth = false;
	const RenderTarget output = RenderTarget::create(factory, outputDescription);
	const std::size_t before = writeOps(commands).size();
	GradeSettings grade;
	chain.resolve(grade, output);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	CHECK(countOps(ops, Kld::Opcode::DrawTriangles) == 0u);
	// 9 dispatches for the stages plus one per hierarchy level (6): the chain is built once.
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 17u);

	// A chain recorded before the resolve (`recordDepthHierarchy`, for a pass ahead of the chain)
	// is reused, not built twice: the same 15 dispatches, the six of them before the resolve.
	const std::size_t earlyBefore = writeOps(commands).size();
	chain.recordDepthHierarchy(chain.sceneTarget().depthImage().id());
	const std::vector<Kld::GfxOp> earlyAll = writeOps(commands);
	const std::vector<Kld::GfxOp> earlyOps(
		earlyAll.begin() + static_cast<std::ptrdiff_t>(earlyBefore), earlyAll.end());
	CHECK(countOps(earlyOps, Kld::Opcode::DispatchCompute) == 6u);
	const std::size_t resolveBefore = writeOps(commands).size();
	chain.resolve(grade, output);
	const std::vector<Kld::GfxOp> resolveAll = writeOps(commands);
	const std::vector<Kld::GfxOp> resolveOps(
		resolveAll.begin() + static_cast<std::ptrdiff_t>(resolveBefore), resolveAll.end());
	CHECK(countOps(resolveOps, Kld::Opcode::DispatchCompute) == 11u);
}

TEST_CASE("Lottes tonemapping, VDR quantization and the physical bloom variant have references",
	  "[postchain][grading][bloom]")
{
	GradeSettings grade;
	grade.outputSrgb = false;
	grade.dither = false;
	grade.toneMap = ToneMap::Lottes;
	const glm::fvec3 mapped = grade.shade(glm::fvec3(1.0f));
	// c * (1 + c/2) / (1 + c) at c = 1 is 0.75.
	CHECK(mapped.x == Catch::Approx(0.75f));
	CHECK(mapped.x == Catch::Approx(mapped.y));
	const glm::fvec3 quantized = quantizeVdr(glm::fvec3(0.12345f), 8u);
	CHECK(quantized.x == Catch::Approx(std::round(0.12345f * 255.0f) / 255.0f));
	CHECK(quantizeVdr(glm::fvec3(0.5f), 0u) == glm::fvec3(0.5f));

	BloomSettings physical;
	physical.physical = true;
	physical.intensity = 0.05f;
	const glm::fvec3 physicalBloom = bloomPrefilter(glm::fvec3(4.0f), physical);
	BloomSettings classic = physical;
	classic.physical = false;
	const glm::fvec3 classicBloom = bloomPrefilter(glm::fvec3(4.0f), classic);
	CHECK(physicalBloom.x > 0.0f);
	CHECK(classicBloom.x > 0.0f);
	CHECK(physicalBloom.x != Catch::Approx(classicBloom.x));
	CHECK(bloomPrefilter(glm::fvec3(0.0f), physical) == glm::fvec3(0.0f));
}

TEST_CASE("The SSAO pass uploads the variant and dispatches the AO composite",
  "[screenspace][ssao][lotte]")
{
Lotte::CommandBuffer commands;
ResourceFactory factory(commands);
SsaoPass pass = SsaoPass::create(factory);
REQUIRE(pass.isValid());

const std::size_t before = writeOps(commands).size();
SsaoSettings settings;
settings.radius = 12.0f;
settings.worldRadius = 0.75f;
settings.intensity = 2.0f;
settings.variant = SsaoVariant::Gtao;
pass.record(11, 12, 13, 14, glm::mat4(1.0f), settings, 64, 32, 15);
const std::vector<Kld::GfxOp> all = writeOps(commands);
const std::vector<Kld::GfxOp> ops(all.begin() + static_cast<std::ptrdiff_t>(before),
all.end());

CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 1);
CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1);
CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 1);
CHECK(countOps(ops, Kld::Opcode::BindTexture) == 4);
CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 1);
for (const Kld::GfxOp& op : ops) {
if (op.opcode == Kld::Opcode::BindUniformBuffer)
CHECK(op.opt.opBindUniformBuffer.size == 176u);
}

// The uniform block is 44 floats: two matrices, `parameters`, `texelSize` and `variantInfo`
// (variant index, directions, rings per direction, reserved) at 40..43. GTAO is variant 3
// with six directions of four rings - the CPU reference's `SsaoDetail::horizonEstimate`
	// counts, which `ssao.comp.hlsl` reads from `variantInfo.y`/`.z`.
	const Kld::GfxOp* uniformBuffer = nullptr;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::UpdateBufferObject
			&& op.opt.opUpdateBufferObject.data != nullptr)
			uniformBuffer = &op;
	}
	REQUIRE(uniformBuffer != nullptr);
	CHECK(uniformBuffer->opt.opUpdateBufferObject.size == 176u);
	const auto* values = static_cast<const float*>(uniformBuffer->opt.opUpdateBufferObject.data);
	CHECK(values[40] == Catch::Approx(3.0f));
	CHECK(values[41] == Catch::Approx(6.0f));
	CHECK(values[42] == Catch::Approx(4.0f));
	CHECK(values[43] == Catch::Approx(0.0f));

	// The default settings keep the base spiral: `variantInfo.x == 0` selects it in the shader.
	const std::size_t baseBefore = writeOps(commands).size();
	pass.record(11, 12, 13, 14, glm::mat4(1.0f), SsaoSettings {}, 64, 32, 15);
	const std::vector<Kld::GfxOp> baseAll = writeOps(commands);
	const std::vector<Kld::GfxOp> baseOps(
baseAll.begin() + static_cast<std::ptrdiff_t>(baseBefore), baseAll.end());
	const Kld::GfxOp* baseBuffer = nullptr;
	for (const Kld::GfxOp& op : baseOps) {
		if (op.opcode == Kld::Opcode::UpdateBufferObject
			&& op.opt.opUpdateBufferObject.data != nullptr)
			baseBuffer = &op;
	}
	REQUIRE(baseBuffer != nullptr);
	const auto* baseValues = static_cast<const float*>(baseBuffer->opt.opUpdateBufferObject.data);
	CHECK(baseValues[40] == Catch::Approx(0.0f));
}

TEST_CASE("The HDR chain records an RGBA16F scene target and three resolve passes",
		  "[postchain][lotte]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 32;
	description.height = 16;
	description.bloom.mipCount = 3;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());

	// The scene keeps radiance, so the target is half-float and has somewhere to write depth.
	CHECK(chain.sceneTarget().description().colorFormat == Kld::TextureFormat::RGBA16F);
	CHECK(chain.sceneTarget().description().depth);
	// The forward pass writes colour (0), geometric normal (1), ambient-only (2), the transmission
	// record (3) and the volume attenuation record (4) into the scene target.
	CHECK(chain.sceneTarget().colorAttachmentCount() == 5);
	CHECK(chain.sceneTarget().colorImage(1).id() != 0);
	CHECK(chain.sceneTarget().colorImage(2).id() != 0);
	CHECK(chain.sceneTarget().colorImage(3).id() != 0);
	CHECK(chain.sceneTarget().colorImage(4).id() != 0);
	CHECK(chain.ldrTarget().description().colorFormat == Kld::TextureFormat::RGBA8U);
	CHECK_FALSE(chain.ldrTarget().description().depth);

	// The LDR target takes the described output format: `RGB10A2U` is the opt-in for a 10-bit
	// output, paired with `GradeSettings::ditherDepth = DitherDepth::TenBit` and a device whose
	// `HalCapabilities::supportsTenBitStorageImage` is set. The HDR scene target stays half-float.
	HdrChainDescription tenBitDescription = description;
	tenBitDescription.outputFormat = Kld::TextureFormat::RGB10A2U;
	HdrChain tenBitChain = HdrChain::create(factory, tenBitDescription);
	REQUIRE(tenBitChain.isValid());
	CHECK(tenBitChain.ldrTarget().description().colorFormat == Kld::TextureFormat::RGB10A2U);
	CHECK(tenBitChain.sceneTarget().description().colorFormat == Kld::TextureFormat::RGBA16F);

	// The mip chain halves from the scene's extents.
	CHECK(chain.bloom().levelCount() == 3);
	CHECK(chain.bloom().levelWidth(0) == 16);
	CHECK(chain.bloom().levelWidth(1) == 8);
	CHECK(chain.bloom().levelWidth(2) == 4);
	CHECK(chain.bloom().levelHeight(0) == 8);

	RenderTargetDescription outputDescription;
	outputDescription.width = 32;
	outputDescription.height = 16;
	outputDescription.depth = false;
	const RenderTarget output = RenderTarget::create(factory, outputDescription);

	const std::size_t before = writeOps(commands).size();
	GradeSettings grade;
	grade.toneMap = ToneMap::Aces;
	chain.resolve(grade, output);
	REQUIRE(chain.bloomTexture() != 0);

	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(all.begin() + static_cast<std::ptrdiff_t>(before), all.end());

	// Three downsample passes, two combines, the full-resolution scene+bloom composite, the tonemap
	// and the resolve: eight compute dispatches, and no render-pass bracket anywhere in the chain.
	const std::size_t expectedPasses = 3u + 2u + 1u + 1u + 3u;
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 0u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 0u);
	CHECK(countOps(ops, Kld::Opcode::DrawTriangles) == 0u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == expectedPasses);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == expectedPasses);
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == expectedPasses);
	CHECK(countOps(ops, Kld::Opcode::ImageBarrier) == expectedPasses);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == expectedPasses);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == expectedPasses);
	// The tonemap samples the bloom result, and its CLUT slot is a 3D texture even without a table.
	const auto lutBindings = std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BindTexture &&
			   op.opt.opBindTexture.type == Kld::TextureBindingType::Texture3D;
	});
	CHECK(lutBindings == 1);

	// An empty chain refuses to record, and a zero extent refuses to be created.
	HdrChain empty;
	CHECK_FALSE(empty.isValid());
	CHECK_THROWS(empty.resolve(grade, output));
	HdrChainDescription bad;
	bad.width = 0;
	bad.height = 16;
	CHECK_THROWS(HdrChain::create(factory, bad));
}


TEST_CASE("HdrChain resolves multisampled scene colour and depth before post", "[postchain][msaa]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 32;
	description.height = 16;
	description.sceneSamples = 4;
	description.antialias = AntialiasMode::None;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());
	CHECK(chain.sceneTarget().samples() == 4);
	CHECK(chain.sceneTarget().isMultisampled());
	CHECK(chain.sceneTarget().depthImage().id() != 0);
	RenderTargetDescription outputDescription;
	outputDescription.width = 32;
	outputDescription.height = 16;
	outputDescription.depth = false;
	const RenderTarget output = RenderTarget::create(factory, outputDescription);
	const std::size_t before = writeOps(commands).size();
	chain.resolve(GradeSettings {}, output);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(all.begin() + static_cast<std::ptrdiff_t>(before),
		all.end());
	CHECK(countOps(ops, Kld::Opcode::ResolveImage2D) == 6u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) > 0u);
}

TEST_CASE("The chain's plan is four passes in dependency order", "[postchain][framegraph]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 64;
	description.height = 32;
	HdrChain chain = HdrChain::create(factory, description);

	LinearFrameGraph graph;
	chain.buildPlan(graph);
	CHECK(graph.errors().empty());
	REQUIRE(graph.passes().size() == 4);
	CHECK(graph.passes()[0].name == "scene");
	CHECK(graph.passes()[1].name == "bloom");
	CHECK(graph.passes()[2].name == "tonemap");
	CHECK(graph.passes()[3].name == "smaa");

	// The schedule is the insertion order because the chain is linear, and each step is a
	// read-after-write on the previous one's output.
	const std::span<const std::uint32_t> order = graph.executionOrder();
	REQUIRE(order.size() == 4);
	for (std::uint32_t pass = 0; pass < 4; ++pass) {
		CHECK(order[pass] == pass);
	}
	REQUIRE(graph.hazards().size() == 3);
	for (const FrameGraphHazard& hazard : graph.hazards()) {
		CHECK(hazard.dependency == FrameGraphDependency::ReadAfterWrite);
	}
	// The output is the frame's external resource, which is what makes the AA pass a cull root.
	CHECK(graph.resources().back().name == "output");
	CHECK(graph.resources().back().external);
}

TEST_CASE("The HDR chain shares its scene depth with the WBOIT emit targets",
		"[postchain][wboit]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 64;
	description.height = 32;
	description.wboitEnabled = true;
	description.wboitLayers = 2;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());
	CHECK(chain.wboit().layerCount() == 2u);
	CHECK(chain.wboitAccumulationTarget(0).description().externalDepth
		== chain.sceneTarget().depthImage().id());
	CHECK(chain.wboitAccumulationTarget(1).description().externalDepth
		== chain.sceneTarget().depthImage().id());
	// An out-of-range layer count is refused rather than silently clamped.
	HdrChainDescription bad = description;
	bad.wboitLayers = 0;
	CHECK_THROWS(HdrChain::create(factory, bad));
	// The moment tier reaches the chain's pass: one layer (it has none), its own targets.
	HdrChainDescription momentDescription;
	momentDescription.width = 64;
	momentDescription.height = 32;
	momentDescription.wboitEnabled = true;
	momentDescription.wboitTier = WboitTier::Moment;
	HdrChain moment = HdrChain::create(factory, momentDescription);
	REQUIRE(moment.isValid());
	CHECK(moment.wboit().tier() == WboitTier::Moment);
	CHECK(moment.wboit().layerCount() == 1u);
	CHECK(moment.wboit().momentTarget().isValid());
	CHECK(moment.wboitAccumulationTarget().description().externalDepth
		== moment.sceneTarget().depthImage().id());
	// The moment tier has no layers, so asking for two is refused.
	momentDescription.wboitLayers = 2;
	CHECK_THROWS(HdrChain::create(factory, momentDescription));
}

TEST_CASE("The HDR chain composites the selection outline stage when enabled",
		"[postchain][outline]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 32;
	description.height = 16;
	description.bloom.mipCount = 3;
	description.outlineEnabled = true;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());
	CHECK(chain.outline().isValid());
	CHECK(chain.outlineMaskTarget().description().externalDepth
		== chain.sceneTarget().depthImage().id());
	CHECK(chain.outlineMaskTarget().description().colorFormat == Kld::TextureFormat::RGBA8U);

	LinearFrameGraph graph;
	chain.buildPlan(graph);
	REQUIRE(graph.passes().size() == 5u);
	CHECK(graph.passes()[0].name == "scene");
	CHECK(graph.passes()[1].name == "outline");
	CHECK(graph.passes()[2].name == "bloom");
	CHECK(graph.passes()[3].name == "tonemap");
	CHECK(graph.passes()[4].name == "smaa");

	RenderTargetDescription outputDescription;
	outputDescription.width = 32;
	outputDescription.height = 16;
	outputDescription.depth = false;
	const RenderTarget output = RenderTarget::create(factory, outputDescription);
	const std::size_t before = writeOps(commands).size();
	GradeSettings grade;
	chain.resolve(grade, output);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	// The base chain (three bloom levels, full three-pass SMAA) records ten dispatches; the
	// outline composite adds one.
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 11u);
	CHECK(countOps(ops, Kld::Opcode::DrawTriangles) == 0u);
}

TEST_CASE("The HDR chain inserts the bokeh gather when enabled", "[postchain][dof][bokeh]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 32;
	description.height = 16;
	description.bloom.mipCount = 3;
	HdrChain plain = HdrChain::create(factory, description);
	REQUIRE(plain.isValid());
	HdrChainDescription withBokeh = description;
	withBokeh.bokehEnabled = true;
	HdrChain chain = HdrChain::create(factory, withBokeh);
	REQUIRE(chain.isValid());
	LinearFrameGraph bokehGraph;
	chain.buildPlan(bokehGraph);
	bool sawBokehNode = false;
	for (const FrameGraphPassDesc& pass : bokehGraph.passes()) {
		if (pass.name == "bokeh") {
			sawBokehNode = true;
		}
	}
	CHECK(sawBokehNode);

	RenderTargetDescription outputDescription;
	outputDescription.width = 32;
	outputDescription.height = 16;
	outputDescription.depth = false;
	const RenderTarget output = RenderTarget::create(factory, outputDescription);
	GradeSettings grade;
	const std::size_t plainBefore = writeOps(commands).size();
	plain.resolve(grade, output);
	const std::vector<Kld::GfxOp> plainAll = writeOps(commands);
	const std::size_t bokehBefore = plainAll.size();
	chain.resolve(grade, output);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> plainOps(
		plainAll.begin() + static_cast<std::ptrdiff_t>(plainBefore), plainAll.end());
	const std::vector<Kld::GfxOp> bokehOps(
		all.begin() + static_cast<std::ptrdiff_t>(bokehBefore), all.end());
	CHECK(countOps(bokehOps, Kld::Opcode::DispatchCompute)
		== countOps(plainOps, Kld::Opcode::DispatchCompute) + BokehDofPass::dispatchCount());
}

TEST_CASE("HdrChainDescription configures scene depth-stencil format", "[postchain][stencil]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);

	HdrChainDescription defaultDesc;
	defaultDesc.width = 32;
	defaultDesc.height = 16;
	defaultDesc.bloom.mipCount = 2;
	const HdrChain defaultChain = HdrChain::create(factory, defaultDesc);
	REQUIRE(defaultChain.isValid());
	CHECK(defaultChain.sceneTarget().description().depthFormat == Kld::TextureFormat::DEPTH_COMPONENT24);
	CHECK_FALSE(defaultChain.sceneTarget().hasStencil());

	const std::size_t beforeStencil = writeOps(commands).size();
	HdrChainDescription stencilDesc = defaultDesc;
	stencilDesc.sceneDepthFormat = Kld::TextureFormat::DEPTH24_STENCIL8;
	const HdrChain stencilChain = HdrChain::create(factory, stencilDesc);
	REQUIRE(stencilChain.isValid());
	CHECK(stencilChain.sceneTarget().description().depthFormat == Kld::TextureFormat::DEPTH24_STENCIL8);
	CHECK(stencilChain.sceneTarget().hasStencil());

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	bool sawDepthStencilRole = false;
	for (std::size_t i = beforeStencil; i < ops.size(); ++i) {
		const Kld::GfxOp& op = ops[i];
		if (op.opcode == Kld::Opcode::CreateFramebuffer
			&& op.opt.opCreateFramebuffer.id == stencilChain.sceneTarget().framebuffer()) {
			const auto& fb = op.opt.opCreateFramebuffer;
			for (std::uint32_t a = 0; a < fb.attachmentCount; ++a) {
				if (fb.attachments[a].role == Kld::FramebufferAttachmentRole::DepthStencil) {
					sawDepthStencilRole = true;
				}
			}
		}
	}
	CHECK(sawDepthStencilRole);
}


