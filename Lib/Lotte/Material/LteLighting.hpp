#ifndef LTELIGHTING_HPP
#define LTELIGHTING_HPP
/**
 * @file LteLighting.hpp
 * @brief Everything that lights a surface which is not the one directional light: punctual and area
 *        lights, the image-based-lighting seam and the probe seam.
 *
 * `Material::LightSet` (`LteShading.hpp`) holds the sun and the ambient term, which is everything
 * tier 0 needs. A *list* of punctual lights is not a `LightSet` member - this header includes
 * `LteShading.hpp`, not the other way round - but a `std::span<const PunctualLight>` the caller
 * hands to `shadePunctualLights`, which is the CPU twin of the shader's punctual loop.
 * The families above it each add a *kind* of light, and each one is a seam rather than
 * a new shading model - §5.2's rule that "everything from Blinn-Phong to Cook-Torrance is a variant
 * of this one function" applies to light types too:
 *
 * | Family | Seam | Reference |
 * |---|---|---|
 * | point and spot lights (§5.2) | `PunctualLight`, `incidentLight`, `shadePunctual`, `shadePunctualLights` | inverse-square with a range window and a spot cone |
 * | area lights (§5.2, LTC) | `AreaLight`, `rectangleSolidAngle`, `areaLightRadiance`, `areaLightSpecular` | the solid angle of a rectangle and the representative-point reference; the LTC transform/integral seam (`LtcTable`, `areaLightLtcSpecular`, `shadeAreaLtc`) is in `LteLtc.hpp` |
 * | image-based lighting (§5.2) | `EnvironmentLight` | the split-sum approximation, with `integrateBrdf` |
 * | irradiance probes and GI (§5.5) | `IrradianceField` | a constant field, the white-furnace reference every probe implementation is checked against |
 *
 * @section lte_lighting_seams What a seam means here
 *
 * An interface (`EnvironmentLight`, `IrradianceField`) has a *concrete* implementation in this
 * header that is exact for the degenerate case - a uniform environment, a constant field - so the
 * contract is executable today and a cubemap-backed or probe-backed implementation can be dropped in
 * without touching a caller. The roadmap's §1 rule is why: "an interface with no implementation and
 * no test is dead weight that no suite can see".
 *
 * @section lte_lighting_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the surface and the base BRDF | `shadePbr`, `SurfaceInputs`, `MaterialSample`, `shadingNormal` (`LteShading.hpp`) | a second shading entry point per light type |
 * | the extension F0 | `MaterialSample::dielectricF0` | another F0 parameter |
 * | the `[0, 1]` clamps | `Elv::Util::clamp01` | a private `clamp` |
 * | vectors and reflection | `glm` | a hand-rolled vector type |
 * | photometric units (§5.2) | `PhotometricUnit`, `coneSolidAngle`, `lumenToCandela`, `photometricIntensity`, `lightIntensity` | a lumen/lux conversion in every importer |
 * | the ambient-occlusion combine (§5.4) | `multiBounceAO` (coloured multi-bounce cubic, `pbr_shading.hlsl` twin), `specularOcclusion`, `horizonFade` | a second AO model in each shader or caller |
 *
 * The *cluster grid* (`GFX/LteLightClusters.hpp`) decides which of these lights a cell has to
 * consider; this header only says what a light contributes once it is in the list.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

namespace Lotte {
namespace Material {

/** @brief The punctual light types a forward renderer can carry. */
enum class LightKind : std::uint8_t {
	Point, ///< Radiates in every direction.
	Spot   ///< Radiates inside a cone around @ref PunctualLight::direction.
};

/**
 * @brief The photometric unit a light's intensity is authored in (§5.2).
 *
 * @section lte_lighting_units The unit convention
 *
 * One renderer radiance unit is **one nit** (cd/m²): the value a shader multiplies through
 * `albedo / pi` and the value `Elv::Util::rec709Luminance` reads from the HDR image are the same
 * number, which is what lets `GFX/LteAutoExposure`'s EV100 helpers meter a photometric rig. With
 * that convention three of the five units convert with factor 1 and only lumen needs the emitter's
 * solid angle:
 *
 * | Unit | Meaning | Renderer intensity |
 * |---|---|---|
 * | `Radiance` | radiance at unit distance, unitless (the historical `PunctualLight` meaning) | `value` |
 * | `Lux` | illuminance, directional lights (lm/m²) | `value` - a white Lambertian reads `value / pi` nits |
 * | `Candela` | luminous intensity, point and spot lights (lm/sr) | `value` - the irradiance at 1 m is `value` lux |
 * | `Lumen` | luminous flux, point and spot lights (lm) | `value / solidAngle`: `4*pi` for a point, `coneSolidAngle(outerConeRadians)` for a spot |
 * | `Nit` | luminance of an emitter (cd/m²) | `value` |
 *
 * Convert **once**, where the value enters the renderer (a glTF light, a `.lss` light record, a
 * hand-built rig): `photometricIntensity` for a bare number, `lightIntensity` for a
 * @ref PunctualLight. Nothing downstream of that converts again, and the shader sees the same
 * number the CPU reference does.
 */
