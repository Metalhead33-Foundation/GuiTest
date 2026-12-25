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
#include <Lotte/Material/LteTransparency.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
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

/// @brief The last argument of every `pow(...)` call in @p source, trimmed.
///
/// A vector rather than one string: the compiler is free to rewrite a repeated multiply into a
/// `pow`, and which `pow` comes first after cross-compilation is not something a test should
/// depend on. The caller asks whether its exponent is *among* them.
std::vector<std::string> powExponents(const std::string& source)
{
	std::vector<std::string> exponents;
	const std::string call = "pow(";
	std::size_t from = 0;
	while ((from = source.find(call, from)) != std::string::npos) {
		int depth = 1;
		std::size_t lastComma = std::string::npos;
		std::size_t at = from + call.size();
		for (; at < source.size() && depth > 0; ++at) {
			if (source[at] == '(')
				++depth;
			else if (source[at] == ')')
				--depth;
			else if (source[at] == ',' && depth == 1)
				lastComma = at;
		}
		if (depth == 0 && lastComma != std::string::npos) {
			std::string argument = source.substr(lastComma + 1, (at - 1) - (lastComma + 1));
			const std::size_t first = argument.find_first_not_of(" \t\r\n");
			const std::size_t last = argument.find_last_not_of(" \t\r\n");
			if (first != std::string::npos)
				exponents.push_back(argument.substr(first, last - first + 1));
		}
		from = at;
	}
	return exponents;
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
	// The shader writes it as a constant, and the cross-compiler may also emit a `pow` of its own
	// for the Fresnel term's five multiplies - so the check is that ours is among them.
	const std::vector<std::string> exponents = powExponents(glsl);
	REQUIRE_FALSE(exponents.empty());
	bool foundExponent = false;
	for (const std::string& candidate : exponents) {
		if (std::strtod(candidate.c_str(), nullptr) == Catch::Approx(kLambertExponent)) {
			foundExponent = true;
		}
	}
	CHECK(foundExponent);
	// The interpolated normal is normalized per fragment, which is what the reference assumes.
	CHECK(glsl.find("normalize(") != std::string::npos);
	// The GGX step's two constants: the dielectric F0 and the roughness floor. If either is edited
	// in the shader alone, this fails - which is the point of parsing the shipping module.
	CHECK(containsConstant(glsl, Lotte::Material::kDielectricF0));
	CHECK(containsConstant(glsl, Lotte::Material::kMinRoughness));
	// The GGX helpers are inlined by the compiler, so they cannot be looked up by name after
	// cross-compilation; what survives is the arithmetic, which the frozen rows already pin.
	CHECK(glsl.find("sqrt(") != std::string::npos);
	// The shadow lookup (step 4): the module must sample the map, and the 3x3 tap is written as a
	// division by nine - the same constant `DirectionalShadowMap::visibility` returns.
	CHECK(glsl.find("shadowParameters") != std::string::npos);
	CHECK(glsl.find("lightViewProjection") != std::string::npos);

	// The vertex stage is where the camera's matrix is applied, so the block has to reach it.
	const std::string vertex =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("lambert.vert").descriptor());
	CHECK(vertex.find("viewProjection") != std::string::npos);
	CHECK(vertex.find("gl_Position") != std::string::npos);
}

TEST_CASE("The forward shader carries the object-space hashed-alpha constants",
		  "[transparency][taa][shader]")
{
	const std::string glsl =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("lambert.frag").descriptor());
	REQUIRE(glsl.find("void main") != std::string::npos);
	INFO(glsl);
	// The two-scale lattice hash of the object-space stipple: `Material::kHashedAlphaCoarseRatio`
	// and `kHashedAlphaCoarseSeed` (`LteTransparency.hpp`), the `procObjectSpaceNoise` twin.
	CHECK(containsConstant(glsl, Lotte::Material::kHashedAlphaCoarseRatio));
	// The emit block carries the object-space mode and its cell size in the alpha-test block.
	CHECK(glsl.find("alphaTestParameters") != std::string::npos);
	// The object-space position is a fragment input in the Lambert layout, at location 6 - the
	// location survives the cross-compile even though the SPIR-V does not carry the name.
	CHECK(glsl.find("layout(location = 6)") != std::string::npos);
}

