/**
 * @file ShadingTests.cpp
 * @brief The surface function's arithmetic, frozen; and the shader that transcribes it.
 *
 * `docs/graphics/RENDERING_ROADMAP.md` §7.2 asks for two things here, and they are the two halves
 * of the same claim:
 *
 * - **The CPU reference, numerically.** Rows with a fixed albedo, normal, light direction and
 *   colour, plus the properties (a white surface under a white light at `N·L = 1` returns `1/pi`, a
 *   back-facing normal returns ambient only, an unlit surface bypasses the lighting).
 * - **The shader, structurally.** Nothing in this suite can *execute* a fragment shader, so "the
 *   reference and the shader agree" cannot be asserted on pixels. What can be asserted is that the
 *   module the build embedded is the reference's transcription: it cross-compiles to GLSL, and the
 *   constants that make the answer what it is - `1/pi` and the exponent on the cosine - are the
 *   ones the reference exposes. Editing one side without the other fails here.
 *
 * The pixel-level agreement is §9's proof 3 (a Sandbox golden image behind an opt-in flag). Until
 * that exists this is a checked shared transcription, which is exactly what the roadmap says it is.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using Lotte::Material::kLambertExponent;
using Lotte::Material::kPiInverse;
using Lotte::Material::LightSet;
using Lotte::Material::SurfaceConstants;
using Lotte::Material::SurfaceInputs;

/// @brief A white light shining along `+z`, with no ambient term.
LightSet whiteLight()
{
	LightSet lights;
	lights.directional.direction = glm::fvec3(0.0f, 0.0f, 1.0f);
	lights.directional.colour = glm::fvec3(1.0f, 1.0f, 1.0f);
	return lights;
}

/// @brief A white surface facing the default light.
SurfaceInputs whiteSurface()
{
	SurfaceInputs surface;
	surface.geometricNormal = glm::fvec3(0.0f, 0.0f, 1.0f);
	return surface;
}

/// @brief One frozen row: the inputs and the radiance they have to produce.
struct Row {
	SurfaceInputs surface; ///< Fragment inputs.
	LightSet lights;       ///< Light set.
	glm::fvec3 expected;   ///< Radiance the reference produced when the row was frozen.
};

/**
 * @brief The frozen rows, eight of them.
 *
 * The numbers are what the reference produced when the row was written down, not a second
 * transcription of the formula: a change to `shade` moves them, and that is the point.
 */
std::vector<Row> frozenRows()
{
	std::vector<Row> rows;

	// 1. A white surface under a white light at N.L = 1: 1/pi, not 1.
	rows.push_back({ whiteSurface(), whiteLight(), glm::fvec3(0.318309873f) });

	// 2. Back-facing: the cosine clamps to zero, so only the ambient term survives.
	{
		SurfaceInputs surface = whiteSurface();
		surface.geometricNormal = glm::fvec3(0.0f, 0.0f, -1.0f);
		LightSet lights = whiteLight();
		lights.ambient = glm::fvec3(0.05f);
		rows.push_back({ surface, lights, glm::fvec3(0.0500000007f) });
	}

	// 3. Unlit bypasses the lighting entirely, light or no light.
	{
		SurfaceInputs surface = whiteSurface();
		surface.albedo = glm::fvec3(0.25f, 0.5f, 0.75f);
		surface.unlit = true;
		rows.push_back({ surface, whiteLight(), glm::fvec3(0.25f, 0.5f, 0.75f) });
	}

	// 4. 45 degrees of incidence: cos(45) / pi.
	{
		LightSet lights = whiteLight();
		lights.directional.direction = glm::fvec3(1.0f, 0.0f, 1.0f);
		rows.push_back({ whiteSurface(), lights, glm::fvec3(0.22507906f) });
	}

	// 5. A coloured albedo under a coloured light.
	{
		SurfaceInputs surface = whiteSurface();
		surface.albedo = glm::fvec3(0.5f, 0.25f, 0.125f);
		LightSet lights = whiteLight();
		lights.directional.colour = glm::fvec3(1.0f, 0.5f, 0.25f);
		rows.push_back(
			{ surface, lights, glm::fvec3(0.159154937f, 0.0397887342f, 0.00994718354f) });
	}

	// 6. Direct plus ambient, added inside the bracket rather than after the albedo.
	{
		SurfaceInputs surface = whiteSurface();
		surface.albedo = glm::fvec3(0.8f);
		LightSet lights = whiteLight();
		lights.directional.colour = glm::fvec3(0.6f);
		lights.ambient = glm::fvec3(0.1f);
		rows.push_back({ surface, lights, glm::fvec3(0.232788756f) });
	}

	// 7. Ambient only, and a coloured one, so a channel swap cannot hide.
	{
		SurfaceInputs surface = whiteSurface();
		surface.geometricNormal = glm::fvec3(0.0f, 0.0f, -1.0f);
		LightSet lights = whiteLight();
		lights.ambient = glm::fvec3(0.2f, 0.1f, 0.05f);
		rows.push_back({ surface, lights,
						 glm::fvec3(0.200000003f, 0.100000001f, 0.0500000007f) });
	}

	// 8. An unnormalized normal and light direction give the same answer as unit vectors.
	{
		SurfaceInputs surface = whiteSurface();
		surface.geometricNormal = glm::fvec3(0.0f, 0.0f, 2.0f);
		LightSet lights = whiteLight();
		lights.directional.direction = glm::fvec3(0.0f, 0.0f, 3.0f);
		rows.push_back({ surface, lights, glm::fvec3(0.318309873f) });
	}
	return rows;
}