enum class PhotometricUnit : std::uint8_t {
	Radiance, ///< Unitless radiance at unit distance; the historical meaning.
	Lux,      ///< Illuminance (lm/m2), directional lights.
	Candela,  ///< Luminous intensity (lm/sr), point and spot lights.
	Lumen,    ///< Luminous flux (lm), point and spot lights; divided by the emitter's solid angle.
	Nit       ///< Luminance (cd/m2), emitters.
};

/**
 * @brief One point or spot light, in the units the attenuation below expects.
 *
 * `range` is a *cut-off*, not a physical falloff: the light's contribution is windowed to zero at
 * that distance so a scene can bound its light count, which is what a clustered renderer needs. A
 * range of zero means "no cut-off", and the inverse-square is then unbounded - correct, and
 * unusable in a real scene.
 */
struct PunctualLight {
	/// @brief Point or spot.
	LightKind kind = LightKind::Point;
	/// @brief World-space position.
	glm::vec3 position { 0.0f };
	/// @brief Direction the cone points along (spot only); normalized by the reference.
	glm::vec3 direction { 0.0f, -1.0f, 0.0f };
	/// @brief Linear radiance at unit distance, per channel.
	glm::vec3 colour { 1.0f, 1.0f, 1.0f };
	/// @brief Multiplier on @ref colour; the light's "intensity" knob.
	float intensity = 1.0f;
	/// @brief The unit @ref intensity is authored in; `PhotometricUnit::Radiance` (unitless) by
	///        default, so a light built before units existed keeps its meaning. Read it through
	///        @ref lightIntensity, not raw, once a caller may author photometric values.
	PhotometricUnit unit = PhotometricUnit::Radiance;
	/// @brief Distance at which the light is cut off; `0` disables the cut-off.
	float range = 10.0f;
	/// @brief Angle at which a spot reaches full intensity, in radians.
	float innerConeRadians = 0.35f;
	/// @brief Angle at which a spot reaches zero, in radians.
	float outerConeRadians = 0.5f;
};

/**
 * @brief Solid angle of a cone with half angle @p halfAngleRadians, in steradians.
 * @return `2 * pi * (1 - cos(theta))`, clamped to `[0, pi]`; `4 * pi` at a half angle of `pi`.
 */
[[nodiscard]] inline float coneSolidAngle(float halfAngleRadians) noexcept
{
	const float clamped = std::clamp(halfAngleRadians, 0.0f, kPi);
	return 2.0f * kPi * (1.0f - std::cos(clamped));
}

/**
 * @brief Luminous intensity (candela) of @p lumens emitted into @p solidAngle steradians.
 * @return `lumens / solidAngle`; `0` when the solid angle is not positive.
 */
[[nodiscard]] inline float lumenToCandela(float lumens, float solidAngle) noexcept
{
	return solidAngle > 1e-6f ? lumens / solidAngle : 0.0f;
}

/**
 * @brief The renderer's intensity for a photometric @p value, converted once at the boundary.
 * @param value The authored number.
 * @param unit The unit it is in.
 * @param solidAngle Steradians the emitter covers; read only for `PhotometricUnit::Lumen`
 *        (`4 * pi` for a point light, `coneSolidAngle(outerConeRadians)` for a spot).
 * @return `value` for every unit but lumen, `lumenToCandela(value, solidAngle)` for lumen.
 *
 * The table in @ref PhotometricUnit is why the other four are the identity: the renderer's
 * radiance unit is one nit, so lux (at normal incidence), candela (at one metre) and nit are
 * the numbers the shader already multiplies by.
 */
[[nodiscard]] inline float photometricIntensity(float value, PhotometricUnit unit,
		float solidAngle) noexcept
{
	return unit == PhotometricUnit::Lumen ? lumenToCandela(value, solidAngle) : value;
}

/**
 * @brief The renderer-space intensity of @p light: @ref PunctualLight::intensity in its unit.
 * @param light The light; its kind and outer cone give a lumen value its solid angle.
 * @return `photometricIntensity(light.intensity, light.unit, solidAngle)`, where the solid angle
 *         is `coneSolidAngle(light.outerConeRadians)` for a spot and `4 * pi` for a point.
 *
 * @ref incidentLight, @ref shadePunctual and the probe packer read this, so a light authored in
 * lumens lights the scene exactly as the same luminous intensity in candela would.
 */
[[nodiscard]] inline float lightIntensity(const PunctualLight& light) noexcept
{
	const float solidAngle = light.kind == LightKind::Spot
		? coneSolidAngle(light.outerConeRadians) : 4.0f * kPi;
	return photometricIntensity(light.intensity, light.unit, solidAngle);
}