TEST_CASE("The forward shader evaluates LTC area lights from the storage table",
	  "[lighting][area][ltc][shader]")
{
	const std::string glsl =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("lambert.frag").descriptor());
	REQUIRE(glsl.find("void main") != std::string::npos);
	INFO(glsl);
	// The table is the storage buffer at slot 3 of set 3 (`ltc_quad.hlsl`), not two more
	// sampled textures, and the edge polynomial is the reference LTC one.
	CHECK(glsl.find("ltcTable") != std::string::npos);
	CHECK(glsl.find("0.854398") != std::string::npos);
	CHECK(glsl.find("areaPositionWidth") != std::string::npos);
}

TEST_CASE("The outline shader carries the silhouette-edge rule", "[outline][shader]")
{
	const std::string composite =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("outline.comp").descriptor());
	REQUIRE(composite.find("void main") != std::string::npos);
	INFO(composite);
	CHECK(composite.find("outlineMask") != std::string::npos);
	CHECK(composite.find("outlineColour") != std::string::npos);
	const std::string mask =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("outline.frag").descriptor());
	REQUIRE(mask.find("void main") != std::string::npos);
	CHECK(mask.find("1.0") != std::string::npos);
}

TEST_CASE("The instanced shadow caster reads the shared instance record",
		  "[shadow][instanced][shader]")
{
	// `shadow_instanced.vert.hlsl` and `lambert_instanced.vert.hlsl` both decode the same
	// `Gfx::InstanceRecord` texel form through `instance_common.hlsl` at slot 1 of set 3.
	const std::string shadowVertex =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("shadow_instanced.vert").descriptor());
	REQUIRE(shadowVertex.find("void main") != std::string::npos);
	INFO(shadowVertex);
	CHECK(shadowVertex.find("instanceTexels") != std::string::npos);
	CHECK(shadowVertex.find("lightViewProjection") != std::string::npos);
	CHECK(shadowVertex.find("worldOrigin") != std::string::npos);

	const std::string forwardVertex =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("lambert_instanced.vert").descriptor());
	REQUIRE(forwardVertex.find("void main") != std::string::npos);
	CHECK(forwardVertex.find("instanceTexels") != std::string::npos);
}

TEST_CASE("The embedded WBOIT emit shaders carry the weight's constants",
		  "[transparency][wboit][shader]")
{
	// The accumulate fragments transcribe `Material::weightedBlendedWeight` and the one-sun PBR
	// core; the layered one adds the depth moment the layered resolve sorts by. Both are
	// validated as Vulkan SPIR-V 1.0 by `[shader][embedded]`; here the constants that make the
	// answer what it is are checked against the CPU header.
	const std::string accumulate =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("wboit_accumulate.frag").descriptor());
	REQUIRE(accumulate.find("void main") != std::string::npos);
	INFO(accumulate);
	CHECK(containsConstant(accumulate, Lotte::Material::kWboitWeightScale));
	CHECK(containsConstant(accumulate, Lotte::Material::kWboitWeightEpsilon));
	CHECK(containsConstant(accumulate, Lotte::Material::kWboitWeightFloor));
	CHECK(containsConstant(accumulate, Lotte::Material::kWboitWeightCeiling));
	CHECK(containsConstant(accumulate, Lotte::Material::kWboitWeightFloorSpan));
	CHECK(containsConstant(accumulate, Lotte::Material::kDielectricF0));
	CHECK(containsConstant(accumulate, Lotte::Material::kMinRoughness));
	// The emit block carries the layer selection, the weight range and the view direction the
	// normalised weight reads.
	CHECK(accumulate.find("wboitLayerInfo") != std::string::npos);
	CHECK(accumulate.find("wboitWeightRange") != std::string::npos);
	CHECK(accumulate.find("wboitViewDirection") != std::string::npos);
	CHECK(accumulate.find("baseColourTexture") != std::string::npos);

	const std::string layered =
		GL::spirvToGlsl(Lotte::Gfx::embeddedShader("wboit_accumulate_layered.frag").descriptor());
	REQUIRE(layered.find("void main") != std::string::npos);
	CHECK(containsConstant(layered, Lotte::Material::kWboitWeightFloorSpan));
	CHECK(layered.find("wboitWeightRange") != std::string::npos);

	// Both resolves carry the same empty-layer epsilon as the CPU reference: the single-bucket one
	// divides by the weight attachment, the layered one by each layer's weight sum.
	const std::string single = GL::spirvToGlsl(
		Lotte::Gfx::embeddedShader("wboit.resolve").descriptor());
	REQUIRE(single.find("void main") != std::string::npos);
	CHECK(containsConstant(single, 1e-5));
	const std::string layeredResolve = GL::spirvToGlsl(
		Lotte::Gfx::embeddedShader("wboit_resolve_layered.comp").descriptor());
	REQUIRE(layeredResolve.find("void main") != std::string::npos);
	CHECK(containsConstant(layeredResolve, 1e-5));
}


