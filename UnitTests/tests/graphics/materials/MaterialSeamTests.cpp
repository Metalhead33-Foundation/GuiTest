/**
 * @file MaterialSeamTests.cpp
 * @brief The material-side seams of `docs/graphics/RENDERING_ROADMAP.md` §5.2, §5.5 and §5.6, and
 *        the descriptor language that carries them: the extension data and lobes, punctual/area
 *        lights, the IBL and probe contracts, and transparency.
 *
 * Every seam here is a CPU reference plus, where it is a language, a round trip. That is the same
 * bar `[shading]` sets for `shadePbr`: a seam that cannot be executed in this suite is the dead
 * weight the roadmap's §1 refuses.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Asset/LteGltfIO.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <Lotte/Material/LteLtc.hpp>
#include <Lotte/Material/LteMaterialSurface.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <Lotte/Material/LteTransparency.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <array>
#include <cmath>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Material;

/// @brief A white surface facing the default light.
SurfaceInputs whiteSurface()
{
	SurfaceInputs surface;
	surface.geometricNormal = glm::fvec3(0.0f, 1.0f, 0.0f);
	surface.albedo = glm::fvec3(1.0f);
	surface.viewDirection = glm::fvec3(0.0f, 1.0f, 0.0f);
	return surface;
}

/// @brief A white light straight above the surface.
LightSet whiteLight()
{
	LightSet lights;
	lights.directional.direction = glm::fvec3(0.0f, 1.0f, 0.0f);
	lights.directional.colour = glm::fvec3(1.0f, 1.0f, 1.0f);
	return lights;
}

} // namespace

TEST_CASE("The extensions are data inside the one material description", "[material][extensions]")
{
	MaterialDescription material;
	// Inert by default: a description that says nothing about an extension is the base model.
	CHECK(material.features() == 0u);
	CHECK(material.heightScale == 0.0f);

	material.clearcoatFactor = 1.0f;
	material.sheenColourFactor = glm::vec3(0.2f);
	CHECK(material.has(MaterialFeature::Clearcoat));
	CHECK(material.has(MaterialFeature::Sheen));
	CHECK_FALSE(material.has(MaterialFeature::Transmission));

	// Every bit has a spelling, and the table round-trips.
	const MaterialFeature features[] { MaterialFeature::Clearcoat, MaterialFeature::Sheen,
									   MaterialFeature::Transmission, MaterialFeature::Volume,
									   MaterialFeature::Iridescence, MaterialFeature::Anisotropy,
									   MaterialFeature::Dispersion, MaterialFeature::Specular };
	for (const MaterialFeature feature : features) {
		CAPTURE(materialFeatureName(feature));
		MaterialFeature parsed {};
		REQUIRE(parseMaterialFeature(materialFeatureName(feature), parsed));
		CHECK(parsed == feature);
		CHECK((kAllMaterialFeatures & static_cast<MaterialFeatures>(feature)) != 0u);
	}

	// The description's default F0 and the shading header's constant are one number.
	CHECK(kDefaultDielectricF0 == Catch::Approx(kDielectricF0));
}

TEST_CASE("KHR_materials_specular scales and clamps the dielectric F0", "[extensions][material]")
{
	MaterialDescription neutral;
	CHECK(neutral.dielectricF0().x == Catch::Approx(kDielectricF0));

	MaterialDescription scaled;
	scaled.specularFactor = 0.5f;
	CHECK(scaled.dielectricF0().x == Catch::Approx(0.02f));

	// glTF clamps the scaled value before tinting: 30 is 25, and the result cannot exceed white.
	MaterialDescription hot;
	hot.specularFactor = 30.0f;
	CHECK(hot.dielectricF0().x == Catch::Approx(1.0f));

	MaterialDescription tinted;
	tinted.specularColourFactor = glm::vec3(0.5f, 1.0f, 2.0f);
	CHECK(tinted.dielectricF0().x == Catch::Approx(0.02f));
	CHECK(tinted.dielectricF0().y == Catch::Approx(0.04f));
	CHECK(tinted.dielectricF0().z == Catch::Approx(0.08f));
}

TEST_CASE("An extended material without extensions is the base model", "[extensions][shading]")
{
	const SurfaceInputs surface = whiteSurface();
	const LightSet lights = whiteLight();
	const MaterialSample sample;
	const glm::vec3 base = shadePbr(surface, lights, sample);
	const glm::vec3 extended = shadeMaterial(surface, lights, sample, MaterialSurfaceSample {});
	CHECK(extended.x == Catch::Approx(base.x));
	CHECK(extended.y == Catch::Approx(base.y));
	CHECK(extended.z == Catch::Approx(base.z));

	// The unlit flag still wins, exactly like `shadePbr`: an extension cannot light a decal.
	SurfaceInputs unlit = surface;
	unlit.unlit = true;
	unlit.albedo = glm::vec3(0.25f, 0.5f, 0.75f);
	MaterialDescription extensions;
	extensions.clearcoatFactor = 1.0f;
	const glm::vec3 unlitRadiance =
		shadeMaterial(unlit, lights, sample, MaterialSurfaceSample::from(extensions));
	CHECK(unlitRadiance == unlit.albedo);
}

TEST_CASE("Charlie sheen helpers follow the KHR_materials_sheen distribution",
		  "[extensions][shading]")
{
	CHECK(charlieSheen(0.5f, 0.8f) > charlieSheen(0.2f, 0.8f));
	CHECK(charlieSheen(0.5f, 0.8f) > 0.0f);
	CHECK(sheenVisibility(1.0f, 1.0f) == Catch::Approx(0.25f));
	CHECK(sheenVisibility(0.2f, 0.2f) > sheenVisibility(1.0f, 1.0f));
}

TEST_CASE("Clearcoat adds a second lobe and sheen only shows at grazing angles",
		  "[extensions][shading]")
{
	const SurfaceInputs surface = whiteSurface();
	const LightSet lights = whiteLight();
	const MaterialSample sample;
	const glm::vec3 base = shadePbr(surface, lights, sample);

	MaterialDescription coat;
	coat.clearcoatFactor = 1.0f;
	coat.clearcoatRoughness = 0.2f;
	const glm::vec3 coated = shadeMaterial(surface, lights, sample, MaterialSurfaceSample::from(coat));
	CHECK(coated.x > base.x);

	// Sheen is retroreflective: nothing head-on, a rim at grazing incidence.
	MaterialDescription sheen;
	sheen.sheenColourFactor = glm::vec3(0.5f);
	const MaterialSurfaceSample sheenSample = MaterialSurfaceSample::from(sheen);
	const glm::vec3 headOn = shadeMaterial(surface, lights, sample, sheenSample);
	CHECK(headOn.x == Catch::Approx(base.x));

	SurfaceInputs grazing = surface;
	grazing.geometricNormal = glm::normalize(glm::vec3(0.0f, 0.2f, 0.98f));
	const glm::vec3 rim = shadeMaterial(grazing, lights, sample, sheenSample);
	const glm::vec3 grazingBase = shadePbr(grazing, lights, sample);
	CHECK(rim.x > grazingBase.x);
}

TEST_CASE("Transmission removes the reflected diffuse and the volume tints it",
		  "[extensions][shading]")
{
	const SurfaceInputs surface = whiteSurface();
	const LightSet lights = whiteLight();
	const MaterialSample sample;
	const glm::vec3 base = shadePbr(surface, lights, sample);

	MaterialDescription glass;
	glass.transmissionFactor = 1.0f;
	const glm::vec3 transmissive =
		shadeMaterial(surface, lights, sample, MaterialSurfaceSample::from(glass));
	CHECK(transmissive.x < base.x);

	// Beer-Lambert: no thickness is no tint, and the attenuation distance is exactly the thickness
	// at which the authored colour is reached.
	MaterialSurfaceSample volume;
	volume.thickness = 0.0f;
	volume.attenuationColour = glm::vec3(0.5f, 0.25f, 0.125f);
	volume.attenuationDistance = 2.0f;
	CHECK(volumeTransmittance(volume).x == Catch::Approx(1.0f));
	const glm::vec3 atDistance = volumeTransmittance(volume, 2.0f);
	CHECK(atDistance.x == Catch::Approx(0.5f));
	CHECK(atDistance.y == Catch::Approx(0.25f));
	CHECK(atDistance.z == Catch::Approx(0.125f));
	// Halfway is the square root of the colour, not the colour.
	CHECK(volumeTransmittance(volume, 1.0f).x == Catch::Approx(std::sqrt(0.5f)));
}

TEST_CASE("Iridescence tints the dielectric F0 and is white at zero thickness",
		  "[extensions][shading]")
{
	const glm::vec3 white = thinFilmTint(0.0f, 1.3f);
	CHECK(white.x == Catch::Approx(1.0f));
	CHECK(white.y == Catch::Approx(1.0f));
	CHECK(white.z == Catch::Approx(1.0f));

	const glm::vec3 film = thinFilmTint(300.0f, 1.3f);
	CHECK(film.x >= 0.0f);
	CHECK(film.z <= 1.0f);
	CHECK((film.x != film.z || film.y != film.z));
	// A different thickness is a different band.
	const glm::vec3 other = thinFilmTint(420.0f, 1.3f);
	CHECK((other.x != film.x || other.y != film.y || other.z != film.z));

	MaterialDescription iridescent;
	iridescent.iridescenceFactor = 1.0f;
	iridescent.iridescenceThicknessMinimum = 300.0f;
	iridescent.iridescenceThicknessMaximum = 300.0f;
	const SurfaceInputs surface = whiteSurface();
	const LightSet lights = whiteLight();
	const MaterialSample sample;
	const glm::vec3 plain = shadeMaterial(surface, lights, sample, MaterialSurfaceSample {});
	const glm::vec3 tinted =
		shadeMaterial(surface, lights, sample, MaterialSurfaceSample::from(iridescent));
	CHECK((tinted.x != plain.x || tinted.y != plain.y || tinted.z != plain.z));
}

TEST_CASE("The parallax offset is flat at zero scale and grows with the view's tilt",
		  "[extensions][parallax]")
{
	const glm::fvec2 uv(0.5f, 0.5f);
	CHECK(parallaxOffset(uv, glm::fvec3(0.5f, 0.0f, 0.5f), 1.0f, 0.0f) == uv);
	// Head-on, the offset is zero whatever the height.
	CHECK(parallaxOffset(uv, glm::fvec3(0.0f, 0.0f, 1.0f), 1.0f, 0.1f) == uv);
	// Tilted, it moves along the view's tangent plane, and a taller sample moves further.
	const glm::fvec2 low = parallaxOffset(uv, glm::fvec3(0.3f, 0.0f, 0.5f), 0.5f, 0.1f);
	const glm::fvec2 high = parallaxOffset(uv, glm::fvec3(0.3f, 0.0f, 0.5f), 1.0f, 0.1f);
	CHECK(low.x > uv.x);
	CHECK(low.y == Catch::Approx(uv.y));
	CHECK(high.x > low.x);
}


TEST_CASE("SPOM carries curvature clipping, self-shadowing and marched depth",
	  "[extensions][parallax]")
{
	ParallaxSettings settings;
	settings.heightScale = 0.1f;
	settings.steps = 16;
	const ParallaxResult constant = parallaxOcclusion(glm::fvec2(0.5f),
		glm::fvec3(0.5f, 0.0f, 1.0f), [](const glm::fvec2&) { return 0.5f; }, settings);
	CHECK(constant.depth == Catch::Approx(0.05f));

	// Curved-surface horizon clipping: a strongly curved field makes a grazing ray pass the
	// horizon even though the height sample itself is positive.
	ParallaxSettings curved = settings;
	curved.heightScale = 1.0f;
	curved.curvedHorizon = true;
	curved.curvature = glm::fvec2(100.0f, 0.0f);
	const ParallaxResult horizon = parallaxOcclusion(glm::fvec2(0.5f),
		glm::fvec3(1.0f, 0.0f, 1.0f), [](const glm::fvec2&) { return 0.2f; }, curved);
	CHECK(horizon.clipped);
	CHECK(horizon.occlusion == Catch::Approx(0.0f));
	curved.curvedHorizon = false;
	const ParallaxResult uncurved = parallaxOcclusion(glm::fvec2(0.5f),
		glm::fvec3(1.0f, 0.0f, 1.0f), [](const glm::fvec2&) { return 0.2f; }, curved);
	CHECK_FALSE(uncurved.clipped);

	// Self-shadowing: a taller sample along the light-side march darkens the hit.
	ParallaxSettings shadowed = settings;
	shadowed.curvedHorizon = false;
	shadowed.selfShadowStrength = 1.0f;
	const auto steppedHeight = [](const glm::fvec2& uv) {
		return uv.x <= 0.5f ? 0.2f : 0.9f;
	};
	const ParallaxResult lit = parallaxOcclusion(glm::fvec2(0.5f), glm::fvec3(0.0f, 0.0f, 1.0f),
		steppedHeight, shadowed, glm::fvec3(1.0f, 0.0f, 1.0f));
	const float unshadowed = lit.occlusion;
	ParallaxSettings noShadow = shadowed;
	noShadow.selfShadowStrength = 0.0f;
	const ParallaxResult plain = parallaxOcclusion(glm::fvec2(0.5f), glm::fvec3(0.0f, 0.0f, 1.0f),
		steppedHeight, noShadow, glm::fvec3(1.0f, 0.0f, 1.0f));
	CHECK(unshadowed < plain.occlusion);
	CHECK(unshadowed >= 0.0f);
}

TEST_CASE("A point light is the inverse square and cuts off at its range", "[lighting]")
{
	PunctualLight light;
	light.position = glm::vec3(0.0f, 10.0f, 0.0f);
	light.colour = glm::vec3(1.0f);
	light.intensity = 1.0f;
	light.range = 10.0f;
	// At unit distance the window is almost 1, so the falloff is almost 1/d².
	CHECK(rangeAttenuation(1.0f, 0.0f) == Catch::Approx(1.0f));
	CHECK(rangeAttenuation(2.0f, 0.0f) == Catch::Approx(0.25f));
	// The window reaches exactly zero at the range - the property that bounds a scene's light list.
	CHECK(rangeAttenuation(10.0f, 10.0f) == Catch::Approx(0.0f));
	CHECK(rangeAttenuation(11.0f, 10.0f) == Catch::Approx(0.0f));
	// And it is continuous in between: inside the range, closer is always brighter.
	CHECK(rangeAttenuation(1.0f, 10.0f) > rangeAttenuation(5.0f, 10.0f));

	// A surface two metres below the light: the direction is up, the radiance is the falloff.
	const IncidentLight incident = incidentLight(light, glm::vec3(0.0f, 8.0f, 0.0f));
	CHECK(incident.direction.y == Catch::Approx(1.0f));
	CHECK(incident.radiance.x == Catch::Approx(rangeAttenuation(2.0f, 10.0f)));

	// A point outside the range gets nothing at all.
	const IncidentLight far = incidentLight(light, glm::vec3(0.0f, 0.0f, 50.0f));
	CHECK(far.radiance == glm::vec3(0.0f));
}

TEST_CASE("A spot light is full inside its cone and empty outside", "[lighting]")
{
	PunctualLight spot;
	spot.kind = LightKind::Spot;
	spot.position = glm::vec3(0.0f, 10.0f, 0.0f);
	spot.direction = glm::vec3(0.0f, -1.0f, 0.0f);
	spot.innerConeRadians = 0.2f;
	spot.outerConeRadians = 0.4f;
	spot.range = 100.0f;

	// Straight down: full.
	CHECK(spotConeFactor(spot, glm::vec3(0.0f, -1.0f, 0.0f)) == Catch::Approx(1.0f));
	// Well outside the outer cone: zero.
	CHECK(spotConeFactor(spot, glm::normalize(glm::vec3(1.0f, -1.0f, 0.0f))) == Catch::Approx(0.0f));
	// Between the two angles: a fraction.
	const float between = spotConeFactor(spot, glm::normalize(glm::vec3(0.3f, -1.0f, 0.0f)));
	CHECK(between > 0.0f);
	CHECK(between < 1.0f);
	// A point light has no cone at all.
	PunctualLight point;
	CHECK(spotConeFactor(point, glm::vec3(1.0f, 0.0f, 0.0f)) == Catch::Approx(1.0f));
}

TEST_CASE("Photometric units convert once and land in the renderer's nit scale",
		"[lighting][punctual]")
{
	// A cone of half angle pi is the whole sphere, pi/2 a hemisphere; the formula is 2*pi*(1-cos).
	CHECK(coneSolidAngle(kPi) == Catch::Approx(4.0f * kPi));
	CHECK(coneSolidAngle(kPi * 0.5f) == Catch::Approx(2.0f * kPi));
	CHECK(coneSolidAngle(0.0f) == Catch::Approx(0.0f));
	CHECK(coneSolidAngle(-1.0f) == Catch::Approx(0.0f));

	// 1000 lm from a bare bulb is 1000/(4*pi) cd; the same flux squeezed into a narrow cone is
	// far more intense - that is the whole reason lumen needs the solid angle.
	const float bulbCandela = 1000.0f / (4.0f * kPi);
	CHECK(lumenToCandela(1000.0f, 4.0f * kPi) == Catch::Approx(bulbCandela));
	const float narrowCandela = 1000.0f / coneSolidAngle(0.2f);
	CHECK(narrowCandela > 10.0f * bulbCandela);
	CHECK(lumenToCandela(1000.0f, 0.0f) == 0.0f);

	// Lux, candela, nit and the historical unitless radiance are the renderer's own numbers.
	for (const PhotometricUnit unit : { PhotometricUnit::Lux, PhotometricUnit::Candela,
			PhotometricUnit::Nit, PhotometricUnit::Radiance }) {
		CHECK(photometricIntensity(3.5f, unit, 1.0f) == Catch::Approx(3.5f));
	}
	CHECK(photometricIntensity(1000.0f, PhotometricUnit::Lumen, 4.0f * kPi)
		== Catch::Approx(bulbCandela));

	// A light authored in lumens lights a surface exactly as its candela equivalent does.
	PunctualLight base;
	base.position = glm::vec3(0.0f, 10.0f, 0.0f);
	base.range = 0.0f; // no cut-off, so the falloff is exactly 1/d^2
	base.colour = glm::vec3(1.0f);
	const glm::vec3 surface(0.0f, 8.0f, 0.0f); // two metres below the light
	PunctualLight candelas = base;
	candelas.unit = PhotometricUnit::Candela;
	candelas.intensity = bulbCandela;
	PunctualLight lumens = base;
	lumens.unit = PhotometricUnit::Lumen;
	lumens.intensity = 1000.0f;
	CHECK(lightIntensity(lumens) == Catch::Approx(lightIntensity(candelas)));
	const IncidentLight fromLumens = incidentLight(lumens, surface);
	const IncidentLight fromCandelas = incidentLight(candelas, surface);
	CHECK(fromLumens.radiance.x == Catch::Approx(fromCandelas.radiance.x));
	CHECK(fromLumens.radiance.x == Catch::Approx(bulbCandela * 0.25f));
	// The default unit is the historical one: intensity 1 stays 1.
	PunctualLight plain;
	CHECK(plain.unit == PhotometricUnit::Radiance);
	CHECK(lightIntensity(plain) == Catch::Approx(1.0f));

	// A spot divides by its own cone, not by the sphere.
	PunctualLight spot = base;
	spot.kind = LightKind::Spot;
	spot.direction = glm::vec3(0.0f, -1.0f, 0.0f);
	spot.innerConeRadians = 0.1f;
	spot.outerConeRadians = 0.2f;
	spot.unit = PhotometricUnit::Lumen;
	spot.intensity = 1000.0f;
	CHECK(lightIntensity(spot) == Catch::Approx(narrowCandela));
	CHECK(incidentLight(spot, surface).radiance.x == Catch::Approx(narrowCandela * 0.25f));
}

TEST_CASE("KHR_lights_punctual intensity is already photometric and names its unit", "[lighting][gltf]")
{
	Lotte::Asset::GltfLight light;
	light.kind = Lotte::Asset::GltfLightKind::Directional;
	CHECK(light.photometricUnit() == PhotometricUnit::Lux);
	light.kind = Lotte::Asset::GltfLightKind::Point;
	CHECK(light.photometricUnit() == PhotometricUnit::Candela);
	light.kind = Lotte::Asset::GltfLightKind::Spot;
	CHECK(light.photometricUnit() == PhotometricUnit::Candela);
	// Lux and candela pass through the boundary 1:1: the document's number is the renderer's.
	light.intensity = 500.0f;
	CHECK(photometricIntensity(light.intensity, light.photometricUnit(), 4.0f * kPi)
		== Catch::Approx(500.0f));
}

TEST_CASE("A rectangle's solid angle grows with its area and shrinks with distance",
		  "[lighting][area]")
{
	AreaLight light;
	light.position = glm::vec3(0.0f, 2.0f, 0.0f);
	light.right = glm::vec3(1.0f, 0.0f, 0.0f);
	light.up = glm::vec3(0.0f, 0.0f, 1.0f);
	light.width = 1.0f;
	light.height = 1.0f;

	const float near = rectangleSolidAngle(light, glm::vec3(0.0f, 0.0f, 0.0f));
	CHECK(near > 0.0f);
	CHECK(near < 4.0f * kPi); // never more than the whole sphere
	const float far = rectangleSolidAngle(light, glm::vec3(0.0f, -20.0f, 0.0f));
	CHECK(far < near);

	AreaLight bigger = light;
	bigger.width = 4.0f;
	bigger.height = 4.0f;
	CHECK(rectangleSolidAngle(bigger, glm::vec3(0.0f, 0.0f, 0.0f)) > near);

	// The radiance term is diffuse and non-negative, and it fades with distance.
	const glm::vec3 irradianceNear =
		areaLightRadiance(light, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::vec3 irradianceFar =
		areaLightRadiance(light, glm::vec3(0.0f, -20.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	CHECK(irradianceNear.x > 0.0f);
	CHECK(irradianceFar.x < irradianceNear.x);

	// The specular half shares the same representative point and solid angle; a dielectric at
	// normal incidence must reflect a non-negative highlight and fade with distance.
	const glm::vec3 specularNear = areaLightSpecular(light, glm::vec3(0.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f), glm::normalize(glm::vec3(0.0f, 1.0f, 0.2f)),
		0.0f, 0.3f, glm::vec3(kDielectricF0));
	const glm::vec3 specularFar = areaLightSpecular(light, glm::vec3(0.0f, -20.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f), glm::normalize(glm::vec3(0.0f, 1.0f, 0.2f)),
		0.0f, 0.3f, glm::vec3(kDielectricF0));
	CHECK(specularNear.x > 0.0f);
	CHECK(specularFar.x < specularNear.x);
}

TEST_CASE("The split-sum fit is a mirror at zero roughness and loses energy when rough",
		  "[ibl]")
{
	// F0 = 1 at normal incidence and a smooth surface: the whole energy comes back.
	const glm::fvec2 mirror = integrateBrdf(1.0f, 0.0f);
	CHECK(mirror.x + mirror.y == Catch::Approx(1.0f).margin(0.01f));

	// The single-scatter lobe loses energy at high roughness and the fit follows it. This is the
	// `r` the multiscatter compensation divides by (`[shading]` pins that `r * scale == 1` at
	// F0 = 1), so the lost fraction stays pinned here on purpose.
	const glm::fvec2 rough = integrateBrdf(1.0f, 1.0f);
	CHECK(rough.x + rough.y == Catch::Approx(0.45f).margin(0.05f));
	CHECK(rough.x + rough.y < 1.0f);

	// Scale never grows with roughness at a fixed angle, and the pair stays in range.
	CHECK(integrateBrdf(0.7f, 0.0f).x >= integrateBrdf(0.7f, 0.8f).x);
	const glm::fvec2 grazing = integrateBrdf(0.0f, 0.5f);
	CHECK(grazing.x >= 0.0f);
	CHECK(grazing.x <= 1.0f);
}

TEST_CASE("A white furnace environment returns white", "[ibl]")
{
	const ConstantEnvironment environment(glm::vec3(1.0f));
	SurfaceInputs surface = whiteSurface();
	surface.albedo = glm::vec3(1.0f);

	// A purely diffuse surface - no specular F0 at all - returns the environment's radiance to
	// within the split-sum fit's bias term (the grazing-Fresnel part that does not scale with F0).
	MaterialSample diffuse;
	diffuse.metallic = 0.0f;
	diffuse.dielectricF0 = glm::vec3(0.0f);
	CHECK(shadeEnvironment(surface, diffuse, environment).x == Catch::Approx(1.0f).margin(0.005f));

	// A dielectric adds its 4 % specular reflection on top, so the sum is just above 1: the furnace
	// is "white plus what the surface reflects", not something capped at white.
	MaterialSample dielectric;
	dielectric.metallic = 0.0f;
	const glm::vec3 withSpecular = shadeEnvironment(surface, dielectric, environment);
	CHECK(withSpecular.x > 1.0f);
	CHECK(withSpecular.x < 1.0f + kDielectricF0 + 0.02f);

	// A white metal at zero roughness returns the environment: its specular pair is 1.
	MaterialSample metal;
	metal.metallic = 1.0f;
	metal.roughness = 0.0f;
	CHECK(shadeEnvironment(surface, metal, environment).x == Catch::Approx(1.0f).margin(0.03f));

	// The multiscattering end of the same furnace (§5.2 item 6): at roughness 1 the
	// single-scatter lobe reflects only about 0.45 of the energy, and the compensation
	// `1 + f0 (1/r - 1)` puts the rest back, so the white metal still returns the environment.
	MaterialSample roughMetal;
	roughMetal.metallic = 1.0f;
	roughMetal.roughness = 1.0f;
	CHECK(shadeEnvironment(surface, roughMetal, environment).x == Catch::Approx(1.0f).margin(0.03f));

	// A black environment returns nothing.
	const ConstantEnvironment dark(glm::vec3(0.0f));
	CHECK(shadeEnvironment(surface, metal, dark).x == Catch::Approx(0.0f));
}

TEST_CASE("Specular occlusion and the horizon fade keep reflections out of AO shadows",
  "[shading][occlusion]")
{
	// ao == 1 is exactly 1 and ao == 0 is exactly 0, for every view angle and roughness.
	for (float roughness = 0.0f; roughness <= 1.0f; roughness += 0.25f) {
		for (float nDotV = 0.0f; nDotV <= 1.0f; nDotV += 0.25f) {
			CHECK(specularOcclusion(nDotV, 1.0f, roughness) == Catch::Approx(1.0f).margin(1e-5f));
			CHECK(specularOcclusion(nDotV, 0.0f, roughness) == Catch::Approx(0.0f).margin(1e-5f));
		}
	}
	// At roughness 0 the exponent is 0.5: the factor is `sqrt(N.V + ao) - 1 + ao`.
	CHECK(specularOcclusion(0.5f, 0.5f, 0.0f)
== Catch::Approx(std::sqrt(0.5f + 0.5f) - 1.0f + 0.5f).margin(1e-4f));
	// Grazing angles keep more of the reflection than normal incidence.
	CHECK(specularOcclusion(0.9f, 0.4f, 0.2f) > specularOcclusion(0.2f, 0.4f, 0.2f));
	// A rough reflection is occluded like the diffuse term; a smooth one keeps more than ao at
	// grazing angles (where the reflection leaves sideways) and less at normal incidence.
	CHECK(specularOcclusion(0.5f, 0.4f, 1.0f) == Catch::Approx(0.4f).margin(0.02f));
	CHECK(specularOcclusion(0.9f, 0.4f, 0.0f) > 0.4f);
	CHECK(specularOcclusion(0.5f, 0.4f, 0.0f) < 0.4f);

	// The horizon fade: 1 inside the geometric hemisphere, 0 for a reflection straight down, and
	// 0.25 when the reflection dips to dot(R, N) = -0.5.
	const glm::vec3 up(0.0f, 1.0f, 0.0f);
	CHECK(horizonFade(up, up) == Catch::Approx(1.0f));
	CHECK(horizonFade(glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f)), up) == Catch::Approx(1.0f));
	CHECK(horizonFade(glm::vec3(0.0f, -0.5f, 0.0f), up) == Catch::Approx(0.25f).margin(1e-4f));
	CHECK(horizonFade(glm::vec3(0.0f, -1.0f, 0.0f), up) == Catch::Approx(0.0f));
	// An unbent normal never fades: dot(reflect(-v, n), n) is n.v >= 0.
	const glm::vec3 view = glm::normalize(glm::vec3(0.3f, 0.8f, 0.5f));
	CHECK(horizonFade(glm::reflect(-view, up), up) == Catch::Approx(1.0f));

	// `shadeEnvironment` applies both: the diffuse scales with ao, the specular with
	// specularOcclusion - so an occluded pixel keeps more of a smooth reflection than of the
	// diffuse term.
	const ConstantEnvironment environment(glm::vec3(1.0f));
	SurfaceInputs surface = whiteSurface();
	surface.albedo = glm::vec3(1.0f);
	MaterialSample metal;
	metal.metallic = 1.0f;
	metal.roughness = 0.1f;
	const glm::vec3 open = shadeEnvironment(surface, metal, environment);
	const glm::vec3 occluded = shadeEnvironment(surface, metal, environment, 0.4f);
	CHECK(open.x == Catch::Approx(1.0f).margin(0.03f));
	const float nDotV = glm::dot(surface.geometricNormal, glm::normalize(surface.viewDirection));
	CHECK(occluded.x
== Catch::Approx(open.x * specularOcclusion(nDotV, 0.4f, 0.1f)).margin(0.02f));
	MaterialSample diffuse;
	diffuse.metallic = 0.0f;
	diffuse.dielectricF0 = glm::vec3(0.0f);
	diffuse.roughness = 0.9f;
	const glm::vec3 openDiffuse = shadeEnvironment(surface, diffuse, environment);
	const glm::vec3 occludedDiffuse = shadeEnvironment(surface, diffuse, environment, 0.4f);
	CHECK(occludedDiffuse.x < openDiffuse.x);
	CHECK(occludedDiffuse.x > 0.39f * openDiffuse.x);

	// A normal map that bends the shading normal more than 45 degrees puts the reflection below
	// the geometric horizon (R.N = cos 2 theta < 0): the fade takes the reflection away and the
	// diffuse term is untouched.
	SurfaceInputs bent = surface;
	bent.normalSample = glm::normalize(glm::vec3(0.9f, 0.0f, 0.44f));
	const glm::vec3 bentNormal = shadingNormal(bent);
	const glm::vec3 bentReflection = glm::reflect(-glm::normalize(bent.viewDirection), bentNormal);
	CHECK(horizonFade(bentReflection, bent.geometricNormal) < 0.5f);
	CHECK(shadeEnvironment(bent, metal, environment).x
< shadeEnvironment(surface, metal, environment).x);
	const glm::vec3 bentDiffuse = shadeEnvironment(bent, diffuse, environment);
	CHECK(bentDiffuse.x == Catch::Approx(openDiffuse.x).margin(5e-3f));
}

TEST_CASE("Multi-bounce AO lifts a cavity by the albedo it bounces", "[shading][occlusion]")
{
	// The endpoints are exact: no occlusion is no change, full occlusion is black.
	for (const glm::vec3 albedo : { glm::vec3(0.0f), glm::vec3(0.5f), glm::vec3(1.0f) }) {
		CHECK(multiBounceAO(1.0f, albedo) == glm::vec3(1.0f));
		CHECK(multiBounceAO(0.0f, albedo) == glm::vec3(0.0f));
	}
	// A white cavity keeps more than the scalar AO - the light bounces off its own walls - while a
	// black one keeps less, because it absorbs what it bounces.
	const glm::vec3 whiteCavity = multiBounceAO(0.2f, glm::vec3(1.0f));
	const glm::vec3 blackCavity = multiBounceAO(0.2f, glm::vec3(0.0f));
	CHECK(whiteCavity.x > 0.5f);
	CHECK(blackCavity.x < 0.2f);
	// The factor is coloured: a red albedo lifts the red channel only, so a red wall's crevice
	// picks up the red bounce instead of only darkening.
	const glm::vec3 redWall = multiBounceAO(0.3f, glm::vec3(1.0f, 0.0f, 0.0f));
	CHECK(redWall.r > redWall.g);
	CHECK(redWall.g == Catch::Approx(redWall.b));
	// A brighter cavity bounces more at the same occlusion.
	CHECK(multiBounceAO(0.5f, glm::vec3(0.9f)).x > multiBounceAO(0.5f, glm::vec3(0.1f)).x);
	// It is a factor on the ambient term: a material without an occlusion map multiplies by 1.
	CHECK(multiBounceAO(1.0f, glm::vec3(0.7f, 0.2f, 0.1f)) == glm::vec3(1.0f));
}

TEST_CASE("A probe field's diffuse term is albedo times irradiance", "[gi]")
{
	SurfaceInputs surface = whiteSurface();
	surface.albedo = glm::vec3(0.5f, 0.25f, 0.125f);
	MaterialSample sample;
	const ConstantIrradiance field(glm::vec3(2.0f));
	const glm::vec3 radiance = shadeIrradiance(surface, sample, field);
	CHECK(radiance.x == Catch::Approx(1.0f));
	CHECK(radiance.y == Catch::Approx(0.5f));
	CHECK(radiance.z == Catch::Approx(0.25f));

	// A metal has no diffuse response, so the field contributes nothing to it.
	sample.metallic = 1.0f;
	CHECK(shadeIrradiance(surface, sample, field) == glm::vec3(0.0f));
}


TEST_CASE("Hashed alpha in object space is stable with no history", "[transparency][taa]")
{
	// Always on at 1 and always off at 0, whatever the position, cell size or seed.
	const glm::fvec3 probe(0.13f, -2.7f, 5.1f);
	CHECK(hashedAlphaObjectSpace(1.0f, probe, 0.05f, 3u));
	CHECK_FALSE(hashedAlphaObjectSpace(0.0f, probe, 0.05f, 3u));

	// The coverage contract is the screen-space one: a block of object-space positions keeps the
	// alpha, because the two-scale noise is uniform.
	const float alpha = 0.25f;
	const float cellSize = 0.05f;
	std::size_t kept = 0;
	std::size_t total = 0;
	for (int z = 0; z < 8; ++z) {
		for (int y = 0; y < 32; ++y) {
			for (int x = 0; x < 32; ++x) {
				const glm::fvec3 position(float(x) * cellSize, float(y) * cellSize,
float(z) * cellSize);
				const float noise = objectSpaceNoise(position, cellSize);
				CHECK(noise >= 0.0f);
				CHECK(noise < 1.0f);
				if (hashedAlphaObjectSpace(alpha, position, cellSize)) {
					++kept;
				}
				++total;
			}
		}
	}
	CHECK(float(kept) / float(total) == Catch::Approx(alpha).margin(0.03f));

	// Stable with no history: the same object point answers the same every time and nothing in
	// the hash reads a frame index or a screen position.
	const bool keptFirst = hashedAlphaObjectSpace(0.5f, probe, cellSize, 5u);
	for (int repeat = 0; repeat < 4; ++repeat) {
		CHECK(hashedAlphaObjectSpace(0.5f, probe, cellSize, 5u) == keptFirst);
	}
	// The screen-space hash, by contrast, is a function of the frame - the property that makes it
	// need TAA and makes this one not.
	bool screenChanged = false;
	for (int y = 0; y < 16 && !screenChanged; ++y) {
		for (int x = 0; x < 16 && !screenChanged; ++x) {
			const glm::fvec2 pixel { float(x), float(y) };
			if (hashedAlpha(0.5f, pixel, 0u) != hashedAlpha(0.5f, pixel, 1u)) {
				screenChanged = true;
			}
		}
	}
	CHECK(screenChanged);

	// Two instances of one mesh get two stipples: the seed is in the hash.
	std::size_t differences = 0;
	for (int y = 0; y < 16; ++y) {
		for (int x = 0; x < 16; ++x) {
			const glm::fvec3 position(float(x) * cellSize, float(y) * cellSize, 0.0f);
			if (hashedAlphaObjectSpace(0.5f, position, cellSize, 0u)
				!= hashedAlphaObjectSpace(0.5f, position, cellSize, 9u)) {
				++differences;
			}
		}
	}
	CHECK(differences > 0);

	// Two scales: the noise is the fine cell's random plus the coarse cell's, modulo one. Inside
	// one fine cell it is constant; the coarse cell is one 4x4x4 block of fine cells.
	const glm::ivec3 fineCell(7, 3, -2);
	const glm::fvec3 finePosition((glm::fvec3(fineCell) + 0.5f) * cellSize);
	const float fine = Euph::Util::Noise::cellRandom3D(fineCell.x, fineCell.y, fineCell.z, 0u);
	const glm::ivec3 coarseCell = glm::ivec3(
glm::floor((glm::fvec3(fineCell) + 0.5f) / kHashedAlphaCoarseRatio));
	const float coarse = Euph::Util::Noise::cellRandom3D(coarseCell.x, coarseCell.y,
coarseCell.z, kHashedAlphaCoarseSeed);
	const float sum = fine + coarse;
	CHECK(objectSpaceNoise(finePosition, cellSize)
== Catch::Approx(sum - std::floor(sum)).margin(1e-6f));
	const glm::fvec3 sameCell(finePosition.x + cellSize * 0.25f, finePosition.y,
finePosition.z + cellSize * 0.25f);
	CHECK(objectSpaceNoise(sameCell, cellSize)
== Catch::Approx(objectSpaceNoise(finePosition, cellSize)));
	// The fine octave varies inside one coarse cell - the pattern is not one lattice.
	const glm::fvec3 coarseOrigin((glm::fvec3(coarseCell) * kHashedAlphaCoarseRatio) * cellSize);
	const float coarseAt = objectSpaceNoise(coarseOrigin, cellSize);
	bool variesInCoarse = false;
	for (int step = 1; step < 4; ++step) {
		const glm::fvec3 position = coarseOrigin + glm::fvec3(float(step) * cellSize, 0.0f, 0.0f);
		if (objectSpaceNoise(position, cellSize) != Catch::Approx(coarseAt)) {
			variesInCoarse = true;
		}
	}
	CHECK(variesInCoarse);
}

TEST_CASE("Alpha-to-coverage is the masked material's MSAA answer", "[transparency][msaa]")
{
	// The renderer's opt-in for a masked material: the state carries it, and nothing turns it on
	// for opaque or blended materials.
	CHECK_FALSE(resolveRenderState(AlphaMode::Mask, false, 0.5f).blend.alphaToCoverage);
	CHECK(resolveRenderState(AlphaMode::Mask, false, 0.5f, true).blend.alphaToCoverage);
	CHECK_FALSE(resolveRenderState(AlphaMode::Opaque, false, 0.5f, true).blend.alphaToCoverage);
	CHECK_FALSE(resolveRenderState(AlphaMode::Blend, false, 0.5f, true).blend.alphaToCoverage);
	// The cut-out itself is unaffected: the reference is still the cutoff.
	const RenderState masked = resolveRenderState(AlphaMode::Mask, false, 0.35f, true);
	CHECK(masked.alphaTest.enabled);
	CHECK(masked.alphaTest.reference == Catch::Approx(0.35f));
}

TEST_CASE("Stochastic coverage claims the alpha's share of the samples", "[transparency][msaa]")
{
	// 0 is the empty mask and 1 the full one, whatever the pixel or the frame.
	CHECK(stochasticCoverageMask(1.0f, 4u, glm::fvec2(3.0f, 7.0f), 0u) == 0xFu);
	CHECK(stochasticCoverageMask(0.0f, 4u, glm::fvec2(3.0f, 7.0f), 0u) == 0u);
	CHECK(stochasticCoverageMask(1.0f, 32u, glm::fvec2(1.0f, 2.0f), 5u) == 0xFFFFFFFFu);
	// A zero sample count is clamped to one sample, not a shift by 32.
	CHECK(stochasticCoverageMask(1.0f, 0u, glm::fvec2(0.0f), 0u) <= 0x1u);

	// The count is `floor(alpha * samples + noise)`: never off the expectation by more than one
	// sample, and its average over pixels and frames is exactly alpha - the property that makes
	// the multisampled resolve average the surface in proportion to its alpha.
	const std::uint32_t samples = 4u;
	const float alpha = 0.4f;
	const float expected = alpha * float(samples);
	std::size_t claimed = 0;
	std::size_t total = 0;
	for (std::uint32_t frame = 0; frame < 16u; ++frame) {
		for (int y = 0; y < 16; ++y) {
			for (int x = 0; x < 16; ++x) {
				const glm::fvec2 pixel { float(x), float(y) };
				const std::uint32_t mask = stochasticCoverageMask(alpha, samples, pixel, frame);
				std::uint32_t bits = 0u;
				for (std::uint32_t index = 0u; index < samples; ++index) {
					bits += (mask >> index) & 1u;
					// The per-sample twin the shader runs agrees with the mask bit for bit.
					CHECK(stochasticCoverage(alpha, index, samples, pixel, frame)
== (((mask >> index) & 1u) != 0u));
				}
				CHECK(float(bits) >= expected - 1.0f);
				CHECK(float(bits) <= expected + 1.0f);
				claimed += bits;
				total += samples;
			}
		}
	}
	CHECK(float(claimed) / float(total) == Catch::Approx(alpha).margin(0.02f));

	// Samples past the target's count are never claimed.
CHECK_FALSE(stochasticCoverage(alpha, samples, samples, glm::fvec2(0.0f), 0u));
CHECK_FALSE(stochasticCoverage(1.0f, 7u, 4u, glm::fvec2(0.0f), 0u));

// The subset is rotated by a per-pixel constant, so the same count takes more than one shape
// across pixels (a low-bits-only mask would bias the resolved centroid towards the sample
// positions of the first samples).
std::array<std::uint32_t, 16> seen {};
std::size_t distinct = 0;
for (int y = 0; y < 8; ++y) {
for (int x = 0; x < 8; ++x) {
const std::uint32_t mask =
stochasticCoverageMask(0.5f, 4u, glm::fvec2(float(x), float(y)), 0u);
bool known = false;
for (std::size_t index = 0; index < distinct; ++index) {
if (seen[index] == mask) {
known = true;
}
}
if (!known && distinct < seen.size()) {
seen[distinct++] = mask;
}
}
}
CHECK(distinct > 2u);
// The frame rotates the leftover partial sample: two frames can disagree at one pixel.
bool frameChanged = false;
for (int y = 0; y < 8 && !frameChanged; ++y) {
for (int x = 0; x < 8 && !frameChanged; ++x) {
const glm::fvec2 pixel { float(x), float(y) };
if (stochasticCoverageMask(0.4f, 4u, pixel, 0u)
!= stochasticCoverageMask(0.4f, 4u, pixel, 1u)) {
frameChanged = true;
}
}
}
CHECK(frameChanged);
}

TEST_CASE("Moment-based OIT is exact for two layers and additive in any order", "[transparency][moment]")
{
	// The log warp: near -> -1, far -> +1, clamped outside, geometric middle at 0.
	const float nearPlane = 0.5f;
	const float farPlane = 50.0f;
	CHECK(momentDepth(nearPlane, nearPlane, farPlane) == Catch::Approx(-1.0f));
	CHECK(momentDepth(farPlane, nearPlane, farPlane) == Catch::Approx(1.0f));
	CHECK(momentDepth(0.0f, nearPlane, farPlane) == Catch::Approx(-1.0f));
	CHECK(momentDepth(1000.0f, nearPlane, farPlane) == Catch::Approx(1.0f));
	CHECK(momentDepth(1.0f, nearPlane, farPlane) < momentDepth(5.0f, nearPlane, farPlane));
	CHECK(momentDepth(std::sqrt(nearPlane * farPlane), nearPlane, farPlane)
== Catch::Approx(0.0f).margin(1e-4f));

	// One fragment: the absorbance is -ln(1 - a), the total transmittance 1 - a, the lit side of
	// it sees no attenuation at all.
	const glm::fvec3 background(0.1f, 0.2f, 0.3f);
	MomentTransmittanceBuffer one;
	const float nearDepth = momentDepth(2.0f, nearPlane, farPlane);
	accumulateMomentTransmittance(one, 0.5f, nearDepth);
	CHECK(one.moments[0] == Catch::Approx(momentAbsorbance(0.5f)));
	CHECK(momentTotalTransmittance(one) == Catch::Approx(0.5f).margin(1e-5f));
	CHECK(reconstructMomentTransmittance(one, nearDepth) == Catch::Approx(0.5f).margin(1e-4f));
	const glm::fvec4 single = momentFragmentContribution(one, glm::fvec3(1.0f), 0.5f, nearDepth);
	CHECK(single.r == Catch::Approx(0.5f).margin(1e-4f));
	CHECK(single.a == Catch::Approx(0.5f).margin(1e-4f));
	// With one layer the weight sum and the total transmittance add to one, so the resolve is the
	// exact sorted blend: c * a + background * (1 - a).
	CHECK(single.a + momentTotalTransmittance(one) == Catch::Approx(1.0f).margin(1e-4f));
	const glm::fvec3 singleResolved = resolveMomentTransmittance(background, single, one);
	CHECK(singleResolved.r == Catch::Approx(0.5f + 0.1f * 0.5f).margin(1e-4f));
	CHECK(singleResolved.b == Catch::Approx(0.5f + 0.3f * 0.5f).margin(1e-4f));

	// Two fragments: the moments are additive in any order and the composite is exactly the
	// back-to-front alpha blend, because four moments determine a two-atom measure.
	const float farDepth = momentDepth(20.0f, nearPlane, farPlane);
	const glm::fvec3 red(1.0f, 0.0f, 0.0f);
	const glm::fvec3 blue(0.0f, 0.0f, 1.0f);
	const float alpha = 0.4f;
	MomentTransmittanceBuffer moments;
	accumulateMomentTransmittance(moments, alpha, nearDepth);
	accumulateMomentTransmittance(moments, alpha, farDepth);
	MomentTransmittanceBuffer reversed;
	accumulateMomentTransmittance(reversed, alpha, farDepth);
	accumulateMomentTransmittance(reversed, alpha, nearDepth);
	for (std::uint32_t index = 0; index < kMomentCount; ++index) {
		CHECK(moments.moments[index] == Catch::Approx(reversed.moments[index]));
	}
	const float keep = 1.0f - alpha;
	CHECK(momentTotalTransmittance(moments) == Catch::Approx(keep * keep).margin(1e-4f));
	CHECK(reconstructMomentTransmittance(moments, nearDepth) == Catch::Approx(keep).margin(1e-4f));
	CHECK(reconstructMomentTransmittance(moments, farDepth) == Catch::Approx(keep * keep).margin(1e-4f));
	const glm::fvec4 nearContribution =
		momentFragmentContribution(moments, red, alpha, nearDepth);
	const glm::fvec4 farContribution = momentFragmentContribution(moments, blue, alpha, farDepth);
	// The near layer is unattenuated, the far one sits behind (1 - alpha).
	CHECK(nearContribution.a == Catch::Approx(alpha).margin(1e-4f));
	CHECK(farContribution.a == Catch::Approx(alpha * keep).margin(1e-4f));
	glm::fvec4 accumulated = nearContribution + farContribution;
	CHECK(accumulated.a + momentTotalTransmittance(moments) == Catch::Approx(1.0f).margin(1e-4f));
	const glm::fvec3 expected = red * alpha + blue * (alpha * keep) + background * (keep * keep);
	const glm::fvec3 resolved = resolveMomentTransmittance(background, accumulated, moments);
	CHECK(resolved.r == Catch::Approx(expected.r).margin(1e-4f));
	CHECK(resolved.g == Catch::Approx(expected.g).margin(1e-4f));
	CHECK(resolved.b == Catch::Approx(expected.b).margin(1e-4f));

	// An empty stack resolves to the background, and a zero-opacity fragment adds nothing.
	const MomentTransmittanceBuffer empty;
	CHECK(resolveMomentTransmittance(background, glm::fvec4(0.0f), empty) == background);
	MomentTransmittanceBuffer untouched;
	accumulateMomentTransmittance(untouched, 0.0f, nearDepth);
	for (std::uint32_t index = 0; index < kMomentCount; ++index) {
		CHECK(untouched.moments[index] == 0.0f);
	}

	// A deeper stack is approximated by two atoms, but the total transmittance is exact (it is
	// exp(-b0), never reconstructed) and the reconstructed transmittance still falls with depth.
	MomentTransmittanceBuffer stack;
	float expectedTotal = 1.0f;
	for (int layer = 0; layer < 5; ++layer) {
		const float layerDepth = momentDepth(1.0f + 3.0f * float(layer), nearPlane, farPlane);
		accumulateMomentTransmittance(stack, 0.3f, layerDepth);
		expectedTotal *= 1.0f - 0.3f;
	}
	CHECK(momentTotalTransmittance(stack) == Catch::Approx(expectedTotal).margin(1e-4f));
	float previous = 1.0f;
	for (float depth = -1.0f; depth <= 1.0f; depth += 0.05f) {
		const float transmittance = reconstructMomentTransmittance(stack, depth);
		CHECK(transmittance <= previous + 1e-4f);
		CHECK(transmittance >= 0.0f);
		CHECK(transmittance <= 1.0f);
		previous = transmittance;
	}
	CHECK(reconstructMomentTransmittance(stack, 1.0f) == Catch::Approx(expectedTotal).margin(1e-3f));
}

TEST_CASE("The transparency queue sorts back to front and keeps ties stable", "[transparency]")
{
	TransparencyQueue queue;
	queue.add(5.0f, 1);
	queue.add(1.0f, 2);
	queue.add(9.0f, 3);
	queue.add(5.0f, 4);
	REQUIRE(queue.size() == 4);
	const std::vector<std::uint32_t> order = queue.order();
	REQUIRE(order.size() == 4);
	// Farthest first; the two draws at depth 5 keep their submission order.
	CHECK(order[0] == 3);
	CHECK(order[1] == 1);
	CHECK(order[2] == 4);
	CHECK(order[3] == 2);

	queue.clear();
	CHECK(queue.size() == 0);
	CHECK(queue.order().empty());
}

TEST_CASE("Hashed alpha covers exactly its alpha", "[transparency]")
{
	// Always on at 1 and always off at 0, whatever the position.
	CHECK(hashedAlpha(1.0f, glm::fvec2(3.0f, 7.0f), 0));
	CHECK_FALSE(hashedAlpha(0.0f, glm::fvec2(3.0f, 7.0f), 0));

	// Over a block of pixels and several frames the kept fraction is the alpha: that is what makes
	// the result average to sorted blending's picture.
	const float alpha = 0.25f;
	std::size_t kept = 0;
	std::size_t total = 0;
	for (std::uint32_t frame = 0; frame < 8; ++frame) {
		for (std::uint32_t y = 0; y < 32; ++y) {
			for (std::uint32_t x = 0; x < 32; ++x) {
				if (hashedAlpha(alpha, glm::fvec2(float(x), float(y)), frame)) {
					++kept;
				}
				++total;
			}
		}
	}
	REQUIRE(total > 0);
	const float coverage = float(kept) / float(total);
	CHECK(coverage == Catch::Approx(alpha).margin(0.03f));
}

TEST_CASE("Weighted blended OIT does not depend on the order", "[transparency]")
{
	const glm::vec3 nearColour(1.0f, 0.0f, 0.0f);
	const glm::vec3 farColour(0.0f, 1.0f, 0.0f);
	const float nearDepth = 2.0f;
	const float farDepth = 6.0f;

	WeightedBlendedBuffer forward;
	accumulateWeightedBlended(forward, nearColour, 0.5f, nearDepth);
	accumulateWeightedBlended(forward, farColour, 0.5f, farDepth);

	WeightedBlendedBuffer reverse;
	accumulateWeightedBlended(reverse, farColour, 0.5f, farDepth);
	accumulateWeightedBlended(reverse, nearColour, 0.5f, nearDepth);

	const glm::fvec4 a = resolveWeightedBlended(forward);
	const glm::fvec4 b = resolveWeightedBlended(reverse);
	CHECK(a.x == Catch::Approx(b.x));
	CHECK(a.y == Catch::Approx(b.y));
	CHECK(a.z == Catch::Approx(b.z));
	CHECK(a.w == Catch::Approx(b.w));
	// Both layers at half opacity leave a quarter of the background visible.
	CHECK(a.w == Catch::Approx(0.75f));
	// The nearer surface dominates the weight, so the result is mostly its colour.
	CHECK(a.x > a.y);

	// An empty buffer resolves to nothing at all.
	CHECK(resolveWeightedBlended(WeightedBlendedBuffer {}).w == Catch::Approx(0.0f));

	// The weight twin the emit shader transcribes: depth-shaped, clamped at both ends.
	CHECK(weightedBlendedWeight(0.0f) == Catch::Approx(kWboitWeightCeiling));
	CHECK(weightedBlendedWeight(-1.0f) == Catch::Approx(kWboitWeightCeiling));
	CHECK(weightedBlendedWeight(nearDepth) > weightedBlendedWeight(farDepth));
	CHECK(weightedBlendedWeight(1.0e6f) == Catch::Approx(kWboitWeightFloor));
	// The accumulation multiplies coverage into the weight, so a zero-alpha fragment adds nothing.
	WeightedBlendedBuffer none;
	accumulateWeightedBlended(none, glm::fvec3(1.0f), 0.0f, nearDepth);
	CHECK(none.accumulation == glm::fvec4(0.0f));
	CHECK(none.revealage == Catch::Approx(1.0f));
}

TEST_CASE("The WBOIT weight is normalised over the view-depth range", "[transparency][wboit]")
{
// The un-normalised curve reached its floor at about ten world units, so every farther fragment
// weighed the same; the normalised one puts the floor on the far plane and keeps the ordering
// over the whole scene span.
const WboitWeightRange range { 0.0f, 100.0f };
CHECK(weightedBlendedWeight(0.0f, range) == Catch::Approx(kWboitWeightCeiling));
CHECK(weightedBlendedWeight(1.0f, range) == Catch::Approx(kWboitWeightCeiling));
CHECK(weightedBlendedWeight(10.0f, range) == Catch::Approx(10.0f).margin(1e-3f));
CHECK(weightedBlendedWeight(50.0f, range) == Catch::Approx(0.08f).margin(1e-4f));
CHECK(weightedBlendedWeight(100.0f, range) == Catch::Approx(kWboitWeightFloor));
CHECK(weightedBlendedWeight(150.0f, range) == Catch::Approx(kWboitWeightFloor));
float previous = weightedBlendedWeight(0.0f, range);
for (float depth = 1.0f; depth <= 120.0f; depth += 1.0f) {
const float weight = weightedBlendedWeight(depth, range);
CHECK(weight <= previous);
previous = weight;
}
// The near plane shifts the curve: a scene that starts at 10 puts the floor on 110.
const WboitWeightRange shifted { 10.0f, 110.0f };
CHECK(weightedBlendedWeight(10.0f, shifted) == Catch::Approx(kWboitWeightCeiling));
CHECK(weightedBlendedWeight(110.0f, shifted) == Catch::Approx(kWboitWeightFloor));
CHECK(weightedBlendedWeight(60.0f, shifted)
== Catch::Approx(weightedBlendedWeight(50.0f, range)));
// A degenerate span is clamped by the ceiling rather than dividing by zero.
CHECK(weightedBlendedWeight(3.0f, WboitWeightRange { 3.0f, 3.0f })
== Catch::Approx(kWboitWeightCeiling));
// The accumulation folds the range into the buffer: two identical view depths give the same sum.
WeightedBlendedBuffer first;
WeightedBlendedBuffer second;
accumulateWeightedBlended(first, glm::fvec3(1.0f), 0.5f, 25.0f, range);
accumulateWeightedBlended(second, glm::fvec3(1.0f), 0.5f, 25.0f, range);
CHECK(first.accumulation == second.accumulation);
}

TEST_CASE("Layered weighted blended OIT sorts layers by mean depth", "[transparency][wboit]")
{
	const glm::vec3 background(0.1f, 0.2f, 0.3f);
	const glm::vec3 red(1.0f, 0.0f, 0.0f);
	const glm::vec3 blue(0.0f, 0.0f, 1.0f);

	// One layer is exactly the single-bucket composite.
	LayeredWeightedBlendedBuffer single;
	accumulateLayeredWeightedBlended(single, red, 0.5f, 2.0f, 0u);
	WeightedBlendedBuffer bucket;
	accumulateWeightedBlended(bucket, red, 0.5f, 2.0f);
	const glm::vec3 singleComposite = compositeLayeredWeightedBlended(background, single, 1u);
	const glm::vec3 bucketComposite = compositeWeightedBlended(background, bucket);
	CHECK(singleComposite.x == Catch::Approx(bucketComposite.x));
	CHECK(singleComposite.y == Catch::Approx(bucketComposite.y));
	CHECK(singleComposite.z == Catch::Approx(bucketComposite.z));
	// The mean depth is the weighted moment divided by the layer's weight mass.
	CHECK(single.depthMoment[0] / single.layers[0].accumulation.a == Catch::Approx(2.0f));

	// Two opaque layers: the near one wins whichever layer index it landed in.
	LayeredWeightedBlendedBuffer nearInOne;
	accumulateLayeredWeightedBlended(nearInOne, red, 1.0f, 2.0f, 1u);
	accumulateLayeredWeightedBlended(nearInOne, blue, 1.0f, 9.0f, 0u);
	const glm::vec3 resolved = compositeLayeredWeightedBlended(background, nearInOne, 2u);
	CHECK(resolved.x == Catch::Approx(1.0f));
	CHECK(resolved.y == Catch::Approx(0.0f));
	CHECK(resolved.z == Catch::Approx(0.0f));

	// Out-of-range layers and zero coverage are ignored.
	LayeredWeightedBlendedBuffer ignored;
	accumulateLayeredWeightedBlended(ignored, red, 1.0f, 2.0f, kWboitMaxLayers);
	accumulateLayeredWeightedBlended(ignored, red, 0.0f, 2.0f, 0u);
	CHECK(compositeLayeredWeightedBlended(background, ignored, 2u) == background);

	// A half-opacity near red layer over an opaque far blue layer mixes in depth order.
	LayeredWeightedBlendedBuffer mixed;
	accumulateLayeredWeightedBlended(mixed, red, 0.5f, 2.0f, 0u);
	accumulateLayeredWeightedBlended(mixed, blue, 1.0f, 8.0f, 1u);
	const glm::vec3 mixedResolved = compositeLayeredWeightedBlended(background, mixed, 2u);
	CHECK(mixedResolved.x == Catch::Approx(0.5f));
	CHECK(mixedResolved.y == Catch::Approx(0.0f));
	CHECK(mixedResolved.z == Catch::Approx(0.5f));

	// Scatter puts the fragment into the layer `wboitLayerIndex` predicts.
	LayeredWeightedBlendedBuffer scattered;
	const glm::fvec2 pixel(17.0f, 5.0f);
	scatterWeightedBlended(scattered, red, 0.75f, 3.0f, pixel, 4u, 3u);
	const std::uint32_t layer = wboitLayerIndex(pixel, 4u, 3u);
	REQUIRE(layer < 3u);
	CHECK(scattered.layers[layer].accumulation.a > 0.0f);
	for (std::uint32_t other = 0; other < 3u; ++other) {
		if (other != layer)
			CHECK(scattered.layers[other].accumulation.a == 0.0f);
	}
}

TEST_CASE("The stochastic WBOIT layer index is uniform and bounded", "[transparency][wboit]")
{
	CHECK(wboitLayerIndex(glm::fvec2(1.0f, 2.0f), 0u, 1u) == 0u);
	std::array<std::uint32_t, kWboitMaxLayers> counts {};
	for (std::uint32_t frame = 0; frame < 4u; ++frame) {
		for (std::uint32_t y = 0; y < 16u; ++y) {
			for (std::uint32_t x = 0; x < 16u; ++x) {
				const std::uint32_t index =
					wboitLayerIndex(glm::fvec2(float(x), float(y)), frame, 3u);
				REQUIRE(index < 3u);
				++counts[index];
			}
		}
	}
	// Uniform selection: each of three layers gets roughly a third of the 1024 samples.
	const std::uint32_t total = 4u * 16u * 16u;
	for (std::uint32_t index = 0; index < 3u; ++index) {
		const float share = float(counts[index]) / float(total);
		CHECK(share == Catch::Approx(1.0f / 3.0f).margin(0.08f));
	}
}

TEST_CASE("The descriptor language carries the extensions into the material", "[material][surface]")
{
	std::istringstream text(R"lss(
textures/metal/iridescent
{
    clearcoat 1.0 0.15
    sheen 0.2 0.1 0.05 0.6
    transmission 0.75
    volume 0.5 2.0 0.8 0.4 0.2
    ior 1.45
    iridescence 0.8 1.3 200 500
    anisotropy 0.4 1.2
    dispersion 0.3
    specular 0.5 0.9 0.9 1.0
    parallax 0.05
    stage
    {
        texture "textures/metal/iridescent.tga"
    }
}
)lss");
	std::vector<SurfaceScript> scripts;
	REQUIRE(parseSurfaceScripts(text, scripts));
	REQUIRE(scripts.size() == 1);
	const SurfaceScript& script = scripts.front();
	CHECK(script.clearcoatFactor == Catch::Approx(1.0f));
	CHECK(script.clearcoatRoughness == Catch::Approx(0.15f));
	CHECK(script.sheenColourFactor == glm::vec3(0.2f, 0.1f, 0.05f));
	CHECK(script.transmissionFactor == Catch::Approx(0.75f));
	CHECK(script.thicknessFactor == Catch::Approx(0.5f));
	CHECK(script.attenuationDistance == Catch::Approx(2.0f));
	CHECK(script.ior == Catch::Approx(1.45f));
	CHECK(script.iridescenceFactor == Catch::Approx(0.8f));
	CHECK(script.iridescenceThicknessMaximum == Catch::Approx(500.0f));
	CHECK(script.anisotropyStrength == Catch::Approx(0.4f));
	CHECK(script.dispersion == Catch::Approx(0.3f));
	CHECK(script.specularFactor == Catch::Approx(0.5f));
	CHECK(script.heightScale == Catch::Approx(0.05f));
	CHECK(toMaterial(script, NoIndex).has(MaterialFeature::Volume));

	// `toMaterial` carries them, because they are part of the description rather than a stage.
	const MaterialDescription material = toMaterial(script, 0);
	CHECK(material.clearcoatFactor == Catch::Approx(1.0f));
	CHECK(material.heightScale == Catch::Approx(0.05f));

	// And the writer round-trips them.
	std::ostringstream written;
	writeSurfaceScripts(written, std::span<const SurfaceScript>(&script, 1));
	std::istringstream reparsed(written.str());
	std::vector<SurfaceScript> again;
	REQUIRE(parseSurfaceScripts(reparsed, again));
	REQUIRE(again.size() == 1);
	CHECK(again.front().clearcoatFactor == Catch::Approx(1.0f));
	CHECK(again.front().sheenColourFactor == glm::vec3(0.2f, 0.1f, 0.05f));
	CHECK(again.front().iridescenceThicknessMaximum == Catch::Approx(500.0f));
	CHECK(again.front().heightScale == Catch::Approx(0.05f));

	// A script that says nothing about the extensions parses to the inert description.
	std::istringstream plain("textures/plain\n{\n}\n");
	std::vector<SurfaceScript> plainScripts;
	REQUIRE(parseSurfaceScripts(plain, plainScripts));
	REQUIRE(plainScripts.size() == 1);
	CHECK(toMaterial(plainScripts.front(), NoIndex).features() == 0u);
}


TEST_CASE("IOR changes dielectric F0 and is a feature bit", "[extensions][material]")
{
	MaterialDescription neutral;
	CHECK_FALSE(neutral.has(MaterialFeature::Ior));
	CHECK(neutral.dielectricF0().x == Catch::Approx(kDielectricF0));

	MaterialDescription glass;
	glass.ior = 1.3f;
	CHECK(glass.has(MaterialFeature::Ior));
	const float expected = (0.3f / 2.3f) * (0.3f / 2.3f);
	CHECK(glass.dielectricF0().x == Catch::Approx(expected));
	// Specular still scales and tints the IOR-derived F0.
	glass.specularFactor = 0.5f;
	glass.specularColourFactor = glm::vec3(1.0f, 0.5f, 0.25f);
	CHECK(glass.dielectricF0().x == Catch::Approx(expected * 0.5f));
	CHECK(glass.dielectricF0().y == Catch::Approx(expected * 0.25f));

	MaterialFeature parsed {};
	REQUIRE(parseMaterialFeature("ior", parsed));
	CHECK(parsed == MaterialFeature::Ior);
	CHECK(materialFeatureName(MaterialFeature::Ior) == "ior");
}

TEST_CASE("Named extension maps modulate factors through their channel layout",
		  "[extensions][texture]")
{
	MaterialDescription extensions;
	extensions.clearcoatFactor = 0.8f;
	extensions.clearcoatRoughness = 0.4f;
	extensions.iridescenceFactor = 0.5f;
	extensions.iridescenceThicknessMinimum = 100.0f;
	extensions.iridescenceThicknessMaximum = 300.0f;
	extensions.specularFactor = 0.5f;
	extensions.sheenColourFactor = glm::vec3(1.0f);
	MaterialTextureSamples samples;
	samples.clearcoat = 0.5f;
	samples.clearcoatRoughness = 0.25f;
	samples.iridescenceThickness = 0.75f;
	samples.sheenColour = glm::vec3(0.5f, 0.5f, 0.5f);
	samples.specular = 0.5f;
	samples.specularColour = glm::vec3(1.0f, 0.5f, 0.25f);

	const MaterialSurfaceSample sampled = MaterialSurfaceSample::from(extensions, samples);
	CHECK(sampled.clearcoat == Catch::Approx(0.4f));
	CHECK(sampled.clearcoatRoughness == Catch::Approx(0.1f));
	CHECK(sampled.iridescence == Catch::Approx(0.5f));
	CHECK(sampled.iridescenceThickness == Catch::Approx(250.0f));
	CHECK(sampled.sheenColour.x == Catch::Approx(srgbToLinear(0.5f)));
	CHECK(sampled.dielectricF0.x == Catch::Approx(0.01f));
	CHECK(sampled.dielectricF0.y == Catch::Approx(0.01f * srgbToLinear(0.5f)));

	// An anisotropy texture's RG direction rotates the authored rotation.
	MaterialDescription anisotropic;
	anisotropic.anisotropyStrength = 0.8f;
	anisotropic.anisotropyRotation = 0.25f;
	MaterialTextureSamples direction;
	direction.anisotropyDirection = glm::vec2(0.0f, 1.0f);
	direction.anisotropyStrength = 0.5f;
	const MaterialSurfaceSample rotated = MaterialSurfaceSample::from(anisotropic, direction);
	CHECK(rotated.anisotropy == Catch::Approx(0.4f));
	CHECK(rotated.anisotropyRotation == Catch::Approx(0.25f + 1.5707963f).margin(1e-5f));
}

TEST_CASE("Anisotropy and dispersion have reference models", "[extensions][shading]")
{
	const DispersionSample none = dispersionIor(1.5f, 0.0f);
	CHECK(none.red == Catch::Approx(1.5f));
	CHECK(none.green == Catch::Approx(1.5f));
	CHECK(none.blue == Catch::Approx(1.5f));
	const DispersionSample dispersed = dispersionIor(1.5f, 2.5f);
	CHECK(dispersed.red < dispersed.green);
	CHECK(dispersed.green < dispersed.blue);

	const SurfaceInputs surface = whiteSurface();
	LightSet lights = whiteLight();
	lights.directional.direction = glm::normalize(glm::vec3(0.4f, 0.7f, 0.2f));
	const MaterialSample sample;
	MaterialDescription anisotropic;
	anisotropic.anisotropyStrength = 1.0f;
	const glm::vec3 isotropic =
		shadeMaterial(surface, lights, sample, MaterialSurfaceSample::from(anisotropic));
	anisotropic.anisotropyRotation = 0.5f;
	const glm::vec3 rotated =
		shadeMaterial(surface, lights, sample, MaterialSurfaceSample::from(anisotropic));
	CHECK(std::abs(rotated.x - isotropic.x) > 1e-6f);
}

TEST_CASE("Bump, POM and shell height-field references close surface detail",
	  "[material][detail][surface]")
{
	// Bump normal: a flat height field is the geometric normal; a slope tilts away from it.
	CHECK(bumpNormal(glm::fvec2(0.0f)) == glm::fvec3(0.0f, 0.0f, 1.0f));
	const glm::fvec3 tilted = bumpNormal(glm::fvec2(1.0f, 0.0f), 1.0f);
	CHECK(tilted.x < 0.0f);
	CHECK(glm::length(tilted) == Catch::Approx(1.0f));
	CHECK(bumpNormalFromHeights(0.0f, 2.0f, 0.0f, 0.0f, 1.0f).x < 0.0f);

	// POM: zero height leaves the UV untouched; a constant height converges to the single-step
	// offset; a fully raised grazing edge is clipped when silhouette clipping is enabled.
	ParallaxSettings parallax;
	parallax.heightScale = 0.1f;
	const ParallaxResult flat = parallaxOcclusion(glm::fvec2(0.5f), glm::fvec3(0.5f, 0.0f, 1.0f),
		[](const glm::fvec2&) { return 0.0f; }, parallax);
	CHECK(flat.uv == glm::fvec2(0.5f));
	CHECK(flat.height == Catch::Approx(0.0f));
	const ParallaxResult constant = parallaxOcclusion(glm::fvec2(0.5f), glm::fvec3(0.5f, 0.0f, 1.0f),
		[](const glm::fvec2&) { return 0.5f; }, parallax);
	CHECK(constant.uv.x == Catch::Approx(0.525f).margin(1e-3f));
	CHECK(constant.height == Catch::Approx(0.5f));
	ParallaxSettings clippedSettings;
	clippedSettings.heightScale = 1.0f;
	clippedSettings.silhouetteClip = true;
	const ParallaxResult clipped = parallaxOcclusion(glm::fvec2(0.99f, 0.5f),
		glm::fvec3(1.0f, 0.0f, 1.0f), [](const glm::fvec2&) { return 1.0f; }, clippedSettings);
	CHECK(clipped.clipped);
	CHECK(clipped.occlusion == Catch::Approx(0.0f));

	// Shell layers interpolate the normal offset and retain more opacity near the base.
	const glm::vec3 normal(0.0f, 1.0f, 0.0f);
	ShellSettings shells;
	CHECK(shellOffset(normal, 0u, shells.layers, shells.thickness) == glm::vec3(0.0f));
	CHECK(shellOffset(normal, shells.layers - 1u, shells.layers, shells.thickness).y
	      == Catch::Approx(shells.thickness));
	CHECK(shellOpacity(0.8f, 0u, shells.layers, shells) >
	      shellOpacity(0.8f, shells.layers - 1u, shells.layers, shells));
}

TEST_CASE("Blinn-Phong, punctual/area shading and the LTC table have references",
	  "[material][lighting][ltc]")
{
	const SurfaceInputs surface = whiteSurface();
	const LightSet lights = whiteLight();
	const glm::vec3 blinn = shadeBlinnPhong(surface, lights, 32.0f, 0.5f);
	CHECK(std::isfinite(blinn.x));
	CHECK(blinn.x > 0.0f);
	SurfaceInputs unlit = surface;
	unlit.unlit = true;
	CHECK(shadeBlinnPhong(unlit, lights) == unlit.albedo);

	PunctualLight punctual;
	punctual.position = glm::vec3(0.0f, 2.0f, 0.0f);
	punctual.colour = glm::vec3(1.0f);
	punctual.range = 10.0f;
	const MaterialSample material;
	const glm::vec3 fromPoint = shadePunctual(surface, punctual, material);
	CHECK(std::isfinite(fromPoint.x));
	CHECK(fromPoint.x > 0.0f);
	punctual.range = 0.1f;
	CHECK(shadePunctual(surface, punctual, material) == glm::vec3(0.0f));

	AreaLight area;
	area.position = glm::vec3(0.0f, 2.0f, 0.0f);
	area.right = glm::vec3(1.0f, 0.0f, 0.0f);
	area.up = glm::vec3(0.0f, 0.0f, 1.0f);
	area.width = 2.0f;
	area.height = 2.0f;
	const glm::vec3 areaShaded = shadeArea(surface, area, material);
	CHECK(std::isfinite(areaShaded.x));
	CHECK(areaShaded.x > 0.0f);
	const glm::vec3 ltc = areaLightLtc(area, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
		glm::vec3(0.0f, 0.7f, 0.7f), 0.0f, 0.3f, glm::vec3(0.04f));
	CHECK(std::isfinite(ltc.x));
	CHECK(ltc.x > 0.0f);
	// A light entirely below the tangent plane contributes nothing.
	CHECK(areaLightLtc(area, glm::vec3(0.0f), glm::vec3(0.0f, -1.0f, 0.0f),
		glm::vec3(0.0f, -0.7f, 0.7f), 0.0f, 0.3f, glm::vec3(0.04f)) == glm::vec3(0.0f));
	const LtcMatrix ltcMatrix = LtcTable::defaultTable().lookup(0.5f, 0.5f);
	CHECK(std::isfinite(ltcMatrix.magnitude.x));
	CHECK(ltcMatrix.matrix[0][0] > 0.0f);
}

TEST_CASE("The Heitz LTC table, its packing and area-light LTC specular have references",
	  "[material][lighting][ltc][area]")
{
	const LtcTable& table = LtcTable::defaultTable();
	REQUIRE(table.data().size() == std::size_t(LtcTable::Size) * LtcTable::Size);
	// (roughness 0, N·V 1) is the smooth normal-incidence cell: normalised identity transform,
	// white-furnace magnitude 1 and no grazing term. The x axis is roughness; y is sqrt(1-N·V).
	const LtcMatrix smooth = table.lookup(0.0f, 1.0f);
	CHECK(smooth.matrix[0][0] == Catch::Approx(1.0f).margin(0.001f));
	CHECK(smooth.matrix[1][1] == Catch::Approx(1.0f));
	CHECK(smooth.matrix[2][2] < 0.001f);
	CHECK(smooth.magnitude.x == Catch::Approx(1.0f).margin(0.001f));
	CHECK(smooth.magnitude.y < 0.001f);
	// Roughness 1 loses single-scattering energy (magnitude < 1), and a grazing view with a
	// rough lobe has a non-zero Schlick grazing term.
	const LtcMatrix rough = table.lookup(1.0f, 1.0f);
	CHECK(rough.magnitude.x < smooth.magnitude.x);
	CHECK(rough.magnitude.x > 0.2f);
	const LtcMatrix grazingLobe = table.lookup(1.0f, 0.0f);
	CHECK(grazingLobe.magnitude.x > 0.5f);
	CHECK(grazingLobe.magnitude.y > 0.01f);

	// The GPU texel form: two float4s per cell, in the order `ltc_quad.hlsl` reconstructs.
	const std::vector<glm::fvec4> texels = ltcTableTexels();
	REQUIRE(texels.size() == table.data().size() * 2u);
	const LtcMatrix& first = table.data().front();
	CHECK(texels[0].x == Catch::Approx(first.matrix[0][0]));
	CHECK(texels[0].y == Catch::Approx(first.matrix[0][2]));
	CHECK(texels[0].z == Catch::Approx(first.matrix[2][0]));
	CHECK(texels[0].w == Catch::Approx(first.matrix[2][2]));
	CHECK(texels[1].x == Catch::Approx(first.magnitude.x));
	CHECK(texels[1].y == Catch::Approx(first.magnitude.y));
	CHECK(texels[1].z == Catch::Approx(0.0f));
	CHECK(texels[1].w == Catch::Approx(0.0f));

	AreaLight area;
	area.position = glm::vec3(0.0f, 2.0f, 0.0f);
	area.right = glm::vec3(1.0f, 0.0f, 0.0f);
	area.up = glm::vec3(0.0f, 0.0f, 1.0f);
	area.width = 2.0f;
	area.height = 2.0f;
	const glm::vec3 n(0.0f, 1.0f, 0.0f);
	const glm::vec3 v(0.0f, 0.7f, 0.7f);
	const glm::vec3 f0(0.04f);
	const glm::vec3 specular = areaLightLtcSpecular(area, glm::vec3(0.0f), n, v, 0.3f, f0);
	CHECK(std::isfinite(specular.x));
	CHECK(specular.x > 0.0f);
	// The fitted F0 and grazing terms weight the same polygon integral: a conductor with F0=1
	// is brighter than the dielectric, and the colour scales the whole result.
	CHECK(areaLightLtcSpecular(area, glm::vec3(0.0f), n, v, 0.3f, glm::vec3(1.0f)).x
		> specular.x);
	AreaLight red = area;
	red.colour = glm::vec3(1.0f, 0.0f, 0.0f);
	const glm::vec3 redSpecular = areaLightLtcSpecular(red, glm::vec3(0.0f), n, v, 0.3f, f0);
	CHECK(redSpecular.y == Catch::Approx(0.0f));
	CHECK(redSpecular.x == Catch::Approx(specular.x));
	// The LTC seam keeps its diffuse irradiance half and adds the LTC specular.
	const glm::vec3 combined = areaLightLtc(area, glm::vec3(0.0f), n, v, 0.0f, 0.3f, f0);
	CHECK(combined.x == Catch::Approx(areaLightRadiance(area, glm::vec3(0.0f), n).x
		+ specular.x));
	CHECK(areaLightLtc(area, glm::vec3(0.0f), -n, -v, 0.0f, 0.3f, f0) == glm::vec3(0.0f));
	// The CPU twin of the forward shader's area loop includes the albedo diffuse term.
	const SurfaceInputs surface = whiteSurface();
	const MaterialSample material;
	CHECK(shadeAreaLtc(surface, area, material).x > 0.0f);
}

TEST_CASE("Punctual lights shade as a set and ignore the sun's shadow",
	  "[material][lighting][punctual]")
{
	const SurfaceInputs surface = whiteSurface();
	const MaterialSample material;
	PunctualLight above;
	above.position = glm::vec3(0.0f, 2.0f, 0.0f);
	above.colour = glm::vec3(1.0f);
	above.range = 10.0f;
	const std::array<PunctualLight, 1> one { above };
	const std::array<PunctualLight, 2> two { above, above };

	// The set is the shader's punctual loop: empty contributes nothing, one light is
	// `shadePunctual`, two lights add.
	CHECK(shadePunctualLights(surface, std::span<const PunctualLight>(), material) == glm::vec3(0.0f));
	const glm::vec3 single = shadePunctual(surface, above, material);
	CHECK(single.x > 0.0f);
	CHECK(shadePunctualLights(surface, std::span<const PunctualLight>(one), material).x
		== Catch::Approx(single.x));
	CHECK(shadePunctualLights(surface, std::span<const PunctualLight>(two), material).x
		== Catch::Approx(single.x * 2.0f));

	// A light whose range cuts it off contributes zero, so the set stays zero.
	PunctualLight far = above;
	far.range = 0.1f;
	CHECK(shadePunctualLights(surface, std::span<const PunctualLight>(&far, 1u), material)
		== glm::vec3(0.0f));

	// A spot pointed at the surface lights it; pointed away it is outside its cone.
	PunctualLight spot = above;
	spot.kind = LightKind::Spot;
	spot.direction = glm::vec3(0.0f, -1.0f, 0.0f);
	CHECK(shadePunctual(surface, spot, material).x > 0.0f);
	spot.direction = glm::vec3(0.0f, 1.0f, 0.0f);
	CHECK(shadePunctual(surface, spot, material) == glm::vec3(0.0f));

	// `SurfaceInputs::shadow` is the sun's visibility: a punctual light must not inherit it.
	SurfaceInputs shadowed = surface;
	shadowed.shadow = 0.0f;
	CHECK(shadePunctual(shadowed, above, material).x == Catch::Approx(single.x));
	CHECK(shadePunctualLights(shadowed, std::span<const PunctualLight>(one), material).x
		== Catch::Approx(single.x));

	// An unlit surface contributes nothing per light: `shade`/`shadePbr` already return the albedo.
	SurfaceInputs unlit = surface;
	unlit.unlit = true;
	unlit.albedo = glm::vec3(0.25f, 0.5f, 0.75f);
	CHECK(shadePunctualLights(unlit, std::span<const PunctualLight>(two), material)
		== glm::vec3(0.0f));
}


TEST_CASE("An authored emissive is measured in reference whites of 100 nits",
"[material][emissive][lighting]")
{
	// The unit contract: `emissiveFactor * emissiveStrength` is in `EmissiveReferenceNits`.
	CHECK(EmissiveReferenceNits == Catch::Approx(100.0f));
	CHECK(MinEmitterNits == Catch::Approx(EmissiveReferenceNits));
	const glm::vec3 white(1.0f);
	const glm::vec3 radiance = emissiveRadiance(white, 1.0f);
	CHECK(radiance.x == Catch::Approx(100.0f));
	CHECK(emissiveRadiance(glm::vec3(0.5f, 0.25f, 0.0f), 2.0f).g == Catch::Approx(50.0f));
	// An authored white 1.0 at strength 1 is an emitter and clears the default bright-pass
	// threshold at exposure 1 (an unexposed scene), so it glows.
	CHECK(isEmitter(white, 1.0f));
	Lotte::Gfx::BloomSettings bloom;
	CHECK(Lotte::Gfx::bloomPrefilter(radiance, bloom, 1.0f).x > 0.0f);
	// In a scene metered at 100 nits the adapted exposure is 0.18 / 100: the same emitter lands
	// on middle grey and does not glow - an object as bright as the scene is not a light.
	const float adaptedExposure = 0.18f / 100.0f;
	CHECK(Lotte::Gfx::bloomPrefilter(radiance, bloom, adaptedExposure).x == Catch::Approx(0.0f));
	// Below the floor: a 0.005 white is half a nit - a tint on a surface, not a light.
	CHECK_FALSE(isEmitter(white, 0.005f));
	CHECK_FALSE(isEmitter(white, 1.0f, 200.0f));
	CHECK(isEmitter(white, 50.0f));
}
