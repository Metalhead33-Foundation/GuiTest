/**
 * @file TransmissionTests.cpp
 * @brief The bounded screen-space transmission/refraction reference and pass contract.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteTransmission.hpp>
#include <Lotte/Material/LteMaterialSurface.hpp>
#include <Lotte/Material/LteTransmission.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

using namespace Lotte::Material;

TEST_CASE("Refraction bends toward the normal and dispersion splits the IORs",
		  "[transmission][screenspace]")
{
	const glm::vec3 incident = glm::normalize(glm::vec3(0.5f, 0.0f, -0.8660254f));
	const glm::vec3 normal(0.0f, 0.0f, 1.0f);
	const glm::vec3 straight = refractionDirection(incident, normal, 1.0f);
	CHECK(straight.x == Catch::Approx(incident.x));
	CHECK(straight.z == Catch::Approx(incident.z));
	const glm::vec3 bent = refractionDirection(incident, normal, 1.5f);
	CHECK(std::abs(bent.x) < std::abs(incident.x));
	CHECK(glm::length(bent) == Catch::Approx(1.0f).margin(1e-4f));

	const DispersionSample dispersed = dispersionIor(1.5f, 2.5f);
	CHECK(dispersed.red < dispersed.green);
	CHECK(dispersed.green < dispersed.blue);
}

TEST_CASE("The screen-space march hits geometry behind the entry surface", "[transmission][screenspace]")
{
	constexpr std::uint32_t width = 8;
	constexpr std::uint32_t height = 4;
	std::vector<float> depths(std::size_t(width) * height, 0.2f);
	std::vector<glm::vec3> colours(std::size_t(width) * height, glm::vec3(1.0f, 0.0f, 0.0f));
	for (std::size_t index = 0; index < depths.size(); ++index)
		colours[index] = glm::vec3(0.1f * float(index), 0.0f, 0.0f);
	const std::size_t targetIndex = std::size_t(2) * width + 3;
	depths[targetIndex] = 0.7f;
	colours[targetIndex] = glm::vec3(0.0f, 1.0f, 0.0f);
	const RefractionFrame frame { depths, colours, width, height };

	RefractionSettings stepSettings;
	stepSettings.stepLength = 0.1f;
	const RefractionResult hit = marchScreenSpaceRefraction(
		frame, glm::vec2(0.2f, 0.5f), 0.2f, glm::vec2(0.5f, 0.0f), 0.4f, stepSettings);
	REQUIRE(hit.hit);
	CHECK(hit.colour == glm::vec3(0.0f, 1.0f, 0.0f));
	CHECK(hit.travelled > 0.0f);
	CHECK(hit.travelled <= 1.0f);

	// No geometry behind the entry surface: fall back to the unrefracted entry colour.
	const std::vector<float> flatDepths(std::size_t(width) * height, 0.2f);
	const RefractionFrame flat { flatDepths, colours, width, height };
	const RefractionResult miss = marchScreenSpaceRefraction(
		flat, glm::vec2(0.2f, 0.5f), 0.2f, glm::vec2(0.5f, 0.0f), 0.4f, stepSettings);
	CHECK_FALSE(miss.hit);
	CHECK(miss.colour == flat.colourAt(glm::vec2(0.2f, 0.5f)));

	// One step cannot reach a target further than the first sample.
	RefractionSettings oneStep = stepSettings;
	oneStep.maxSteps = 1;
	const RefractionResult limited = marchScreenSpaceRefraction(
		frame, glm::vec2(0.2f, 0.5f), 0.2f, glm::vec2(0.5f, 0.0f), 0.4f, oneStep);
	CHECK_FALSE(limited.hit);

	const glm::vec3 composed = compositeTransmission(glm::vec3(0.25f), glm::vec3(1.0f, 0.5f, 0.0f),
		0.5f, glm::vec3(1.0f, 0.5f, 0.25f));
	CHECK(composed.x == Catch::Approx(0.75f));
	CHECK(composed.y == Catch::Approx(0.375f));
	CHECK(composed.z == Catch::Approx(0.25f));
}

TEST_CASE("The transmission pass records its five inputs and one fullscreen draw",
		  "[transmission][lotte]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::TransmissionPass pass = Lotte::Gfx::TransmissionPass::create(factory);
	REQUIRE(pass.isValid());
	pass.record(1, 2, 3, 4, 5, 6, 7, glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 2.0f),
		Lotte::Gfx::TransmissionSettings {}, 64, 32);
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	std::size_t textures = 0;
	std::size_t samplers = 0;
	std::size_t uniforms = 0;
	std::size_t draws = 0;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindTexture)
			++textures;
		else if (op.opcode == Kld::Opcode::BindSampler)
			++samplers;
		else if (op.opcode == Kld::Opcode::BindUniformBuffer) {
			++uniforms;
			CHECK(op.opt.opBindUniformBuffer.size == 176u);
		} else if (op.opcode == Kld::Opcode::DrawTriangles)
			++draws;
	}
	CHECK(textures == 7u);
	CHECK(samplers == 1u);
	CHECK(uniforms == 1u);
	CHECK(draws == 1u);
}
