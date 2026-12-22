/**
 * @file GodRaysTests.cpp
 * @brief CPU reference tests for the screen-space light-shaft pass.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteGodRays.hpp>

namespace {

glm::fvec3 brightAtLight(const glm::fvec2& position)
{
	const float d = glm::length(position - glm::fvec2(0.5f, 0.5f));
	return d < 0.12f ? glm::fvec3(4.0f, 3.0f, 2.0f) : glm::fvec3(0.02f);
}

} // namespace

TEST_CASE("God rays converge toward the light and honour decay", "[godrays]")
{
	Lotte::Gfx::GodRaySettings settings;
	settings.enabled = true;
	settings.lightUv = glm::fvec2(0.5f, 0.5f);
	settings.samples = 32;
	settings.threshold = 1.0f;
	settings.decay = 1.0f;
	settings.weight = 1.0f;
	settings.intensity = 1.0f;
	const glm::vec3 far = Lotte::Gfx::sampleGodRay(brightAtLight,
		glm::fvec2(0.1f, 0.1f), settings);
	const glm::vec3 nearLight = Lotte::Gfx::sampleGodRay(brightAtLight,
		glm::fvec2(0.48f, 0.48f), settings);
	CHECK(nearLight.x > far.x);
	CHECK(far.x > 0.0f);

	settings.decay = 0.5f;
	const glm::vec3 decayed = Lotte::Gfx::sampleGodRay(brightAtLight,
		glm::fvec2(0.1f, 0.1f), settings);
	CHECK(decayed.x < far.x);

	settings.intensity = 0.0f;
	CHECK(Lotte::Gfx::sampleGodRay(brightAtLight, glm::fvec2(0.1f, 0.1f), settings)
		== glm::fvec3(0.0f));
	settings.intensity = 1.0f;
	settings.threshold = 100.0f;
	CHECK(Lotte::Gfx::sampleGodRay(brightAtLight, glm::fvec2(0.1f, 0.1f), settings)
		== glm::fvec3(0.0f));
}

TEST_CASE("God rays add linearly to the scene and fade outside the light radius", "[godrays]")
{
	Lotte::Gfx::GodRaySettings settings;
	settings.enabled = true;
	settings.lightUv = glm::fvec2(0.5f, 0.5f);
	settings.samples = 16;
	settings.threshold = 0.5f;
	settings.weight = 0.5f;
	settings.lightRadius = 0.25f;
	const auto sample = [](const glm::fvec2&) { return glm::fvec3(2.0f); };
	const glm::vec3 pixel = Lotte::Gfx::godRayPixel(sample, glm::fvec2(0.5f, 0.5f), settings);
	CHECK(pixel.x > 2.0f);
	const glm::vec3 outside = Lotte::Gfx::sampleGodRay(sample, glm::fvec2(0.99f, 0.99f),
		settings);
	CHECK(outside == glm::fvec3(0.0f));
	CHECK(Lotte::Gfx::godRayDecayWeight(0, 0.5f) == Catch::Approx(1.0f));
	CHECK(Lotte::Gfx::godRayDecayWeight(2, 0.5f) == Catch::Approx(0.25f));
}

TEST_CASE("God rays pass records one radial composite dispatch", "[godrays][postchain]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::GodRaySettings settings;
	settings.enabled = true;
	settings.lightUv = glm::fvec2(0.75f, 0.8f);
	Lotte::Gfx::GodRaysPass pass = Lotte::Gfx::GodRaysPass::create(factory, 32, 16, settings);
	REQUIRE(pass.isValid());
	CHECK(pass.resultTarget().width() == 32);
	CHECK(pass.resultTarget().height() == 16);
	CHECK(pass.sampleCount() == 32u);
	pass.setSettings(settings);
	pass.record(42u);
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	std::size_t dispatches = 0;
	std::size_t images = 0;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::DispatchCompute) {
			++dispatches;
		}
		if (op.opcode == Kld::Opcode::BindStorageImage) {
			++images;
		}
	}
	CHECK(dispatches == 1u);
	CHECK(images == 1u);
	CHECK_THROWS(Lotte::Gfx::GodRaysPass().record(1u));
}
