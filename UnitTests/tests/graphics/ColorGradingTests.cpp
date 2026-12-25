/**
 * @file ColorGradingTests.cpp
 * @brief The tonemap/CLUT composite: its CPU reference and the commands it records.
 *
 * The shader itself cannot be executed here (the suite has no device), so the look is asserted
 * through `GradeSettings::shade` - the same arithmetic, term for term - and the pass is asserted
 * through the recorded `GfxOp` batch, the way `MeshUploadTests` and `RenderTargetTests` do it.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteColorGrading.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <vector>

using Lotte::Gfx::GradeSettings;
using Lotte::Gfx::ToneMap;

namespace {

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

const Kld::GfxOp* findOp(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	const auto found = std::find_if(ops.begin(), ops.end(),
									[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; });
	return found == ops.end() ? nullptr : &*found;
}

} // namespace

TEST_CASE("Exposure scales, and the identity grade changes nothing else", "[grading][gfx]")
{
	GradeSettings settings;
	settings.outputSrgb = false;
	settings.exposure = 2.0f;
	CHECK(settings.shade(glm::fvec3(0.25f, 0.1f, 0.0f)).x == Catch::Approx(0.5f));
	CHECK(settings.shade(glm::fvec3(0.25f, 0.1f, 0.0f)).y == Catch::Approx(0.2f));
	// The result is display-referred, so it cannot leave [0, 1].
	CHECK(settings.shade(glm::fvec3(4.0f)).x == Catch::Approx(1.0f));

	GradeSettings neutral;
	neutral.outputSrgb = false;
	CHECK(neutral.shade(glm::fvec3(0.3f, 0.6f, 0.9f)).x == Catch::Approx(0.3f));
	CHECK(neutral.shade(glm::fvec3(0.3f, 0.6f, 0.9f)).z == Catch::Approx(0.9f));
}

TEST_CASE("Each tonemap curve compresses the highlights", "[grading][gfx]")
{
	for (const ToneMap curve : { ToneMap::Reinhard, ToneMap::Aces, ToneMap::Hable }) {
		GradeSettings settings;
		settings.outputSrgb = false;
		settings.toneMap = curve;
		CAPTURE(static_cast<int>(curve));
		const glm::fvec3 black = settings.shade(glm::fvec3(0.0f));
		const glm::fvec3 mid = settings.shade(glm::fvec3(0.5f));
		const glm::fvec3 bright = settings.shade(glm::fvec3(10.0f));
		CHECK(black.x == Catch::Approx(0.0f).margin(1e-5f));
		CHECK(mid.x > 0.0f);
		// ACES lifts a 0.5 midtone slightly, so only monotonicity is asserted for every curve.
		CHECK(bright.x > mid.x); // and stay monotonic
		CHECK(bright.x <= 1.0f); // inside the display range
	}
	// Reinhard has a closed form, so one point can be pinned exactly.
	GradeSettings reinhard;
	reinhard.outputSrgb = false;
	reinhard.toneMap = ToneMap::Reinhard;
	CHECK(reinhard.shade(glm::fvec3(1.0f)).x == Catch::Approx(0.5f));
}

TEST_CASE("Uchimura keeps middle grey, rolls a toe and approaches white", "[grading][gfx]")
{
	// The curve's published parameters (P 1, a 1, m 0.22, l 0.4, c 1.33, b 0): the linear
	// section starts at middle grey 0.22 and the shoulder's asymptote is 1.
	GradeSettings settings;
	settings.outputSrgb = false;
	settings.toneMap = ToneMap::Uchimura;
	CHECK(settings.shade(glm::fvec3(0.0f)).x == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(settings.shade(glm::fvec3(0.22f)).x == Catch::Approx(0.22f).margin(1e-4f));
	// The linear section is the identity (a = 1) between middle grey and the shoulder's start.
	CHECK(settings.shade(glm::fvec3(0.5f)).x == Catch::Approx(0.5f).margin(1e-4f));
	// A toe below middle grey (a 0.11 value lands at 0.099) and a shoulder above 0.532 (f(1) =
	// 0.828), approaching 1 from below rather than clamping to it.
	CHECK(settings.shade(glm::fvec3(0.11f)).x == Catch::Approx(0.09875f).margin(2e-3f));
	CHECK(settings.shade(glm::fvec3(0.11f)).x < 0.11f);
	CHECK(settings.shade(glm::fvec3(1.0f)).x == Catch::Approx(0.8278f).margin(2e-3f));
	CHECK(settings.shade(glm::fvec3(100.0f)).x == Catch::Approx(1.0f).margin(1e-3f));
	// Monotone across the range, and the curve is per channel so a grey stays grey.
	float previous = 0.0f;
	for (const float value : { 0.05f, 0.22f, 0.5f, 1.0f, 4.0f }) {
		const float mapped = settings.shade(glm::fvec3(value)).x;
		CHECK(mapped > previous);
		previous = mapped;
	}
	// Beyond that the float rounds to the asymptote, never past it.
	CHECK(settings.shade(glm::fvec3(64.0f)).x >= previous);
	const glm::fvec3 grey = settings.shade(glm::fvec3(0.6f));
	CHECK(grey.x == Catch::Approx(grey.y));
	CHECK(grey.y == Catch::Approx(grey.z));
}

TEST_CASE("The LUT fetch blends by strength and bypasses cleanly", "[grading][gfx]")
{
	// An identity cube: at full strength it reproduces the input at the lattice points.
	const Euph::Media::Image::Clut table = Euph::Media::Image::Clut::identity(4);
	REQUIRE(table.valid());

	GradeSettings full;
	full.outputSrgb = false;
	full.lutEnabled = true;
	full.lutStrength = 1.0f;
	const glm::fvec3 graded = full.shade(glm::fvec3(0.0f, 0.0f, 0.0f), &table);
	CHECK(graded.x == Catch::Approx(0.0f).margin(1e-5f));
	const glm::fvec3 white = full.shade(glm::fvec3(1.0f, 1.0f, 1.0f), &table);
	CHECK(white.z == Catch::Approx(1.0f).margin(1e-5f));

	GradeSettings bypass;
	bypass.outputSrgb = false;
	bypass.lutEnabled = true;
	bypass.lutStrength = 0.0f;
	CHECK(bypass.shade(glm::fvec3(0.25f, 0.5f, 0.75f), &table).z == Catch::Approx(0.75f));

	// Disabled means disabled, even with a table in hand.
	GradeSettings disabled;
	disabled.outputSrgb = false;
	CHECK(disabled.shade(glm::fvec3(0.25f, 0.5f, 0.75f), &table).y == Catch::Approx(0.5f));
}

TEST_CASE("The pass records a two-texture compute pipeline and its dispatch",
		  "[grading][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::ColorGradingPass pass = Lotte::Gfx::ColorGradingPass::create(factory);
	REQUIRE(pass.isValid());

	const std::vector<Kld::GfxOp> creation = writeOps(commands);
	const Kld::GfxOp* pipeline = findOp(creation, Kld::Opcode::CreateComputePipeline);
	REQUIRE(pipeline != nullptr);
	const Kld::PipelineBindingLayout* layout = pipeline->opt.opCreateComputePipeline.bindingLayout;
	REQUIRE(layout != nullptr);
	REQUIRE(layout->sampledTextureCount == 3);
	REQUIRE(layout->sampledTextures != nullptr);
	CHECK(layout->sampledTextures[0].type == Kld::TextureBindingType::Texture2D);
	CHECK(layout->sampledTextures[1].type == Kld::TextureBindingType::Texture3D);
	CHECK(layout->sampledTextures[2].type == Kld::TextureBindingType::Texture2D);
	CHECK(layout->samplerCount == 1);
	CHECK(layout->uniformBufferCount == 1);
	CHECK(layout->storageImageCount == 1);
	CHECK(findOp(creation, Kld::Opcode::CreateSampler) != nullptr);

	// One frame: the scene at slot 0, the LUT at slot 1, one sampler, the block, one storage
	// image and a 2 x 2 dispatch grid for the 16 x 16 destination.
	// Recording goes through the pass's own factory, so the commands land in `commands`.
	GradeSettings settings;
	settings.outputSrgb = false;
	settings.toneMap = ToneMap::Aces;
	pass.record(Kld::HandleId(42), settings, Kld::HandleId(43), 16, 16);
	const std::vector<Kld::GfxOp> recorded = writeOps(commands);

	const Kld::GfxOp* pipelineBind = findOp(recorded, Kld::Opcode::BindComputePipeline);
	REQUIRE(pipelineBind != nullptr);
	CHECK(pipelineBind->opt.opBindComputePipeline.id == pass.pipeline());
	CHECK(findOp(recorded, Kld::Opcode::BindSampler) != nullptr);
	CHECK(findOp(recorded, Kld::Opcode::BindUniformBuffer) != nullptr);
	const Kld::GfxOp* dispatch = findOp(recorded, Kld::Opcode::DispatchCompute);
	REQUIRE(dispatch != nullptr);
	CHECK(dispatch->opt.opDispatchCompute.groupCountX == 2u);
	CHECK(dispatch->opt.opDispatchCompute.groupCountY == 2u);
	CHECK(dispatch->opt.opDispatchCompute.groupCountZ == 1u);
	CHECK(findOp(recorded, Kld::Opcode::BindStorageImage) != nullptr);
	CHECK(findOp(recorded, Kld::Opcode::ImageBarrier) != nullptr);

	// Slot 0 is the scene; slot 1 is always a 3D texture, even without a table; slot 2 is the
	// 1x1 exposure image, which falls back to a neutral one when no auto exposure is supplied.
	const auto countTextures = [&recorded](Kld::TextureBindingType type) {
		return std::count_if(recorded.begin(), recorded.end(), [type](const Kld::GfxOp& op) {
			return op.opcode == Kld::Opcode::BindTexture && op.opt.opBindTexture.type == type;
		});
	};
	CHECK(countTextures(Kld::TextureBindingType::Texture2D) == 2);
	CHECK(countTextures(Kld::TextureBindingType::Texture3D) == 1);
}

TEST_CASE("The composite applies the sRGB output transform by default", "[grading][gfx]")
{
	GradeSettings settings;
	CHECK(settings.outputSrgb);
	const glm::fvec3 linear(0.5f, 0.25f, 0.0f);
	const glm::fvec3 expected = Lotte::Material::linearToSrgb(linear);
	const glm::fvec3 actual = settings.shade(linear);
	CHECK(actual.x == Catch::Approx(expected.x).margin(1e-5f));
	CHECK(actual.y == Catch::Approx(expected.y).margin(1e-5f));
	CHECK(actual.z == Catch::Approx(expected.z).margin(1e-5f));
	CHECK(actual.x > linear.x); // the transfer curve lifts a midtone
}

TEST_CASE("Ordered dithering moves the low byte by pixel and can be disabled", "[grading][dither]")
{
	GradeSettings settings;
	settings.outputSrgb = false;
	settings.toneMap = ToneMap::None;
	const glm::fvec3 colour(0.25f, 0.5f, 0.75f);
	// The top-left table entry is zero, so the origin leaves the colour unchanged.
	CHECK(settings.shade(colour, nullptr, glm::ivec2(0, 0)) == colour);
	// Row 0 / column 1 is +8/2047; the wrap-around pixel is the same table cell.
	const glm::fvec3 shifted = settings.shade(colour, nullptr, glm::ivec2(1, 0));
	CHECK(shifted.x == Catch::Approx(colour.x + 8.0f / 2047.0f));
	CHECK(settings.shade(colour, nullptr, glm::ivec2(5, 4)) == shifted);
	// A negative cell lowers the output instead of rounding it up.
	CHECK(settings.shade(colour, nullptr, glm::ivec2(2, 0)).x < colour.x);

	settings.dither = false;
	CHECK(settings.shade(colour, nullptr, glm::ivec2(1, 0)) == colour);
}

TEST_CASE("Blue-noise dither is deterministic and can be selected independently",
		  "[grading][dither]")
{
	GradeSettings settings;
	settings.outputSrgb = false;
	settings.toneMap = ToneMap::None;
	settings.ditherMode = Lotte::Gfx::DitherMode::BlueNoise;
	const glm::fvec3 colour(0.25f, 0.5f, 0.75f);
	const glm::fvec3 first = settings.shade(colour, nullptr, glm::ivec2(3, 7));
	CHECK(settings.shade(colour, nullptr, glm::ivec2(3, 7)) == first);
	CHECK(first.x == Catch::Approx(colour.x).margin(0.5f / 255.0f + 1e-6f));
	// Another pixel gets another threshold, and Off overrides the master switch.
	CHECK(settings.shade(colour, nullptr, glm::ivec2(4, 7)) != first);
	settings.ditherMode = Lotte::Gfx::DitherMode::Off;
	CHECK(settings.shade(colour, nullptr, glm::ivec2(3, 7)) == colour);
}

TEST_CASE("The dither step follows the output depth: ten bits quarter the offset",
	  "[grading][dither]")
{
	GradeSettings eight;
	eight.outputSrgb = false;
	eight.toneMap = ToneMap::None;
	GradeSettings ten = eight;
	ten.ditherDepth = Lotte::Gfx::DitherDepth::TenBit;
	const glm::fvec3 colour(0.25f, 0.5f, 0.75f);

	// The +8 table cell: 8/2047 on an 8-bit target, 8/8191 on a 10-bit one - the quarter step.
	const glm::fvec3 eightShift = eight.shade(colour, nullptr, glm::ivec2(1, 0));
	const glm::fvec3 tenShift = ten.shade(colour, nullptr, glm::ivec2(1, 0));
	CHECK(eightShift.x - colour.x == Catch::Approx(8.0f / 2047.0f));
	CHECK(tenShift.x - colour.x == Catch::Approx(8.0f / 8191.0f));
	CHECK(tenShift.x - colour.x == Catch::Approx((eightShift.x - colour.x) / 4.0f).margin(1e-6f));

	// Blue noise: the offset spacing is the 10-bit LSB (1/1023) instead of the 8-bit one (1/255),
	// so the same threshold moves the colour by 255/1023 of the amount.
	eight.ditherMode = Lotte::Gfx::DitherMode::BlueNoise;
	ten.ditherMode = Lotte::Gfx::DitherMode::BlueNoise;
	const float eightNoise = eight.shade(colour, nullptr, glm::ivec2(3, 7)).x - colour.x;
	const float tenNoise = ten.shade(colour, nullptr, glm::ivec2(3, 7)).x - colour.x;
	CHECK(std::abs(eightNoise) <= 0.5f / 255.0f + 1e-6f);
	CHECK(std::abs(tenNoise) <= 0.5f / 1023.0f + 1e-6f);
	CHECK(tenNoise == Catch::Approx(eightNoise * 255.0f / 1023.0f).margin(1e-7f));

	// With dithering off both depths return the same colour.
	eight.dither = false;
	ten.dither = false;
	CHECK(eight.shade(colour, nullptr, glm::ivec2(1, 0))
		== ten.shade(colour, nullptr, glm::ivec2(1, 0)));
}

TEST_CASE("Film grain is luminance-scaled, animated and disabled at zero", "[grading][grain]")
{
	GradeSettings settings;
	settings.outputSrgb = false;
	settings.toneMap = ToneMap::None;
	settings.dither = false;
	settings.grain = 0.08f;
	const glm::fvec3 dark(0.1f);
	const glm::fvec3 white(1.0f);
	// Highlights get no grain; dark pixels get the full amplitude.
	CHECK(settings.shade(white, nullptr, glm::ivec2(7, 3), 0) == white);
	const glm::fvec3 first = settings.shade(dark, nullptr, glm::ivec2(7, 3), 0);
	const glm::fvec3 next = settings.shade(dark, nullptr, glm::ivec2(7, 3), 1);
	CHECK(first != next);
	const glm::fvec3 delta = first - dark;
	CHECK(std::max(std::abs(delta.x), std::max(std::abs(delta.y), std::abs(delta.z)))
		  <= settings.grain + 1e-5f);
	settings.grain = 0.0f;
	CHECK(settings.shade(dark, nullptr, glm::ivec2(7, 3), 0) == dark);
}
