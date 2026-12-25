/**
 * @file AutoExposureTests.cpp
 * @brief Histogram auto exposure: the CPU references and the recorded passes.
 *
 * The suite has no device, so the bin mapping, the weighted log average, the adaptation and the
 * calibration are asserted through the CPU references, and the GPU half through the recorded
 * `GfxOp` batch and the chain plan, the way `[grading]` and `[postchain]` do it.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteAutoExposure.hpp>
#include <Lotte/GFX/LteColorGrading.hpp>
#include <Lotte/GFX/LteFrameGraph.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gfx;
using Lotte::CommandBuffer;

std::vector<Kld::GfxOp> writeOps(CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

std::vector<Kld::GfxOp> opsSince(CommandBuffer& commands, std::size_t start)
{
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	return std::vector<Kld::GfxOp>(all.begin() + static_cast<std::ptrdiff_t>(start), all.end());
}

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

const Kld::GfxOp* findTextureAt(const std::vector<Kld::GfxOp>& ops, std::uint32_t slot)
{
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindTexture && op.opt.opBindTexture.slot == slot) {
			return &op;
		}
	}
	return nullptr;
}

void dummyImageReadback(const void*, std::uint32_t, std::uint16_t, std::uint16_t, std::uint32_t,
		void*)
{
}

const Kld::GfxOp* findOp(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == opcode) {
			return &op;
		}
	}
	return nullptr;
}

} // namespace

TEST_CASE("Auto exposure maps luminance into the log histogram bins", "[exposure]")
{
	ExposureSettings settings;
	settings.bins = 64;
	settings.minLogLuminance = -8.0f;
	settings.maxLogLuminance = 8.0f;
	REQUIRE(exposureBinCount(settings) == 64u);

	// Non-finite or non-positive luminance is the excluded bin 0.
	CHECK(luminanceBin(glm::fvec3(0.0f), settings) == 0u);
	CHECK(luminanceBin(glm::fvec3(-1.0f), settings) == 0u);
	CHECK(luminanceBin(glm::fvec3(std::numeric_limits<float>::quiet_NaN()), settings) == 0u);
	CHECK(luminanceBin(glm::fvec3(std::numeric_limits<float>::infinity()), settings) == 0u);
	// Below the range clamps into the first interior bin, above it into the outlier bin.
	CHECK(luminanceBin(glm::fvec3(1e-6f, 0.0f, 0.0f), settings) == 1u);
	CHECK(luminanceBin(glm::fvec3(1e6f, 0.0f, 0.0f), settings) == 63u);
	// Pure red 1.0 has luminance 0.2126: log2 is about -2.234, v = 0.3604, bin = 1 + 22.
	CHECK(luminanceBin(glm::fvec3(1.0f, 0.0f, 0.0f), settings) == 23u);
	// Pure red 256.0 has luminance 54.4256: log2 5.766, v = 0.8604, bin = 1 + 53.
	CHECK(luminanceBin(glm::fvec3(256.0f, 0.0f, 0.0f), settings) == 54u);

	// The bin count snaps to a power of two in [32, 256], the tile edge to a multiple of 8.
	settings.bins = 7;
	CHECK(exposureBinCount(settings) == 32u);
	settings.bins = 100;
	CHECK(exposureBinCount(settings) == 64u);
	settings.bins = 300;
	CHECK(exposureBinCount(settings) == 256u);
	settings.tileSize = 3;
	CHECK(exposureTileEdge(settings) == 8u);
	settings.tileSize = 20;
	CHECK(exposureTileEdge(settings) == 16u);
	settings.tileSize = 100;
	CHECK(exposureTileEdge(settings) == 64u);

	// 64x32 source, tile edge 16 half-res texels: half size 32x16 -> 2x1 tiles.
	settings.bins = 256;
	settings.tileSize = 16;
	const ExposureHistogramShape shape = exposureHistogramShape(64, 32, settings);
	CHECK(shape.bins == 256u);
	CHECK(shape.tileEdge == 16u);
	CHECK(shape.halfWidth == 32u);
	CHECK(shape.halfHeight == 16u);
	CHECK(shape.tilesX == 2u);
	CHECK(shape.tilesY == 1u);
	CHECK(shape.tileCount() == 2u);
	CHECK(shape.tileBufferBytes() == 2u * 256u * 4u);
}

TEST_CASE("Auto exposure histogram counts sum to the pixels", "[exposure]")
{
	ExposureSettings settings;
	settings.bins = 32;
	settings.minLogLuminance = -8.0f;
	settings.maxLogLuminance = 8.0f;
	std::vector<glm::fvec3> colours(64, glm::fvec3(0.2126f, 0.0f, 0.0f));
	colours[0] = glm::fvec3(0.0f);            // excluded bin 0
	colours[1] = glm::fvec3(1e6f, 0.0f, 0.0f); // outlier bin 31
	const std::vector<std::uint32_t> histogram = buildExposureHistogram(colours, settings);
	REQUIRE(histogram.size() == 32u);
	CHECK(std::accumulate(histogram.begin(), histogram.end(), 0u) == 64u);
	CHECK(histogram[0] == 1u);
	CHECK(histogram[31] == 1u);
	CHECK(histogram[1] + histogram[2] + histogram[3] + histogram[4] == 0u);

	// The row-major image form produces the same counts and rejects a short span.
	const std::vector<std::uint32_t> image = exposureHistogramForImage(colours, 8, 8, settings);
	CHECK(image == histogram);
	CHECK(exposureHistogramForImage(colours, 16, 8, settings).empty());
	CHECK(exposureHistogramForImage(colours, 0, 8, settings).empty());
	CHECK(exposureHistogramForImage(colours, 8, 0, settings).empty());

	// An empty span is a zero histogram of the declared size, not an empty vector.
	const std::vector<std::uint32_t> empty = buildExposureHistogram({}, settings);
	REQUIRE(empty.size() == 32u);
	CHECK(std::accumulate(empty.begin(), empty.end(), 0u) == 0u);
}

TEST_CASE("Auto exposure averages the weighted log histogram and adapts", "[exposure]")
{
	ExposureSettings settings;
	settings.bins = 32;
	settings.minLogLuminance = -8.0f;
	settings.maxLogLuminance = 8.0f;
	// bins - 2 = 30: bin 16 gives (16 - 1) / 30 * 16 - 8 = 0, i.e. luminance 1.
	std::vector<std::uint32_t> middle(32, 0u);
	middle[16] = 10u;
	CHECK(weightedLogAverageLuminance(middle, settings) == Catch::Approx(1.0f));
	std::vector<std::uint32_t> low(32, 0u);
	low[1] = 4u;
	CHECK(weightedLogAverageLuminance(low, settings) == Catch::Approx(1.0f / 256.0f));
	std::vector<std::uint32_t> high(32, 0u);
	high[31] = 4u;
	CHECK(weightedLogAverageLuminance(high, settings) == Catch::Approx(256.0f));

	// Bin 0 (the excluded bin) does not contribute to the average.
	std::vector<std::uint32_t> excluded(32, 0u);
	excluded[0] = 100u;
	excluded[16] = 10u;
	CHECK(weightedLogAverageLuminance(excluded, settings) == Catch::Approx(1.0f));
	CHECK(weightedLogAverageLuminance(std::span<const std::uint32_t>(), settings) == 0.0f);
	std::vector<std::uint32_t> onlyExcluded(32, 0u);
	onlyExcluded[0] = 5u;
	CHECK(weightedLogAverageLuminance(onlyExcluded, settings) == 0.0f);

	// Adaptation: dt = 0 leaves the previous luminance untouched; one time constant covers ~63%.
	CHECK(adaptExposure(2.0f, 10.0f, 0.0f, 1.0f) == 2.0f);
	CHECK(adaptExposure(2.0f, 10.0f, 1.0f, 1.0f)
		== Catch::Approx(2.0f + 8.0f * (1.0f - std::exp(-1.0f))));
	CHECK(adaptExposure(2.0f, 10.0f, 1.0f, 0.0f) == Catch::Approx(10.0f).margin(1e-2f));
	CHECK(adaptExposure(1.0f, 1.0f, 5.0f, 1.0f) == Catch::Approx(1.0f));
	const float step = adaptExposure(2.0f, 10.0f, 0.5f, 1.0f);
	CHECK(step > 2.0f);
	CHECK(step < 10.0f);

	// Calibration: at the default target, luminance 0.18 yields exposureScale.
	ExposureSettings calibration;
	CHECK(exposureForLuminance(0.18f, calibration) == Catch::Approx(1.0f));
	calibration.exposureScale = 2.5f;
	CHECK(exposureForLuminance(0.18f, calibration) == Catch::Approx(2.5f));
	CHECK(exposureForLuminance(0.36f, calibration) == Catch::Approx(1.25f));
	CHECK(exposureForLuminance(0.0f, calibration) > 0.0f);
}

TEST_CASE("The grading pass consumes the optional exposure image", "[exposure][grading]")
{
	GradeSettings grade;
	grade.outputSrgb = false;
	grade.exposure = 2.0f;
	CHECK(grade.shade(glm::fvec3(0.25f)).x == Catch::Approx(0.5f));
	// With an adapted multiplier the effective exposure is exposure * adapted.
	CHECK(grade.shade(glm::fvec3(0.25f), nullptr, glm::ivec2(0), 0, 0.5f).x
		== Catch::Approx(0.25f));
	// Absent multiplier: the manual exposure is unchanged.
	CHECK(grade.shade(glm::fvec3(0.25f), nullptr, glm::ivec2(0), 0, std::nullopt).x
		== Catch::Approx(0.5f));

	CommandBuffer commands;
	ResourceFactory factory(commands);
	ColorGradingPass pass = ColorGradingPass::create(factory);
	REQUIRE(pass.isValid());
	GradeSettings settings;
	settings.outputSrgb = false;
	const std::size_t before = writeOps(commands).size();
	pass.record(42, settings, 43, 16, 16, 0, 77);
	const std::vector<Kld::GfxOp> ops = opsSince(commands, before);
	const Kld::GfxOp* slot2 = findTextureAt(ops, 2);
	REQUIRE(slot2 != nullptr);
	CHECK(slot2->opt.opBindTexture.texture == Kld::HandleId(77));
	CHECK(slot2->opt.opBindTexture.type == Kld::TextureBindingType::Texture2D);

	// Without an exposure image a neutral 1x1 fallback is bound instead.
	const std::size_t secondBefore = writeOps(commands).size();
	pass.record(42, settings, 43, 16, 16);
	const std::vector<Kld::GfxOp> second = opsSince(commands, secondBefore);
	const Kld::GfxOp* fallback = findTextureAt(second, 2);
	REQUIRE(fallback != nullptr);
	CHECK(fallback->opt.opBindTexture.texture != Kld::HandleId(0));
	CHECK(fallback->opt.opBindTexture.texture != Kld::HandleId(77));
}

TEST_CASE("The auto exposure pass records the histogram, adapt and their barriers",
		  "[exposure][postchain]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	ExposureSettings settings;
	CHECK_THROWS(AutoExposurePass::create(factory, 0, 16));
	CHECK_THROWS(AutoExposurePass::create(factory, 16, 0));
	AutoExposurePass pass = AutoExposurePass::create(factory, 64, 32, settings);
	REQUIRE(pass.isValid());
	CHECK(AutoExposurePass::dispatchCount() == 2u);
	// 64x32 -> half 32x16, tile edge 16 -> 2x1 tiles of 256 bins.
	CHECK(pass.shape().bins == 256u);
	CHECK(pass.shape().tilesX == 2u);
	CHECK(pass.shape().tilesY == 1u);
	CHECK(pass.shape().tileBufferBytes() == 2u * 256u * 4u);
	CHECK(pass.histogramBuffer() != 0);

	const Kld::HandleId firstImage = pass.exposureImage();
	CHECK(firstImage != 0);
	const std::size_t before = writeOps(commands).size();
	pass.record(10, 1.0f / 60.0f);
	const std::vector<Kld::GfxOp> ops = opsSince(commands, before);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 2u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BufferBarrier) == 1u);
	CHECK(countOps(ops, Kld::Opcode::ImageBarrier) == 1u);
	CHECK(countOps(ops, Kld::Opcode::UpdateBufferObject) == 1u);

	// Dispatch grids: one 8x8 group per tile, then one 256-thread group.
	std::vector<std::array<std::uint32_t, 3>> dispatches;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::DispatchCompute) {
			dispatches.push_back({ op.opt.opDispatchCompute.groupCountX,
				op.opt.opDispatchCompute.groupCountY,
				op.opt.opDispatchCompute.groupCountZ });
		}
	}
	REQUIRE(dispatches.size() == 2u);
	CHECK(dispatches[0] == (std::array<std::uint32_t, 3> { 2u, 1u, 1u }));
	CHECK(dispatches[1] == (std::array<std::uint32_t, 3> { 1u, 1u, 1u }));

	// The ping-pong alternates the 1x1 state image the grading pass samples.
	const Kld::HandleId secondImage = pass.exposureImage();
	CHECK(secondImage != firstImage);
	pass.record(10, 1.0f / 60.0f);
	CHECK(pass.exposureImage() == firstImage);

	// The 1x1 state readback: one ReadImage2D of the state image the adapt dispatch wrote.
	const std::size_t readbackBefore = writeOps(commands).size();
	pass.recordReadback(commands, dummyImageReadback, nullptr);
	const std::vector<Kld::GfxOp> readbackOps = opsSince(commands, readbackBefore);
	REQUIRE(countOps(readbackOps, Kld::Opcode::ReadImage2D) == 1u);
	const Kld::GfxOp* readback = findOp(readbackOps, Kld::Opcode::ReadImage2D);
	REQUIRE(readback != nullptr);
	CHECK(readback->opt.opReadImage2D.image == pass.exposureImage());
	CHECK(readback->opt.opReadImage2D.width == 1u);
	CHECK(readback->opt.opReadImage2D.height == 1u);
	// A null callback records nothing.
	const std::size_t nullBefore = writeOps(commands).size();
	pass.recordReadback(commands, nullptr, nullptr);
	CHECK(opsSince(commands, nullBefore).empty());

	AutoExposurePass empty;
	CHECK_FALSE(empty.isValid());
	CHECK_THROWS(empty.record(1, 0.016f));
	const std::size_t emptyBefore = writeOps(commands).size();
	empty.recordReadback(commands, dummyImageReadback, nullptr);
	CHECK(opsSince(commands, emptyBefore).empty());
}

TEST_CASE("An EV100 camera and the adaptive exposure are the same curve", "[exposure][ev]")
{
	// EV100 = log2(L) + 3 (ISO 100, K = 12.5), inverted: L = 2^(EV100 - 3).
	CHECK(ev100Luminance(3.0f) == Catch::Approx(1.0f));
	CHECK(ev100Luminance(15.0f) == Catch::Approx(4096.0f));
	CHECK(ev100Luminance(-1.0f) == Catch::Approx(1.0f / 16.0f));
	CHECK(ev100ForLuminance(1.0f) == Catch::Approx(3.0f));
	CHECK(ev100ForLuminance(4096.0f) == Catch::Approx(15.0f));
	CHECK(ev100ForLuminance(0.0f) == 0.0f);
	CHECK(ev100ForLuminance(-1.0f) == 0.0f);
	for (const float luminance : { 0.02f, 0.18f, 1.0f, 250.0f, 32000.0f }) {
		CHECK(ev100Luminance(ev100ForLuminance(luminance))
			== Catch::Approx(luminance).epsilon(1e-4f));
	}

	// A camera at EV100 maps the luminance that EV meters onto middle grey.
	const ExposureSettings settings;
	CHECK(exposureForEv100(0.0f, settings) == Catch::Approx(0.18f * 8.0f));
	CHECK(exposureForEv100(15.0f, settings) == Catch::Approx(0.18f / 4096.0f));
	// One stop more light halves the exposure; `ev100 - 1` is a +1 stop compensation.
	CHECK(exposureForEv100(14.0f, settings)
		== Catch::Approx(2.0f * exposureForEv100(15.0f, settings)));
	// exposureScale is the linear form of the same knob.
	ExposureSettings compensated = settings;
	compensated.exposureScale = 2.0f;
	CHECK(exposureForEv100(15.0f, compensated)
		== Catch::Approx(2.0f * exposureForEv100(15.0f, settings)));

	// The adaptive pass computes exactly the EV camera's curve: the histogram's measured
	// luminance, metered as an EV, gives the exposure the pass derives.
	for (const float luminance : { 0.05f, 0.18f, 2.0f, 500.0f }) {
		CHECK(exposureForEv100(ev100ForLuminance(luminance), settings)
			== Catch::Approx(exposureForLuminance(luminance, settings)).epsilon(1e-4f));
	}

	// The histogram range is named in EV too: the default is EV100 -4 .. 18, and the bin of the
	// EV-implied luminance sits inside the range rather than in the outlier bin.
	ExposureSettings histogram;
	CHECK(histogram.minLogLuminance == Catch::Approx(-7.0f));
	CHECK(histogram.maxLogLuminance == Catch::Approx(15.0f));
	CHECK(ev100HistogramRange(histogram, -6.0f, 16.0f) == Catch::Approx(22.0f));
	CHECK(histogram.minLogLuminance == Catch::Approx(-9.0f));
	CHECK(histogram.maxLogLuminance == Catch::Approx(13.0f));
	const std::uint32_t bin = luminanceBin(glm::fvec3(ev100Luminance(10.0f)), histogram);
	CHECK(bin > 0u);
	CHECK(bin < exposureBinCount(histogram) - 1u);
}

TEST_CASE("The 1x1 exposure readback decodes r as luminance and g as exposure", "[exposure]")
{
	const std::array<float, 4> state { 0.25f, 0.72f, 0.0f, 1.0f };
	const std::uint32_t bytes = std::uint32_t(state.size() * sizeof(float));
	const ExposureState decoded = decodeExposureReadback(state.data(), bytes);
	CHECK(decoded.valid);
	CHECK(decoded.luminance == Catch::Approx(0.25f));
	CHECK(decoded.exposure == Catch::Approx(0.72f));
	// The EV camera HUD reads the metered EV100: log2(0.25) + 3 = 1.
	CHECK(decoded.ev100 == Catch::Approx(1.0f));
	// The pair is the contract `exposureImage` documents: `g` is the exposure `r` derives.
	ExposureSettings settings;
	CHECK(decoded.exposure == Catch::Approx(exposureForLuminance(decoded.luminance, settings))
		.margin(1e-4f));

	// Null, short or non-finite readbacks are invalid and stay at the neutral {0, 1}.
	const std::array<float, 4> nanState { std::numeric_limits<float>::quiet_NaN(), 1.0f, 0.0f, 1.0f };
	for (const ExposureState& invalid : { decodeExposureReadback(nullptr, bytes),
			decodeExposureReadback(state.data(), 4u), decodeExposureReadback(state.data(), 0u),
			decodeExposureReadback(nanState.data(), bytes) }) {
		CHECK_FALSE(invalid.valid);
		CHECK(invalid.luminance == 0.0f);
		CHECK(invalid.exposure == 1.0f);
		CHECK(invalid.ev100 == 0.0f);
	}
}

TEST_CASE("The HDR chain records and plans the auto exposure stage when enabled",
		  "[postchain][exposure]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	HdrChainDescription plainDescription;
	plainDescription.width = 32;
	plainDescription.height = 16;
	plainDescription.bloom.mipCount = 3;
	HdrChain plain = HdrChain::create(factory, plainDescription);
	REQUIRE(plain.isValid());
	HdrChainDescription description = plainDescription;
	description.autoExposure.enabled = true;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());
	CHECK(chain.description().autoExposure.enabled);

	LinearFrameGraph graph;
	chain.buildPlan(graph);
	std::vector<std::string> names;
	for (const FrameGraphPassDesc& pass : graph.passes()) {
		names.push_back(pass.name);
	}
	const auto histogram = std::find(names.begin(), names.end(), "exposure.histogram");
	const auto adapt = std::find(names.begin(), names.end(), "exposure.adapt");
	const auto bloom = std::find(names.begin(), names.end(), "bloom");
	REQUIRE(histogram != names.end());
	REQUIRE(adapt != names.end());
	REQUIRE(bloom != names.end());
	CHECK(histogram < adapt);
	CHECK(adapt < bloom);
	for (const FrameGraphPassDesc& pass : graph.passes()) {
		if (pass.name == "tonemap") {
			CHECK(pass.reads.size() == 2u);
		}
		if (pass.name == "exposure.histogram" || pass.name == "exposure.adapt") {
			CHECK(pass.queue == FrameGraphQueue::Compute);
		}
	}

	// The disabled chain has no exposure nodes at all.
	LinearFrameGraph plainGraph;
	plain.buildPlan(plainGraph);
	for (const FrameGraphPassDesc& pass : plainGraph.passes()) {
		CHECK(pass.name.find("exposure") == std::string::npos);
	}

	RenderTargetDescription outputDescription;
	outputDescription.width = 32;
	outputDescription.height = 16;
	outputDescription.depth = false;
	const RenderTarget output = RenderTarget::create(factory, outputDescription);
	GradeSettings grade;
	const std::size_t plainBefore = writeOps(commands).size();
	plain.resolve(grade, output);
	const std::vector<Kld::GfxOp> plainOps = opsSince(commands, plainBefore);
	const std::size_t chainBefore = writeOps(commands).size();
	chain.resolve(grade, output, 0, glm::mat4(1.0f), glm::vec3(0.0f), glm::mat4(1.0f), 0,
		1.0f / 60.0f);
	const std::vector<Kld::GfxOp> chainOps = opsSince(commands, chainBefore);
	CHECK(countOps(chainOps, Kld::Opcode::DispatchCompute)
		== countOps(plainOps, Kld::Opcode::DispatchCompute)
			+ AutoExposurePass::dispatchCount());
	CHECK(countOps(chainOps, Kld::Opcode::BufferBarrier) == 1u);
	// The grading pass binds a live Texture2D at slot 2 (the auto exposure state image).
	const Kld::GfxOp* slot2 = findTextureAt(chainOps, 2);
	REQUIRE(slot2 != nullptr);
	CHECK(slot2->opt.opBindTexture.texture != Kld::HandleId(0));
	CHECK(slot2->opt.opBindTexture.type == Kld::TextureBindingType::Texture2D);

	// The chain hands the 1x1 state image out and records its readback for a HUD readout.
	CHECK(chain.exposureImage() != Kld::HandleId(0));
	CHECK(plain.exposureImage() == Kld::HandleId(0));
	const std::size_t exposureReadbackBefore = writeOps(commands).size();
	chain.recordExposureReadback(commands, dummyImageReadback, nullptr);
	const std::vector<Kld::GfxOp> exposureReadbackOps =
		opsSince(commands, exposureReadbackBefore);
	REQUIRE(countOps(exposureReadbackOps, Kld::Opcode::ReadImage2D) == 1u);
	const Kld::GfxOp* exposureReadback = findOp(exposureReadbackOps, Kld::Opcode::ReadImage2D);
	REQUIRE(exposureReadback != nullptr);
	CHECK(exposureReadback->opt.opReadImage2D.image == chain.exposureImage());
	CHECK(exposureReadback->opt.opReadImage2D.width == 1u);
	CHECK(exposureReadback->opt.opReadImage2D.height == 1u);
	// A chain without auto exposure records nothing.
	const std::size_t plainReadbackBefore = writeOps(commands).size();
	plain.recordExposureReadback(commands, dummyImageReadback, nullptr);
	CHECK(opsSince(commands, plainReadbackBefore).empty());
}