/// @brief Every decimal literal in @p source, parsed as a double.
std::vector<double> literals(const std::string& source)
{
	std::vector<double> values;
	for (std::size_t at = 0; at < source.size(); ++at) {
		if (!std::isdigit(static_cast<unsigned char>(source[at])))
			continue;
		if (at > 0) {
			// Skip an identifier's trailing digits (`COLOR0`) and a literal already consumed.
			const char previous = source[at - 1];
			if (std::isalnum(static_cast<unsigned char>(previous)) || previous == '_'
				|| previous == '.')
				continue;
		}
		char* end = nullptr;
		const double value = std::strtod(source.c_str() + at, &end);
		if (end == source.c_str() + at)
			continue;
		const std::size_t length = static_cast<std::size_t>(end - (source.c_str() + at));
		const std::string token(source.c_str() + at, length);
		if (token.find('.') != std::string::npos)
			values.push_back(value);
		at = static_cast<std::size_t>(end - source.c_str()) - 1;
	}
	return values;
}

/// @brief True when @p source contains a literal equal to @p value within a relative tolerance.
bool containsConstant(const std::string& source, double value)
{
	for (const double literal : literals(source)) {
		const double scale = std::max(std::abs(value), 1e-20);
		if (std::abs(literal - value) <= 1e-6 * scale)
			return true;
	}
	return false;
}

/// @brief The last argument of the first `pow(...)` call in @p source, trimmed.
std::string powExponent(const std::string& source)
{
	const std::string call = "pow(";
	const std::size_t open = source.find(call);
	if (open == std::string::npos)
		return {};
	int depth = 1;
	std::size_t lastComma = std::string::npos;
	std::size_t at = open + call.size();
	for (; at < source.size() && depth > 0; ++at) {
		if (source[at] == '(')
			++depth;
		else if (source[at] == ')')
			--depth;
		else if (source[at] == ',' && depth == 1)
			lastComma = at;
	}
	if (depth != 0 || lastComma == std::string::npos)
		return {};
	std::string argument = source.substr(lastComma + 1, (at - 1) - (lastComma + 1));
	const std::size_t first = argument.find_first_not_of(" \t\r\n");
	if (first == std::string::npos)
		return {};
	const std::size_t last = argument.find_last_not_of(" \t\r\n");
	return argument.substr(first, last - first + 1);
}

} // namespace

TEST_CASE("Lambert's reference returns 1/pi for a white surface at normal incidence",
		  "[shading][lotte]")
{
	const glm::fvec3 radiance = Lotte::Material::shade(whiteSurface(), whiteLight());
	CHECK(radiance.x == Catch::Approx(kPiInverse).epsilon(1e-6));
	CHECK(radiance.y == Catch::Approx(kPiInverse).epsilon(1e-6));
	CHECK(radiance.z == Catch::Approx(kPiInverse).epsilon(1e-6));
	// A Lambertian BRDF is albedo/pi, so the answer is a third of the light, never the light itself.
	CHECK(radiance.x < 1.0f);
}

TEST_CASE("The reference's frozen rows keep their radiance", "[shading][lotte]")
{
	const std::vector<Row> rows = frozenRows();
	REQUIRE(rows.size() == 8);
	for (std::size_t index = 0; index < rows.size(); ++index) {
		CAPTURE(index);
		const glm::fvec3 radiance =
			Lotte::Material::shade(rows[index].surface, rows[index].lights);
		CHECK(radiance.x == Catch::Approx(rows[index].expected.x).margin(1e-6f));
		CHECK(radiance.y == Catch::Approx(rows[index].expected.y).margin(1e-6f));
		CHECK(radiance.z == Catch::Approx(rows[index].expected.z).margin(1e-6f));
	}
}