/** @brief What one light sends towards one surface point. */
struct IncidentLight {
	/// @brief Unit vector **from** the surface **towards** the light.
	glm::vec3 direction { 0.0f, 1.0f, 0.0f };
	/// @brief Linear radiance arriving along @ref direction; zero when cut off by range or cone.
	glm::vec3 radiance { 0.0f, 0.0f, 0.0f };
};

/**
 * @brief Inverse-square falloff with a smooth cut-off at @p range.
 * @param distance Distance from the light to the surface, in world units.
 * @param range Cut-off distance; `0` or negative means no cut-off.
 * @return `1/d²` windowed by `(1 - (d/range)^4)²`, which reaches exactly zero at the cut-off.
 *
 * The window is the standard one because it is the only cheap curve that is 1 at the light, 0 at the
 * range and continuous in between - a hard `step` would make a moving light pop, and an un-windowed
 * inverse square would make a scene's light count unbounded. The `d²` is floored at `1e-4` so a
 * surface touching the light does not get an infinite radiance.
 */
[[nodiscard]] inline float rangeAttenuation(float distance, float range) noexcept
{
	const float squared = std::max(distance * distance, 1e-4f);
	if (range <= 0.0f) {
		return 1.0f / squared;
	}
	if (distance >= range) {
		return 0.0f;
	}
	const float ratio = distance / range;
	const float window = 1.0f - ratio * ratio * ratio * ratio;
	return window * window / squared;
}

/**
 * @brief The spot cone's angular falloff.
 * @param light The spot light.
 * @param directionToSurface Unit vector from the light towards the surface.
 * @return `1` inside the inner cone, `0` outside the outer cone, smoothstepped between.
 */
[[nodiscard]] inline float spotConeFactor(const PunctualLight& light,
										  const glm::vec3& directionToSurface) noexcept
{
	if (light.kind != LightKind::Spot) {
		return 1.0f;
	}
	const float cosine = glm::dot(glm::normalize(light.direction), directionToSurface);
	const float outer = std::cos(std::clamp(light.outerConeRadians, 0.0f, kPi));
	const float inner = std::cos(std::clamp(light.innerConeRadians, 0.0f, light.outerConeRadians));
	if (cosine <= outer) {
		return 0.0f;
	}
	if (cosine >= inner) {
		return 1.0f;
	}
	const float t = (cosine - outer) / std::max(inner - outer, 1e-6f);
	return t * t * (3.0f - 2.0f * t);
}

/**
 * @brief What one punctual light sends towards a surface point.
 * @param light The light.
 * @param worldPosition The surface point.
 * @return The direction towards the light and the arriving radiance; a zero radiance means the
 *         point is outside the light's range or cone.
 */
[[nodiscard]] inline IncidentLight incidentLight(const PunctualLight& light,
												 const glm::vec3& worldPosition) noexcept
{
	IncidentLight result;
	const glm::vec3 offset = light.position - worldPosition;
	const float distance = glm::length(offset);
	if (distance <= 1e-6f) {
		result.direction = glm::vec3(0.0f, 1.0f, 0.0f);
		return result;
	}
	result.direction = offset / distance;
	const float attenuation = rangeAttenuation(distance, light.range);
	const float cone = spotConeFactor(light, -result.direction);
	// The authored intensity in the renderer's units: a lumen value divides by the emitter's
	// solid angle here and nowhere else.
	result.radiance = light.colour * (lightIntensity(light) * attenuation * cone);
	return result;
}


/**
 * @brief One rectangular area light, the LTC seam's input.
 *
 * The plane is `position + s * right + t * up` with `s` in `[-width/2, width/2]` and `t` in
 * `[-height/2, height/2]`; `right` and `up` need not be unit length, but they must be perpendicular
 * to each other and to the emitter's normal for the solid angle below to be the rectangle's.
 */
struct AreaLight {
	/// @brief Centre of the rectangle.
	glm::vec3 position { 0.0f };
	/// @brief Half-width axis; scaled by @ref width.
	glm::vec3 right { 1.0f, 0.0f, 0.0f };
	/// @brief Half-height axis; scaled by @ref height.
	glm::vec3 up { 0.0f, 1.0f, 0.0f };
	/// @brief Emitted radiance, per channel.
	glm::vec3 colour { 1.0f, 1.0f, 1.0f };
	/// @brief Extent along @ref right.
	float width = 1.0f;
	/// @brief Extent along @ref up.
	float height = 1.0f;
};

/**
 * @brief The solid angle a rectangle subtends at a point, in steradians.
 * @param light The rectangle.
 * @param worldPosition Point to measure from.
 * @return The solid angle; `0` when the point is on the plane.
 *
 * Van Oosterom and Strackee's formula: the four corner directions `v_i` give
 * `Omega = sum_i acos( (v_i . v_{i+1}) / (|v_i| |v_{i+1}|) )` (signed by the winding). It is the
 * exact quantity an LTC integral needs, and it is the reason a large light gets a soft, wide
 * highlight while a small one is a point.
 */