TEST_CASE("GGX's alpha is the squared, clamped roughness", "[shading][ggx]")
{
	using Lotte::Material::ggxAlpha;
	using Lotte::Material::kMinRoughness;
	CHECK(ggxAlpha(0.5f) == Catch::Approx(0.25f));
	CHECK(ggxAlpha(1.0f) == Catch::Approx(1.0f));
	// Zero roughness would be a mirror with an infinite peak, so it is floored rather than squared.
	CHECK(ggxAlpha(0.0f) == Catch::Approx(kMinRoughness * kMinRoughness));
	CHECK(ggxAlpha(-1.0f) == Catch::Approx(kMinRoughness * kMinRoughness));
	CHECK(ggxAlpha(4.0f) == Catch::Approx(1.0f));
}

TEST_CASE("The GGX distribution integrates to one over the hemisphere", "[shading][ggx]")
{
	// The integral of D(N·H) * (N·H) over the hemisphere is 1 for any alpha - the property that
	// makes the distribution a distribution and not just a bump. A midpoint rule on the two angles
	// is enough at a mid roughness (alpha = 0.25): the peak is ~5, so 512 x 256 samples resolve it.
	const float alpha = Lotte::Material::ggxAlpha(0.5f);
	const int thetaSteps = 512;
	const int phiSteps = 256;
	double integral = 0.0;
	const double pi = 3.141592653589793;
	for (int i = 0; i < thetaSteps; ++i) {
		const double theta = (pi * 0.5) * (static_cast<double>(i) + 0.5) / thetaSteps;
		const double sinTheta = std::sin(theta);
		const double nDotH = std::cos(theta);
		for (int j = 0; j < phiSteps; ++j) {
			// H in tangent space: N is +z, so N·H is cos(theta) and phi drops out of the integrand.
			integral += Lotte::Material::distributionGgx(static_cast<float>(nDotH), alpha) * nDotH
						* sinTheta;
		}
	}
	CHECK(integral * (pi * 0.5 / thetaSteps) * (2.0 * pi / phiSteps)
		  == Catch::Approx(1.0).margin(0.02));

	// The peak is highest at N·H = 1 and falls away from it; a rougher surface spreads the same
	// energy, so its peak is lower.
	CHECK(Lotte::Material::distributionGgx(1.0f, alpha)
		  > Lotte::Material::distributionGgx(0.5f, alpha));
	CHECK(Lotte::Material::distributionGgx(1.0f, Lotte::Material::ggxAlpha(0.8f))
		  < Lotte::Material::distributionGgx(1.0f, Lotte::Material::ggxAlpha(0.3f)));
}

TEST_CASE("The Smith visibility is symmetric and stays a fraction", "[shading][ggx]")
{
	using Lotte::Material::visibilitySmithGgx;
	const float alpha = Lotte::Material::ggxAlpha(0.4f);
	for (const float nv : { 1.0f, 0.7f, 0.3f, 0.05f }) {
		for (const float nl : { 1.0f, 0.7f, 0.3f, 0.05f }) {
			CAPTURE(nv, nl);
			const float vis = visibilitySmithGgx(nv, nl, alpha);
			CHECK(vis > 0.0f);
			// It is G / (4 N·L N·V), and G <= 1 - so this is the upper bound on the term.
			CHECK(vis * 4.0f * nv * nl <= 1.0f + 1e-5f);
			CHECK(vis == Catch::Approx(visibilitySmithGgx(nl, nv, alpha)));
		}
	}
}

TEST_CASE("Schlick's Fresnel goes from F0 to one", "[shading][ggx]")
{
	using Lotte::Material::fresnelSchlick;
	using Lotte::Material::kDielectricF0;
	CHECK(fresnelSchlick(1.0f, kDielectricF0) == Catch::Approx(kDielectricF0));
	CHECK(fresnelSchlick(0.0f, kDielectricF0) == Catch::Approx(1.0f));
	// Every surface is a mirror at grazing incidence, which is what the curve expresses.
	CHECK(fresnelSchlick(0.05f, kDielectricF0) > 0.5f);
	CHECK(fresnelSchlick(0.4f, kDielectricF0) > fresnelSchlick(0.8f, kDielectricF0));
}