TEST_CASE("Doubling the light doubles the direct term", "[shading][lotte]")
{
	SurfaceInputs surface = whiteSurface();
	surface.albedo = glm::fvec3(0.4f, 0.5f, 0.6f);
	LightSet lights = whiteLight();
	lights.directional.direction = glm::fvec3(0.0f, 1.0f, 1.0f);

	const glm::fvec3 once = Lotte::Material::shade(surface, lights);
	lights.directional.colour *= 2.0f;
	const glm::fvec3 twice = Lotte::Material::shade(surface, lights);
	CHECK(twice.x == Catch::Approx(once.x * 2.0f).epsilon(1e-6));
	CHECK(twice.y == Catch::Approx(once.y * 2.0f).epsilon(1e-6));
	CHECK(twice.z == Catch::Approx(once.z * 2.0f).epsilon(1e-6));
}

TEST_CASE("Unlit bypasses the light set completely", "[shading][lotte]")
{
	SurfaceInputs surface = whiteSurface();
	surface.albedo = glm::fvec3(0.25f, 0.5f, 0.75f);
	surface.unlit = true;
	LightSet lights = whiteLight();
	lights.ambient = glm::fvec3(10.0f);
	lights.directional.colour = glm::fvec3(0.0f);

	const glm::fvec3 radiance = Lotte::Material::shade(surface, lights);
	CHECK(radiance.x == Catch::Approx(0.25f));
	CHECK(radiance.y == Catch::Approx(0.5f));
	CHECK(radiance.z == Catch::Approx(0.75f));
}

TEST_CASE("SurfaceConstants builds the reference inputs the shader builds", "[shading][lotte]")
{
	SurfaceConstants surface;
	surface.baseColour = glm::fvec4(0.5f, 0.25f, 1.0f, 0.75f);
	const auto inputs =
		surface.inputs(glm::fvec3(1.0f, 2.0f, 3.0f), glm::fvec3(0.0f, 1.0f, 0.0f),
					   glm::fvec3(0.5f, 0.5f, 0.5f));
	CHECK(inputs.worldPosition == glm::fvec3(1.0f, 2.0f, 3.0f));
	CHECK(inputs.geometricNormal == glm::fvec3(0.0f, 1.0f, 0.0f));
	CHECK(inputs.albedo.x == Catch::Approx(0.25f));
	CHECK(inputs.albedo.y == Catch::Approx(0.125f));
	CHECK(inputs.albedo.z == Catch::Approx(0.5f));
	CHECK_FALSE(inputs.unlit);

	surface.flags.x = SurfaceConstants::UnlitFlag;
	CHECK(surface.inputs(glm::fvec3(0.0f), glm::fvec3(0.0f, 1.0f, 0.0f)).unlit);
}

TEST_CASE("The embedded Lambert shader carries the reference's constants", "[shading][shader]")
{
	// The module is in the library, not in a test asset, so exactly one transcription exists and it
	// is the one that ships. `[shader][embedded]` validates it as Vulkan SPIR-V 1.0 as well.
	const Lotte::Gfx::EmbeddedShader& shader = Lotte::Gfx::embeddedShader("lambert.frag");
	REQUIRE(shader.stage == Kld::ShaderStage::Fragment);
	const std::string glsl = GL::spirvToGlsl(shader.descriptor());
	REQUIRE(glsl.find("void main") != std::string::npos);
	INFO(glsl);

	// 1/pi, the number that turns "albedo" into "albedo/pi".
	CHECK(containsConstant(glsl, kPiInverse));
	// The exponent on the clamped cosine: Lambert is 1, and raising it is a change to both sides.
	const std::string exponent = powExponent(glsl);
	REQUIRE_FALSE(exponent.empty());
	CHECK(std::strtod(exponent.c_str(), nullptr) == Catch::Approx(kLambertExponent));
	// The interpolated normal is normalized per fragment, which is what the reference assumes.
	CHECK(glsl.find("normalize(") != std::string::npos);

	// The vertex stage is where the camera's matrix is applied, so the block has to reach it.
	const std::string vertex =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("lambert.vert").descriptor());
	CHECK(vertex.find("viewProjection") != std::string::npos);
	CHECK(vertex.find("gl_Position") != std::string::npos);
}