[[nodiscard]] inline float rectangleSolidAngle(const AreaLight& light,
											   const glm::vec3& worldPosition) noexcept
{
	const glm::vec3 right = light.right * (0.5f * light.width);
	const glm::vec3 up = light.up * (0.5f * light.height);
	const glm::vec3 corners[4] {
		light.position - right - up - worldPosition,
		light.position + right - up - worldPosition,
		light.position + right + up - worldPosition,
		light.position - right + up - worldPosition,
	};
	float total = 0.0f;
	for (int index = 0; index < 4; ++index) {
		const glm::vec3 a = corners[index];
		const glm::vec3 b = corners[(index + 1) % 4];
		const float denominator = glm::length(a) * glm::length(b);
		if (denominator <= 1e-6f) {
			return 0.0f;
		}
		total += std::acos(std::clamp(glm::dot(a, b) / denominator, -1.0f, 1.0f));
	}
	return std::abs(total);
}

/**
 * @brief The radiance a rectangle sends to a surface point, by the representative-point method.
 * @param light The rectangle.
 * @param worldPosition The surface point.
 * @param normal Unit surface normal.
 * @return `colour * cos(theta) * Omega / pi`, the diffuse part of the exact integral.
 *
 * The representative point is the closest point of the rectangle clamped into its extent, which
 * is exact for a point on the emitter's axis and a visual approximation elsewhere. This diffuse
 * factor is shared by the representative-point reference and the LTC seam (`LteLtc.hpp`), where
 * `areaLightLtcSpecular` replaces the closest-point specular half with the transformed-cosine
 * polygon integral.
 */
[[nodiscard]] inline glm::vec3 areaLightRadiance(const AreaLight& light,
												 const glm::vec3& worldPosition,
												 const glm::vec3& normal) noexcept
{
	const glm::vec3 rightAxis = glm::normalize(light.right);
	const glm::vec3 upAxis = glm::normalize(light.up);
	const glm::vec3 offset = worldPosition - light.position;
	const float halfWidth = 0.5f * light.width;
	const float halfHeight = 0.5f * light.height;
	const float s = std::clamp(glm::dot(offset, rightAxis), -halfWidth, halfWidth);
	const float t = std::clamp(glm::dot(offset, upAxis), -halfHeight, halfHeight);
	const glm::vec3 closest = light.position + rightAxis * s + upAxis * t;
	const glm::vec3 toLight = closest - worldPosition;
	const float distance = glm::length(toLight);
	if (distance <= 1e-6f) {
		return glm::vec3(0.0f);
	}
	const float cosine = Elv::Util::clamp01(glm::dot(glm::normalize(normal), toLight / distance));
	const float solidAngle = rectangleSolidAngle(light, worldPosition);
	return light.colour * (cosine * solidAngle * kPiInverse);
}

/**
 * @brief Shades one punctual light using the shipping GGX model.
 * @param surface Fragment inputs.
 * @param light Point/spot light.
 * @param material Metallic-roughness pair.
 * @return GGX radiance; zero outside the light's range or cone.
 *
 * `SurfaceInputs::shadow` is the **directional** term's visibility: `lambert.frag.hlsl` scales the
 * sun by its cascade map and every punctual light by its own point/spot map, so a punctual light
 * must not inherit the sun's shadow and the field is neutralised here.
 */
[[nodiscard]] inline glm::vec3 shadePunctual(const SurfaceInputs& surface,
					      const PunctualLight& light,
					      const MaterialSample& material) noexcept
{
	const IncidentLight incident = incidentLight(light, surface.worldPosition);
	if (incident.radiance == glm::vec3(0.0f)) return glm::vec3(0.0f);
	SurfaceInputs lit = surface;
	lit.shadow = 1.0f;
	LightSet set;
	set.directional.direction = incident.direction;
	set.directional.colour = incident.radiance;
	return shadePbr(lit, set, material);
}

/**
 * @brief Sums @ref shadePunctual over a list of lights: the CPU twin of the shader's punctual loop.
 * @param surface Fragment inputs.
 * @param lights The lights one fragment has to consider: the cluster list of its cell
 *        (`assignLightsToClusters` in `GFX/LteLightClusters.hpp`), or the bounded array when no
 *        cluster grid is bound (`clusterGrid.w == 0` in `lambert.frag.hlsl`).
 * @param material Metallic-roughness pair.
 * @return The sum over @p lights; zero for an empty list.
 *
 * The twin of the `for (slot = 0; slot < lightCount; ++slot)` loop in `lambert.frag.hlsl`: every
 * light is @ref shadePunctual (inverse-square, range window, spot cone, the shipping GGX lobe) and
 * the contributions add, with no normalisation. An **unlit** surface contributes nothing here:
 * @ref shade / @ref shadePbr already return `surface.albedo` for it, so a caller composing
 * `shadePbr(...) + shadePunctualLights(...)` does not get the albedo twice. The shader's per-light
 * `pointVisibility`/`spotVisibility` shadow factors are not part of this reference - the CPU half
 * of those maps is `PointShadowMap`/`SpotShadowMap` (`GFX/LteShadowMap.hpp`).
 */