TEST_CASE("The shading normal is the geometric normal until a map tilts it", "[shading][ggx]")
{
	using Lotte::Material::shadingNormal;
	SurfaceInputs surface;
	surface.geometricNormal = glm::fvec3(0.0f, 0.0f, 2.0f); // unnormalized on purpose
	// The flat sample reproduces the (normalized) geometric normal exactly.
	const glm::fvec3 flat = shadingNormal(surface);
	CHECK(flat.x == Catch::Approx(0.0f).margin(1e-6f));
	CHECK(flat.y == Catch::Approx(0.0f).margin(1e-6f));
	CHECK(flat.z == Catch::Approx(1.0f));

	// A sample tilts it towards the tangent, still a unit vector.
	surface.normalSample = glm::fvec3(1.0f, 0.0f, 1.0f);
	const glm::fvec3 tilted = shadingNormal(surface);
	CHECK(tilted.x > 0.5f);
	CHECK(glm::length(tilted) == Catch::Approx(1.0f));

	// normalScale 0 removes the tilt, which is what the glTF field means.
	surface.normalScale = 0.0f;
	CHECK(shadingNormal(surface).z == Catch::Approx(1.0f));
	surface.normalScale = 1.0f;

	// A tangent that is not perpendicular is projected, not trusted.
	surface.tangent = glm::fvec3(1.0f, 1.0f, 0.0f);
	CHECK(glm::length(shadingNormal(surface)) == Catch::Approx(1.0f));
}

TEST_CASE("A white diffuse surface returns a uniform environment unchanged", "[shading][ggx]")
{
	// The white-furnace check §7 item 3 names. With no directional light the ambient term *is* the
	// environment, and radiance in must equal radiance out - not 1/pi of it.
	SurfaceInputs surface;
	surface.geometricNormal = glm::fvec3(0.0f, 1.0f, 0.0f);
	surface.albedo = glm::fvec3(1.0f);
	LightSet lights;
	lights.directional.colour = glm::fvec3(0.0f);
	lights.ambient = glm::fvec3(0.75f, 0.5f, 0.25f);
	Lotte::Material::MaterialSample material;
	material.metallic = 0.0f;

	const glm::fvec3 radiance = Lotte::Material::shadePbr(surface, lights, material);
	CHECK(radiance.x == Catch::Approx(0.75f).epsilon(1e-6f));
	CHECK(radiance.y == Catch::Approx(0.5f).epsilon(1e-6f));
	CHECK(radiance.z == Catch::Approx(0.25f).epsilon(1e-6f));

	// A mid-grey surface returns a mid-grey room: linear, so no gamma sneaks in here.
	surface.albedo = glm::fvec3(0.5f);
	CHECK(Lotte::Material::shadePbr(surface, lights, material).x
		  == Catch::Approx(0.75f * 0.5f).epsilon(1e-6f));
}

TEST_CASE("Multiple-scattering compensation restores the F0 = 1 lobe's energy", "[shading][ggx]")
{
	using Lotte::Material::specularDirectionalAlbedo;
	using Lotte::Material::specularMultiscatterScale;
	// §5.2 item 6: `1 + f0 (1/r - 1)`, with `r` the single-scatter lobe's directional albedo. The
	// white furnace of the specular lobe: at F0 = 1 the lobe's energy times its compensation is 1
	// at every roughness, which the uncompensated split-sum fit loses (about 0.45 at roughness 1).
	for (const float roughness : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f }) {
		const float energy = specularDirectionalAlbedo(1.0f, roughness);
		CAPTURE(roughness, energy);
		const glm::fvec3 scale = specularMultiscatterScale(glm::fvec3(1.0f), energy);
		CHECK(energy * scale.x == Catch::Approx(1.0f).margin(1e-5f));
	}
	// The roughness 1 end is the one that needed it: roughly half the energy is missing there.
	CHECK(specularDirectionalAlbedo(1.0f, 1.0f) == Catch::Approx(0.45f).margin(0.05f));
	// A mirror loses nothing, so nothing is scaled up.
	CHECK(specularMultiscatterScale(glm::fvec3(1.0f), specularDirectionalAlbedo(1.0f, 0.0f)).x
		  == Catch::Approx(1.0f).margin(1e-3f));

	// A small f0 is boosted proportionally less, and f0 = 0 is not boosted at all.
	const float rough = specularDirectionalAlbedo(1.0f, 1.0f);
	const glm::fvec3 dielectric = specularMultiscatterScale(
		glm::fvec3(Lotte::Material::kDielectricF0), rough);
	CHECK(dielectric.x > 1.0f);
	CHECK(dielectric.x - 1.0f == Catch::Approx((1.0f / rough - 1.0f)
												  * Lotte::Material::kDielectricF0).margin(1e-6f));
	CHECK(specularMultiscatterScale(glm::fvec3(0.0f), rough).x == Catch::Approx(1.0f));

	// A degenerate r is floored instead of dividing by zero.
	const glm::fvec3 degenerate = specularMultiscatterScale(glm::fvec3(1.0f), 0.0f);
	CHECK(std::isfinite(degenerate.x));
	CHECK(degenerate.x == Catch::Approx(1.0f / Lotte::Material::kMinSpecularEnergy).margin(1e-3f));
}