[[nodiscard]] inline glm::vec3 shadePunctualLights(const SurfaceInputs& surface,
						   std::span<const PunctualLight> lights,
						   const MaterialSample& material) noexcept
{
	if (surface.unlit) {
		return glm::vec3(0.0f);
	}
	glm::vec3 total(0.0f);
	for (const PunctualLight& light : lights) {
		total += shadePunctual(surface, light, material);
	}
	return total;
}

[[nodiscard]] inline glm::vec3 areaLightSpecular(const AreaLight& light,
		const glm::vec3& worldPosition, const glm::vec3& normal,
		const glm::vec3& viewDirection, float metallic, float roughness,
		const glm::vec3& f0) noexcept;

/**
 * @brief Shades one rectangular area light through `areaLightRadiance`/`areaLightSpecular`.
 * @param surface Fragment inputs.
 * @param light Rectangle light.
 * @param material Metallic-roughness pair.
 * @return Diffuse plus GGX representative-point specular; `shadeAreaLtc` (`LteLtc.hpp`) is the
 *         LTC polygon-integral twin used by the forward shader.
 */
[[nodiscard]] inline glm::vec3 shadeArea(const SurfaceInputs& surface,
					  const AreaLight& light,
					  const MaterialSample& material) noexcept
{
	const glm::vec3 n = shadingNormal(surface);
	const glm::fvec3 albedo = glm::max(surface.albedo, glm::vec3(0.0f));
	const glm::vec3 f0 = glm::mix(
		glm::clamp(material.dielectricF0, glm::vec3(0.0f), glm::vec3(1.0f)),
		albedo, Elv::Util::clamp01(material.metallic));
	const glm::vec3 diffuse = albedo * (1.0f - Elv::Util::clamp01(material.metallic))
		* areaLightRadiance(light, surface.worldPosition, n);
	return diffuse + areaLightSpecular(light, surface.worldPosition, n,
		glm::normalize(surface.viewDirection), material.metallic, material.roughness, f0);
}

/**
 * @brief The specular half of the rectangular-light seam, evaluated at the representative point.
 * @param light The rectangle.
 * @param worldPosition Surface point.
 * @param normal Unit surface normal.
 * @param viewDirection Unit vector towards the eye.
 * @param metallic,roughness The material pair.
 * @param f0 Fresnel reflectance at normal incidence.
 * @return The GGX specular radiance weighted by the exact rectangle solid angle.
 *
 * This is the representative-point reference kept for comparison; the full linearly-transformed
 * cosine formulation (`LtcTable`, `areaLightLtcSpecular`, `shadeAreaLtc`) lives in `LteLtc.hpp`
 * and uses the same `AreaLight`/`areaLightRadiance` geometry with a table lookup and polygon
 * integral instead of the closest-point GGX lobe.
 */
[[nodiscard]] inline glm::vec3 areaLightSpecular(const AreaLight& light,
		const glm::vec3& worldPosition, const glm::vec3& normal,
		const glm::vec3& viewDirection, float metallic, float roughness,
		const glm::vec3& f0) noexcept
{
	const glm::vec3 rightAxis = glm::normalize(light.right);
	const glm::vec3 upAxis = glm::normalize(light.up);
	const glm::vec3 offset = worldPosition - light.position;
	const float halfWidth = 0.5f * light.width;
	const float halfHeight = 0.5f * light.height;
	const float s = std::clamp(glm::dot(offset, rightAxis), -halfWidth, halfWidth);
	const float t = std::clamp(glm::dot(offset, upAxis), -halfHeight, halfHeight);
	const glm::vec3 closest = light.position + rightAxis * s + upAxis * t;
	const glm::vec3 toLight = closest - worldPosition;
	const float distance = glm::length(toLight);
	if (distance <= 1e-6f) {
		return glm::vec3(0.0f);
	}
	const glm::vec3 l = toLight / distance;
	const glm::vec3 n = glm::normalize(normal);
	const float nDotL = Elv::Util::clamp01(glm::dot(n, l));
	const float nDotV = Elv::Util::clamp01(glm::dot(n, viewDirection));
	if (nDotL <= 0.0f || nDotV <= 0.0f) {
		return glm::vec3(0.0f);
	}
	const glm::vec3 h = glm::normalize(viewDirection + l);
	const float nDotH = Elv::Util::clamp01(glm::dot(n, h));
	(void)metallic;
	const float vDotH = Elv::Util::clamp01(glm::dot(viewDirection, h));
	const float alpha = ggxAlpha(roughness);
	const float distribution = distributionGgx(nDotH, alpha);
	const float visibility = visibilitySmithGgx(nDotV, nDotL, alpha);
	const glm::vec3 fresnel(fresnelSchlick(vDotH, f0.x), fresnelSchlick(vDotH, f0.y),
				fresnelSchlick(vDotH, f0.z));
	const float solidAngle = rectangleSolidAngle(light, worldPosition);
	return light.colour * ((fresnel * (distribution * visibility)) *
		(nDotL * solidAngle));
}