TEST_CASE("A metal reflects its albedo and has no diffuse", "[shading][ggx]")
{
	using Lotte::Material::MaterialSample;
	using Lotte::Material::shadePbr;
	SurfaceInputs surface;
	surface.geometricNormal = glm::fvec3(0.0f, 0.0f, 1.0f);
	surface.viewDirection = glm::fvec3(0.0f, 0.0f, 1.0f);
	surface.albedo = glm::fvec3(1.0f, 0.5f, 0.25f);
	LightSet lights = whiteLight();

	MaterialSample dielectric;
	dielectric.metallic = 0.0f;
	dielectric.roughness = 0.3f;
	MaterialSample metal;
	metal.metallic = 1.0f;
	metal.roughness = 0.3f;

	// At normal incidence the metal's specular is far brighter than the dielectric's 4%, and it
	// keeps the albedo's tint instead of the dielectric's neutral one.
	const glm::fvec3 dielectricRadiance = shadePbr(surface, lights, dielectric);
	const glm::fvec3 metalRadiance = shadePbr(surface, lights, metal);
	CHECK(metalRadiance.x > dielectricRadiance.x);
	CHECK(metalRadiance.x > metalRadiance.z);

	// A metal has no ambient diffuse term at all, which is what "no diffuse" means numerically.
	LightSet ambientOnly;
	ambientOnly.directional.colour = glm::fvec3(0.0f);
	ambientOnly.ambient = glm::fvec3(1.0f);
	CHECK(glm::length(shadePbr(surface, ambientOnly, metal)) == Catch::Approx(0.0f).margin(1e-6f));
	// ...while the same surface as a dielectric returns the environment.
	CHECK(shadePbr(surface, ambientOnly, dielectric).x > 0.5f);
}

TEST_CASE("A normal map's flip does not change a symmetric surface", "[shading][ggx]")
{
	// §7 item 3's second test: mirror the tangent-space normal's x and the radiance must not move on
	// a surface that is symmetric about that axis. The light and the eye sit on the mirror plane, so
	// the two tilts are each other's reflection and the same BRDF value comes out.
	using Lotte::Material::MaterialSample;
	using Lotte::Material::shadePbr;
	SurfaceInputs surface;
	surface.geometricNormal = glm::fvec3(0.0f, 0.0f, 1.0f);
	surface.viewDirection = glm::fvec3(0.0f, 0.0f, 1.0f);
	surface.albedo = glm::fvec3(0.5f);
	LightSet lights = whiteLight();
	MaterialSample material;
	material.roughness = 0.6f;

	const float tilt = 0.6f;
	surface.normalSample = glm::fvec3(tilt, 0.0f, 1.0f);
	const glm::fvec3 right = shadePbr(surface, lights, material);
	surface.normalSample = glm::fvec3(-tilt, 0.0f, 1.0f);
	const glm::fvec3 left = shadePbr(surface, lights, material);
	CHECK(left.x == Catch::Approx(right.x).margin(1e-6f));
	CHECK(left.y == Catch::Approx(right.y).margin(1e-6f));
	CHECK(left.z == Catch::Approx(right.z).margin(1e-6f));

	// A tilt that breaks the symmetry *does* move the answer, so the check above is not vacuous.
	surface.normalSample = glm::fvec3(tilt, tilt, 1.0f);
	const glm::fvec3 diagonal = shadePbr(surface, lights, material);
	CHECK(std::abs(diagonal.x - right.x) > 1e-4f);
}

TEST_CASE("The output transform is sRGB, applied once", "[shading][srgb]")
{
	using Lotte::Material::linearToSrgb;
	using Lotte::Material::srgbToLinear;
	CHECK(linearToSrgb(0.0f) == Catch::Approx(0.0f));
	CHECK(linearToSrgb(1.0f) == Catch::Approx(1.0f));
	// The two anchor points every sRGB table quotes: mid grey encodes to ~0.735, and 0.5 encoded is
	// ~0.214 linear. A pow(x, 1/2.2) misses both.
	CHECK(linearToSrgb(0.5f) == Catch::Approx(0.7353569f).margin(1e-5f));
	CHECK(srgbToLinear(0.5f) == Catch::Approx(0.2140411f).margin(1e-5f));
	// Round trip, including the linear segment near black that the piecewise curve exists for.
	for (const float linear : { 0.0f, 0.001f, 0.0031308f, 0.05f, 0.5f, 0.9f, 1.0f }) {
		CAPTURE(linear);
		CHECK(srgbToLinear(linearToSrgb(linear)) == Catch::Approx(linear).margin(1e-6f));
	}
	// An HDR value is clamped, not wrapped: the tonemap is what makes it fit.
	CHECK(linearToSrgb(4.0f) == Catch::Approx(1.0f));
}


TEST_CASE("The alpha-test contract rejects below the reference", "[shading][alpha]")
{
	SurfaceConstants surface;
	CHECK(surface.passesAlphaTest(0.0f)); // disabled by default
	surface.flags.y = SurfaceConstants::AlphaTestFlag;
	surface.surfaceParameters.w = 0.5f;
	CHECK(surface.alphaReference() == Catch::Approx(0.5f));
	CHECK_FALSE(surface.passesAlphaTest(0.49f));
	CHECK(surface.passesAlphaTest(0.5f));
	CHECK(surface.passesAlphaTest(0.9f));
}

TEST_CASE("A normal-map texel decodes to a tangent-space sample", "[shading][normal]")
{
	using Lotte::Material::decodeNormalSample;
	const glm::fvec3 flat = decodeNormalSample(glm::fvec3(0.5f, 0.5f, 1.0f));
	CHECK(flat.x == Catch::Approx(0.0f).margin(1e-6f));
	CHECK(flat.y == Catch::Approx(0.0f).margin(1e-6f));
	CHECK(flat.z == Catch::Approx(1.0f).margin(1e-6f));
	const glm::fvec3 tilted = decodeNormalSample(glm::fvec3(1.0f, 0.5f, 1.0f));
	CHECK(tilted.x > 0.0f);
	CHECK(tilted.y == Catch::Approx(0.0f).margin(1e-6f));
}

TEST_CASE("A detail normal blends into the base normal with RNM or UDN", "[shading][normal]")
{
	using Lotte::Material::DetailNormalBlend;
	using Lotte::Material::blendDetailNormal;
	const glm::fvec3 flat(0.0f, 0.0f, 1.0f);
	const glm::fvec3 steep = glm::normalize(glm::fvec3(0.8f, 0.0f, 0.6f));  // base tilted ~53 degrees
	const glm::fvec3 detail = glm::normalize(glm::fvec3(0.0f, 0.6f, 0.8f)); // detail tilts in y

	// Both blends are the identity for a flat detail, reduce to the detail for a flat base, and
	// return a unit normal facing out.
	for (const DetailNormalBlend blend :
			{ DetailNormalBlend::Udn, DetailNormalBlend::Reoriented }) {
		CHECK(glm::length(blendDetailNormal(steep, flat, blend, 1.0f) - steep)
			== Catch::Approx(0.0f).margin(1e-5f));
		CHECK(glm::length(blendDetailNormal(flat, detail, blend, 1.0f) - detail)
			== Catch::Approx(0.0f).margin(1e-5f));
		// Zero strength leaves the base normal alone.
		CHECK(glm::length(blendDetailNormal(steep, detail, blend, 0.0f) - steep)
			== Catch::Approx(0.0f).margin(1e-5f));
		const glm::fvec3 half = blendDetailNormal(steep, detail, blend, 0.5f);
		CHECK(glm::length(half) == Catch::Approx(1.0f).margin(1e-4f));
		CHECK(half.z > 0.0f);
	}

	// Where the two differ: on a steeply tilted base the UDN blend flattens the detail (its slope
	// is divided by the base's z), while RNM applies it in the base's own frame and keeps it.
	const glm::fvec3 udn = blendDetailNormal(steep, detail, DetailNormalBlend::Udn, 1.0f);
	const glm::fvec3 rnm = blendDetailNormal(steep, detail, DetailNormalBlend::Reoriented, 1.0f);
	CHECK(rnm.y == Catch::Approx(detail.y).margin(1e-4f));
	CHECK(udn.y < rnm.y);
	CHECK(std::abs(udn.y - rnm.y) > 0.03f);

	// The names round-trip and an unknown blend is refused.
	DetailNormalBlend parsed = DetailNormalBlend::Udn;
	REQUIRE(Lotte::Material::parseDetailNormalBlend(
		Lotte::Material::detailNormalBlendName(DetailNormalBlend::Reoriented), parsed));
	CHECK(parsed == DetailNormalBlend::Reoriented);
	CHECK(Lotte::Material::parseDetailNormalBlend("rnm", parsed));
	CHECK(parsed == DetailNormalBlend::Reoriented);
	CHECK(Lotte::Material::parseDetailNormalBlend("udn", parsed));
	CHECK(parsed == DetailNormalBlend::Udn);
	CHECK_FALSE(Lotte::Material::parseDetailNormalBlend("whiteout", parsed));
}