// `integrateBrdf` and the multiple-scattering compensation now live in `LteShading.hpp`: the
// direct lobe needs them as much as the split-sum path does, and `shadePbr` is there.

/**
 * @brief The image-based-lighting seam: what an environment sends along a direction.
 *
 * Two lookups, because that is what the split-sum approximation needs: the diffuse irradiance
 * (already convolved, so it takes a normal) and the prefiltered specular radiance (a reflection
 * vector and a roughness, already convolved per level). A cubemap-backed implementation binds the
 * two maps; `ConstantEnvironment` is the degenerate one this header ships, and it is what a white
 * furnace test uses.
 */
class EnvironmentLight {
public:
	/// @brief Virtual destructor for the polymorphic seam.
	virtual ~EnvironmentLight() = default;
	/**
	 * @brief Diffuse irradiance along a normal.
	 * @param normal Unit surface normal.
	 * @return The irradiance `E(n)`; a white Lambertian surface returns this as its radiance.
	 */
	[[nodiscard]] virtual glm::vec3 irradiance(const glm::vec3& normal) const = 0;
	/**
	 * @brief Prefiltered specular radiance for a reflection direction.
	 * @param reflection Unit reflection vector.
	 * @param roughness Perceptual roughness the level was convolved for.
	 * @return The radiance arriving along @p reflection.
	 */
	[[nodiscard]] virtual glm::vec3 prefiltered(const glm::vec3& reflection,
												float roughness) const = 0;
	/**
	 * @brief The split-sum BRDF pair for one `N·V` and roughness.
	 * @param nDotV `clamp(N·V, 0, 1)`.
	 * @param roughness Perceptual roughness in `[0, 1]`.
	 * @return `(scale, bias)`; default uses the analytic fit from @ref integrateBrdf.
	 */
	[[nodiscard]] virtual glm::fvec2 brdf(float nDotV, float roughness) const noexcept
	{
		return integrateBrdf(nDotV, roughness);
	}
	/**
	 * @brief The directional albedo `r(N·V, roughness)` of the single-scatter specular lobe.
	 * @param nDotV `clamp(N·V, 0, 1)`.
	 * @param roughness Perceptual roughness in `[0, 1]`.
	 * @return `r`, clamped to at least @ref kMinSpecularEnergy.
	 *
	 * The quantity @ref specularMultiscatterScale divides by. The default is the analytic fit's
	 * `scale + bias` (@ref specularDirectionalAlbedo, the `F0 = 1` case); a LUT-backed
	 * environment returns its table's `x + y` so the CPU reference matches the shader, which reads
	 * the same sum out of the BRDF LUT texture.
	 */
	[[nodiscard]] virtual float specularEnergy(float nDotV, float roughness) const noexcept
	{
		return specularDirectionalAlbedo(nDotV, roughness);
	}
};

/**
 * @brief A uniform environment: radiance is the same in every direction.
 *
 * `irradiance()` returns **radiance**, not the raw `E(n)` integral: `E(n) / pi`. That is what an
 * irradiance map stores (a clamped-cosine convolution divided by `pi`), and it is why a white
 * Lambertian surface under a uniform environment of radiance `L` returns exactly `L` rather than
 * `pi L` - the white furnace `[ibl]` asserts.
 */
class ConstantEnvironment final : public EnvironmentLight {
public:
	/** @brief Builds a uniform environment of @p radiance. */
	explicit ConstantEnvironment(const glm::vec3& radiance = glm::vec3(0.0f)) noexcept
		: radiance_(radiance)
	{
	}
	/** @brief The uniform radiance. */
	[[nodiscard]] const glm::vec3& radiance() const noexcept { return radiance_; }

	/**
	 * @brief The diffuse lookup: the radiance a white Lambertian surface reflects.
	 *
	 * `E(n) / pi = L` for a uniform environment, which is what keeps this term in the same units as
	 * `LightSet::ambient` (radiance) and what makes a white surface under a white sky return white.
	 */
	[[nodiscard]] glm::vec3 irradiance(const glm::vec3& normal) const override
	{
		(void)normal;
		return radiance_;
	}
	/** @brief Every direction and every roughness returns the same radiance. */
	[[nodiscard]] glm::vec3 prefiltered(const glm::vec3& reflection, float roughness) const override
	{
		(void)reflection;
		(void)roughness;
		return radiance_;
	}

private:
	glm::vec3 radiance_ { 0.0f };
};