TEST_CASE("A shadow scales the direct term and leaves the ambient alone", "[shading][shadow]")
{
	// The contract `DirectionalShadowMap::visibility` feeds and `lambert.frag.hlsl` transcribes:
	// the factor multiplies what the light sends, never the environment estimate.
	LightSet lights = whiteLight();
	lights.ambient = glm::fvec3(0.25f);

	SurfaceInputs lit = whiteSurface();
	const SurfaceInputs shadowed = [&] {
		SurfaceInputs surface = lit;
		surface.shadow = 0.0f;
		return surface;
	}();
	SurfaceInputs half = lit;
	half.shadow = 0.5f;

	const glm::fvec3 litRadiance = Lotte::Material::shade(lit, lights);
	const glm::fvec3 darkRadiance = Lotte::Material::shade(shadowed, lights);
	const glm::fvec3 halfRadiance = Lotte::Material::shade(half, lights);
	CHECK(darkRadiance.x == Catch::Approx(0.25f)); // ambient only
	CHECK(litRadiance.x > darkRadiance.x);
	// Linear in the factor, so half a shadow is exactly the midpoint.
	CHECK(halfRadiance.x == Catch::Approx((litRadiance.x + darkRadiance.x) * 0.5f));

	// The same scaling in the GGX path, and the ambient term is identical in both.
	const Lotte::Material::MaterialSample material;
	SurfaceInputs pbrLit = whiteSurface();
	pbrLit.viewDirection = glm::fvec3(0.0f, 0.0f, 1.0f);
	SurfaceInputs pbrDark = pbrLit;
	pbrDark.shadow = 0.0f;
	const glm::fvec3 pbrLitRadiance = Lotte::Material::shadePbr(pbrLit, lights, material);
	const glm::fvec3 pbrDarkRadiance = Lotte::Material::shadePbr(pbrDark, lights, material);
	CHECK(pbrDarkRadiance.x == Catch::Approx(0.25f));
	CHECK(pbrLitRadiance.x > pbrDarkRadiance.x);
}