/**
 * @brief Coloured multi-bounce ambient occlusion: what an occluded surface still receives from
 *        the light it bounces off itself (§5.4).
 * @param occlusion Diffuse AO in `[0, 1]`; `1` is unoccluded.
 * @param albedo Linear surface albedo: the colour the occluded light bounces off.
 * @return Per-channel visibility in `[0, 1]`: exactly `1` at `occlusion == 1`, exactly `0` at
 *         `occlusion == 0`.
 *
 * Jimenez, Wu, Pesce & Jarabo, "Practical Realtime Strategies for Accurate Indirect Occlusion"
 * (SIGGRAPH 2016 course): `((a ao + b) ao + c) ao` with `a = 2.0404 albedo - 0.3324`,
 * `b = -4.7951 albedo + 0.6417`, `c = 2.7552 albedo + 0.6903`. The cubic replaces the scalar AO in
 * the ambient combine: a white cavity at `ao = 0.2` keeps 0.54 (the light bounces), a black one
 * 0.16 (it absorbs), and because the factor is per channel a red wall's crevice picks up the red
 * bounce instead of only darkening. The fit is normalised by its `ao == 1` value so an occlusion
 * of `1` - every material without an occlusion map - multiplies the ambient term by exactly 1.
 */
[[nodiscard]] inline glm::vec3 multiBounceAO(float occlusion, const glm::vec3& albedo) noexcept
{
	const float ao = Elv::Util::clamp01(occlusion);
	const glm::vec3 reflectance = glm::clamp(albedo, glm::vec3(0.0f), glm::vec3(1.0f));
	const glm::vec3 a = 2.0404f * reflectance - glm::vec3(0.3324f);
	const glm::vec3 b = -4.7951f * reflectance + glm::vec3(0.6417f);
	const glm::vec3 c = 2.7552f * reflectance + glm::vec3(0.6903f);
	const glm::vec3 open = a + b + c;
	const glm::vec3 factor = ((a * ao + b) * ao + c) * ao;
	return glm::clamp(factor / open, glm::vec3(0.0f), glm::vec3(1.0f));
}

/**
 * @brief Lagarde's specular occlusion factor: how much of an indirect reflection the diffuse
 *        ambient occlusion should hide (§5.4).
 * @param nDotV `dot(shadingNormal, viewDirection)`; clamped to `[0, 1]`.
 * @param ambientOcclusion Diffuse AO in `[0, 1]`; `1` is unoccluded.
 * @param roughness Perceptual roughness in `[0, 1]`.
 * @return `saturate(pow(nDotV + ao, exp2(-16 * roughness - 1)) - 1 + ao)`.
 *
 * "Moving Frostbite to PBR" §5.6.2: a mirror-like reflection is occluded nearly as much as the
 * ambient term at normal incidence and much less at grazing angles, where the reflection leaves
 * the surface sideways and the occluders the AO saw are not in its way. The exponent
 * `2^(-16 r - 1)` is 0.5 at roughness 0 (the factor reduces to `ao`) and ~0 at roughness 1 (the
 * factor is the diffuse AO itself, which is right for a diffuse-looking reflection). `ao == 1`
 * gives exactly 1, so a caller without AO keeps every earlier result.
 */
[[nodiscard]] inline float specularOcclusion(float nDotV, float ambientOcclusion,
		float roughness) noexcept
{
	const float ao = Elv::Util::clamp01(ambientOcclusion);
	const float view = Elv::Util::clamp01(nDotV);
	const float exponent = std::exp2(-16.0f * Elv::Util::clamp01(roughness) - 1.0f);
	return Elv::Util::clamp01(std::pow(view + ao, exponent) - 1.0f + ao);
}

/**
 * @brief Russell's horizon fade for normal-mapped reflections: `saturate(1 + dot(R, N))^2`.
 * @param reflection The reflection vector the environment is sampled along
 *        (`reflect(-viewDirection, shadingNormal)`).
 * @param geometricNormal The unperturbed geometric normal.
 * @return `1` when the reflection stays in the geometric normal's hemisphere, falling to `0` as it
 *         dips below the horizon the geometry actually presents.
 *
 * "Horizon Occlusion for Normal Mapped Reflections" (Russell 2015): a normal map that bends the
 * shading normal can leave the reflection vector pointing *below* the surface the geometry
 * presents, where the environment lookup reads the hemisphere the diffuse AO has just darkened -
 * the reflection light leak. For an unbent normal `dot(reflect(-v, n), n)` is `n.v >= 0`, so the
 * fade is `1` and nothing changes.
 */
[[nodiscard]] inline float horizonFade(const glm::vec3& reflection,
		const glm::vec3& geometricNormal) noexcept
{
	const float horizon = Elv::Util::clamp01(1.0f + glm::dot(reflection, geometricNormal));
	return horizon * horizon;
}

/**
 * @brief The IBL shading term: split-sum diffuse plus split-sum specular.
 * @param surface The fragment; `viewDirection` is required.
 * @param material The metallic-roughness pair (its `dielectricF0` is honoured).
 * @param environment The environment to sample.
 * @param ambientOcclusion Diffuse ambient occlusion in `[0, 1]`; scales the diffuse term directly
 *        and the specular term by @ref specularOcclusion. `1` (the default) leaves both alone.
 * @return Linear radiance from the environment, in the same units as the ambient term of
 *         @ref shadePbr.
 *
 * `albedo (1 - metallic) E(n) + prefiltered(reflect(-v, n)) (F0 * scale + bias)`, the diffuse
 * times `ao`, the specular times `specularOcclusion(n.v, ao, roughness) * horizonFade(reflect(-v,
 * n), geometricNormal)`. The diffuse term carries no `1/pi` for the same reason the ambient term
 * does not: `E(n)` is the *irradiance*, and a white Lambertian surface under it returns exactly
 * `E(n)`. With a white uniform environment and a white metal at low roughness the whole expression
 * is 1, which is the white furnace `[ibl]` asserts - at `ao == 1` and a flat normal, which is the
 * default.
 */
[[nodiscard]] inline glm::vec3 shadeEnvironment(const SurfaceInputs& surface,
												const MaterialSample& material,
												const EnvironmentLight& environment,
												float ambientOcclusion = 1.0f) noexcept
{
	if (surface.unlit) {
		return surface.albedo;
	}
	const float metallic = Elv::Util::clamp01(material.metallic);
	const glm::vec3 albedo = glm::max(surface.albedo, glm::vec3(0.0f));
	const glm::vec3 n = shadingNormal(surface);
	const glm::vec3 v = glm::normalize(surface.viewDirection);
	const glm::fvec3 f0 =
		glm::mix(glm::clamp(material.dielectricF0, glm::vec3(0.0f), glm::vec3(1.0f)), albedo,
				 metallic);
	const float ao = Elv::Util::clamp01(ambientOcclusion);

	const glm::vec3 diffuse = albedo * (1.0f - metallic) * environment.irradiance(n) * ao;
	const float nDotV = Elv::Util::clamp01(glm::dot(n, v));
	const glm::fvec2 brdf = environment.brdf(nDotV, material.roughness);
	const glm::vec3 reflection = glm::reflect(-v, n);
	// The split-sum pair is the single-scatter lobe, so the multiple-scattering compensation
	// scales it by `1 + f0 (1/r - 1)` with the environment's own directional albedo `r`. The
	// specular occlusion and the horizon fade (§5.4) keep the reflection from leaking through the
	// surfaces the diffuse AO darkened.
	const glm::vec3 specular = environment.prefiltered(reflection, material.roughness)
		* (f0 * brdf.x + glm::vec3(brdf.y))
		* specularMultiscatterScale(f0, environment.specularEnergy(nDotV, material.roughness))
		* specularOcclusion(nDotV, ao, material.roughness)
		* horizonFade(reflection, surface.geometricNormal);
	return diffuse + specular;
}

/**
 * @brief The probe seam (§5.5): irradiance at a point, for any normal.
 *
 * Radiance cascades and DDGI probes both answer this question; an `IrradianceField` is the contract
 * a diffuse GI consumer needs and nothing more, which is why it is one function.
 * `ConstantIrradiance` is the degenerate implementation every probe implementation is compared
 * against.
 */
class IrradianceField {
public:
	/// @brief Virtual destructor for the polymorphic seam.
	virtual ~IrradianceField() = default;
	/**
	 * @brief Irradiance arriving at a point from the hemisphere around a normal.
	 * @param position World-space point.
	 * @param normal Unit surface normal.
	 * @return The irradiance; a white Lambertian surface returns it unchanged.
	 */
	[[nodiscard]] virtual glm::vec3 irradiance(const glm::vec3& position,
											   const glm::vec3& normal) const = 0;
};

/** @brief A field that is the same everywhere: the white-furnace probe. */
class ConstantIrradiance final : public IrradianceField {
public:
	/** @brief Builds a constant field of @p irradiance. */
	explicit ConstantIrradiance(const glm::vec3& irradiance = glm::vec3(0.0f)) noexcept
		: irradiance_(irradiance)
	{
	}
	/** @brief The constant irradiance. */
	[[nodiscard]] const glm::vec3& value() const noexcept { return irradiance_; }

	/** @brief Ignores the position and the normal. */
	[[nodiscard]] glm::vec3 irradiance(const glm::vec3& position,
									   const glm::vec3& normal) const override
	{
		(void)position;
		(void)normal;
		return irradiance_;
	}

private:
	glm::vec3 irradiance_ { 0.0f };
};

/**
 * @brief The diffuse term a probe contributes: `albedo (1 - metallic) * E(x, n)`.
 * @param surface The fragment.
 * @param material The metallic-roughness pair.
 * @param field The probe field to sample.
 * @return Linear radiance, added to whatever the punctual and ambient terms produce.
 */
[[nodiscard]] inline glm::vec3 shadeIrradiance(const SurfaceInputs& surface,
											   const MaterialSample& material,
											   const IrradianceField& field) noexcept
{
	if (surface.unlit) {
		return surface.albedo;
	}
	const float metallic = Elv::Util::clamp01(material.metallic);
	const glm::vec3 albedo = glm::max(surface.albedo, glm::vec3(0.0f));
	return albedo * (1.0f - metallic) *
		   field.irradiance(surface.worldPosition, shadingNormal(surface));
}

} // namespace Material
} // namespace Lotte

#endif // LTELIGHTING_HPP