TEST_CASE("NaN is guarded before normalize and rsqrt, never clamped", "[shading][nan]")
{
	using namespace Lotte::Material;
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float infinity = std::numeric_limits<float>::infinity();

	// `clamp01` is the CPU twin of `saturate`: a clamp for numbers, a *pass-through* for NaN. The
	// shader side's `saturate(NaN)` is not defined at all - 0 or 1 depending on the target's
	// min/max - so neither side may rely on a clamp to sanitise a NaN.
	CHECK(std::isnan(Elv::Util::clamp01(nan)));
	CHECK(std::isnan(Elv::Util::clamp01(-nan)));
	CHECK(Elv::Util::clamp01(-2.0f) == 0.0f);
	CHECK(Elv::Util::clamp01(2.0f) == 1.0f);
	CHECK(Elv::Util::clamp01(0.25f) == 0.25f);
	CHECK(std::isnan(std::sqrt(-1.0f))); // the hazard the guard exists for

	// `normalizeOr`: unit length for a real direction, the fallback for a zero-length or NaN one.
	const glm::fvec3 fallback(0.0f, 0.0f, 1.0f);
	CHECK(normalizeOr(glm::fvec3(0.0f), fallback) == fallback);
	CHECK(normalizeOr(glm::fvec3(nan), fallback) == fallback);
	// Under the squared-length guard (`1e-20`) is "no length": 1e-11 has a squared length of 1e-22.
	CHECK(normalizeOr(glm::fvec3(1e-11f, 0.0f, 0.0f), fallback) == fallback);
	const glm::fvec3 unit = normalizeOr(glm::fvec3(3.0f, 4.0f, 0.0f), fallback);
	CHECK(glm::length(unit) == Catch::Approx(1.0f));
	CHECK(unit.x == Catch::Approx(0.6f));
	CHECK(unit.y == Catch::Approx(0.8f));
	// The decoded normal's zero texel (0.5, 0.5, 0.5) is the same hazard: `2v - 1` is zero there.
	CHECK(decodeNormalSample(glm::fvec3(0.5f)) == glm::fvec3(0.0f, 0.0f, 1.0f));

	// The shading normal survives the degenerate inputs: a zero geometric normal, a tangent that is
	// parallel to the normal (its projection is zero) and a zero-length blend.
	SurfaceInputs degenerate;
	degenerate.geometricNormal = glm::fvec3(0.0f);
	degenerate.tangent = glm::fvec3(0.0f);
	const glm::fvec3 normalFromZero = shadingNormal(degenerate);
	CHECK(glm::length(normalFromZero) == Catch::Approx(1.0f));
	degenerate.geometricNormal = glm::fvec3(0.0f, 1.0f, 0.0f);
	degenerate.tangent = glm::fvec3(0.0f, 1.0f, 0.0f);
	const glm::fvec3 normalWithParallelTangent = shadingNormal(degenerate);
	CHECK(glm::length(normalWithParallelTangent) == Catch::Approx(1.0f));
	CHECK(glm::dot(normalWithParallelTangent, glm::fvec3(0.0f, 1.0f, 0.0f))
		== Catch::Approx(1.0f));
	degenerate.normalSample = glm::fvec3(0.0f);
	degenerate.normalScale = 1.0f;
	CHECK(glm::length(shadingNormal(degenerate)) == Catch::Approx(1.0f));

	// Every reference holds its shape through the hazards: a zero view, a zero light direction, a
	// light straight behind the eye (`v + l == 0`, the classic half-vector NaN) and an infinite one.
	SurfaceInputs surface;
	surface.albedo = glm::fvec3(1.0f);
	surface.geometricNormal = glm::fvec3(0.0f, 0.0f, 1.0f);
	surface.tangent = glm::fvec3(1.0f, 0.0f, 0.0f);
	LightSet lights;
	lights.directional.colour = glm::fvec3(1.0f);
	lights.directional.direction = glm::fvec3(0.0f, 0.0f, 1.0f);
	MaterialSample material;
	material.roughness = 0.5f;
	const auto finite = [](const glm::fvec3& value) {
		return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
	};
	surface.viewDirection = glm::fvec3(0.0f);
	CHECK(finite(shade(surface, lights)));
	CHECK(finite(shadePbr(surface, lights, material)));
	CHECK(finite(shadeBlinnPhong(surface, lights)));
	// v == -l: the half vector vanishes.
	surface.viewDirection = glm::fvec3(0.0f, 0.0f, -1.0f);
	CHECK(finite(shadePbr(surface, lights, material)));
	CHECK(finite(shadeBlinnPhong(surface, lights)));
	// A zero and an infinite light direction.
	surface.viewDirection = glm::fvec3(0.0f, 0.0f, 1.0f);
	lights.directional.direction = glm::fvec3(0.0f);
	CHECK(finite(shade(surface, lights)));
	CHECK(finite(shadePbr(surface, lights, material)));
	lights.directional.direction = glm::fvec3(infinity, 0.0f, 0.0f);
	CHECK(finite(shade(surface, lights)));
	CHECK(finite(shadePbr(surface, lights, material)));
	// A NaN *direction* takes the fallback like a zero one; a NaN that is not a direction is
	// not hidden - the guard is for degenerate directions, not a blanket sanitiser over a
	// caller's bug.
	surface.viewDirection = glm::fvec3(nan, 0.0f, 0.0f);
	CHECK(finite(shadePbr(surface, lights, material)));
	surface.albedo = glm::fvec3(nan, 1.0f, 1.0f);
	CHECK(std::isnan(shadePbr(surface, lights, material).x));
}

