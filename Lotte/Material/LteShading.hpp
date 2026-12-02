#ifndef LTESHADING_HPP
#define LTESHADING_HPP
/**
 * @file LteShading.hpp
 * @brief The surface function: the one place a material sample becomes outgoing radiance.
 *
 * This is seam §3.3 of `docs/graphics/RENDERING_ROADMAP.md`, and it is the third and last of
 * them. `MaterialDescription` is *data* - glTF's metallic-roughness inputs plus the resolved
 * render state - and what the tree did not have was the function those inputs feed:
 *
 * ```text
 * shade(SurfaceInputs, LightSet) -> vec3
 * ```
 *
 * Everything from Lambert to Cook-Torrance is a variant of that one function, and this header
 * starts the ladder at its first rung: **Lambert**, in linear space, with one directional light
 * and an ambient term. §5.2 of the roadmap calls that tier 0, and it is what makes the first
 * forward pass show something with a physically meaningful number in it - a white surface
 * facing a white light returns `1 / pi`, not `1`.
 *
 * @section lte_shading_reference The CPU reference
 *
 * @ref Lotte::Material::shade is the definition, not an approximation of one: the fragment shader in
 * `Lotte/Shaders/lambert.frag.hlsl` is its transcription, and `UnitTests '[shading]'` pins the
 * arithmetic on both sides (frozen rows here, the cross-compiled GLSL's constants there). §1 of
 * the roadmap refuses a technique whose CPU half cannot be tested without a GPU; this header is
 * that half - header-only, device-free, and buildable in a suite that has no backend at all.
 *
 * @section lte_shading_conventions What the vectors mean
 *
 * - `direction` points **from the surface towards the light** and need not be unit length; the
 *   shader normalizes it per fragment, and so does the reference.
 * - `SurfaceInputs::geometricNormal` is the *geometric* normal, in world space. Step 3 of §7 adds
 *   the shading normal (normal mapping); until then the two are the same vector, and keeping the
 *   name honest now means the TBN work has a field to fill rather than a struct to change.
 * - Colour is **linear radiance**. Nothing in this header applies gamma or a tonemap: those are
 *   output transforms and they belong to the composite pass (`Gfx::ColorGradingPass`), which is
 *   the ordering §5.7 asks for.
 *
 * @section lte_shading_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the surface description a caller fills this from | `Lotte::Material::MaterialDescription` (`baseColourFactor`, `unlit`), whose field-to-input mapping is §3.3's table | a second material model |
 * | the `[0, 1]` clamp on `N·L` | `Elv::Util::clamp01` (`Elvavena/Util/ElvMathUtil.hpp`) | a private `clamp` |
 * | vectors, the dot product, normalization | `glm` | a hand-written vector type |
 * | the surface function's variant | this header, extended in place (GGX in step 3) | a second shading entry point per model |
 *
 * `SurfaceConstants` is the shader's `b1` uniform rather than a new material: it holds the subset
 * of a `MaterialDescription` the Lambert shader reads, laid out as std140 expects.
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>

namespace Lotte {
namespace Material {

/**
 * @brief Lambert's cosine law's normalization: `1 / pi`.
 *
 * A Lambertian surface with albedo `a` under radiance `L` reflects `a * L / pi`, because its BRDF
 * is `a / pi` - that is what makes a white surface under a uniform white environment return
 * exactly the environment's radiance instead of `pi` times it (§7 item 3's white-furnace check).
 * The shader writes the same number, and `[shading]` compares the two.
 */
inline constexpr float kPiInverse = 0.3183098861837907f;

/**
 * @brief The exponent applied to the clamped cosine.
 *
 * `1` is Lambert. The constant exists now rather than at step 3 because the exponent is the one
 * number that separates Lambert from Phong's falloff, and the test that compares the shader's
 * constants with these cannot compare a constant that does not exist yet. Changing it is a change
 * to *both* sides, which is exactly the point.
 */
inline constexpr float kLambertExponent = 1.0f;

/**
 * @brief One point on a surface, as the surface function sees it.
 *
 * `albedo` is the *result* of §3.3's product (`baseColourFactor` x base-colour texture x vertex
 * colour): the reference is handed the product because that is what a fragment is handed after
 * interpolation. A caller holding a @ref SurfaceConstants block builds it with
 * @ref SurfaceConstants::inputs instead of multiplying by hand.
 */
struct SurfaceInputs {
	/// @brief World-space position of the fragment; unused by Lambert, needed by every later term.
	glm::fvec3 worldPosition { 0.0f };
	/// @brief World-space geometric normal; normalized by @ref shade, so scale does not matter.
	glm::fvec3 geometricNormal { 0.0f, 1.0f, 0.0f };
	/// @brief Linear albedo, `baseColourFactor` x texture x vertex colour.
	glm::fvec3 albedo { 1.0f, 1.0f, 1.0f };
	/// @brief When set, the surface function returns @ref albedo unchanged (glTF's unlit flag).
	bool unlit = false;
};

/** @brief A directional light: a direction and the radiance arriving from it. */
struct DirectionalLight {
	/// @brief Direction **towards** the light, in world space; need not be unit length.
	glm::fvec3 direction { 0.0f, 1.0f, 0.0f };
	/// @brief Linear radiance arriving along @ref direction.
	glm::fvec3 colour { 1.0f, 1.0f, 1.0f };
};

/**
 * @brief Everything that lights a surface: one directional light and an ambient term.
 *
 * §5.2 of the roadmap records why this is a *set* and not a light list: `LteLightClusters` assigns
 * light **bounds** to cells and carries no colour, intensity or type, so the record that turns the
 * grid into lighting is a later, separate piece. Step 2 needs exactly one directional light - the
 * sun every scene starts with - plus the ambient term that keeps the unlit side from being black.
 */
struct LightSet {
	/// @brief The scene's directional light.
	DirectionalLight directional;
	/// @brief Radiance added to every surface regardless of orientation (the ambient term).
	glm::fvec3 ambient { 0.0f };
};

/**
 * @brief The surface function's per-draw constants, in the layout the shader's `b1` block expects.
 *
 * The fragment shader declares these as `cbuffer Surface : register(b1) { float4 baseColour;
 * uint4 flags; }` - 32 bytes, std140-aligned, which is what `Kld::UniformBufferBindingLayout`
 * names and what @ref Lotte::Gfx::ForwardPass uploads.
 */
struct SurfaceConstants {
	/// @brief Linear base-colour factor; `rgb` is the albedo multiplier, `a` the opacity.
	glm::fvec4 baseColour { 1.0f, 1.0f, 1.0f, 1.0f };
	/// @brief Bit flags; `x` is 1 for an unlit surface. A uniform block has no `bool`, and one
	///        `uint4` is the std140-friendly form of a flag word.
	glm::uvec4 flags { 0u, 0u, 0u, 0u };

	/// @brief Bit of @ref flags that mirrors `MaterialDescription::unlit`.
	static constexpr std::uint32_t UnlitFlag = 1u;

	/**
	 * @brief Builds the reference inputs from the same constants the shader reads.
	 * @param worldPosition World-space fragment position.
	 * @param normal World-space geometric normal.
	 * @param vertexColour Interpolated vertex colour; white when the layout has none.
	 * @return The inputs @ref shade takes, with `albedo` computed exactly as the shader does it.
	 */
	[[nodiscard]] SurfaceInputs inputs(glm::fvec3 worldPosition, glm::fvec3 normal,
									   glm::fvec3 vertexColour = glm::fvec3(1.0f)) const noexcept
	{
		SurfaceInputs surface;
		surface.worldPosition = worldPosition;
		surface.geometricNormal = normal;
		surface.albedo = glm::fvec3(baseColour) * vertexColour;
		surface.unlit = (flags.x & UnlitFlag) != 0u;
		return surface;
	}
};

/// @brief The block must stay one 32-byte uniform block, as the shader declares it.
static_assert(sizeof(SurfaceConstants) == 32,
			  "SurfaceConstants must stay one 32-byte std140 uniform block");

/**
 * @brief The surface function: Lambert, in linear space.
 * @param surface The fragment's inputs.
 * @param lights The directional light and the ambient term.
 * @return Linear outgoing radiance, ready for the tonemap and the output transform.
 *
 * `albedo * (kPiInverse * pow(clamp(N·L, 0, 1), kLambertExponent) * lightColour + ambient)`, which
 * is §7.2's specification, term for term. An `unlit` surface returns @ref SurfaceInputs::albedo
 * unchanged - that is `KHR_materials_unlit`, and it must bypass the lighting rather than use a
 * light of zero, because an unlit surface keeps its own colour in a scene with no light at all.
 *
 * @note No gamma, no tonemap, no dithering. A caller that writes the result straight into an
 *       `RGBA8U` target gets a linear value stored as if it were sRGB; the roadmap's trap list is
 *       explicit that the output transform happens once, at the end of the chain.
 */
[[nodiscard]] inline glm::fvec3 shade(const SurfaceInputs& surface, const LightSet& lights) noexcept
{
	if (surface.unlit)
		return surface.albedo;

	// The shader normalizes both vectors per fragment; normalizing here keeps the reference's
	// answer independent of how the caller built them (an unnormalized normal is a common bug,
	// and it must not move these numbers).
	const glm::fvec3 normal = glm::normalize(surface.geometricNormal);
	const glm::fvec3 toLight = glm::normalize(lights.directional.direction);
	const float cosine =
		std::pow(Elv::Util::clamp01(glm::dot(normal, toLight)), kLambertExponent);
	return surface.albedo * (kPiInverse * cosine * lights.directional.colour + lights.ambient);
}

} // namespace Material
} // namespace Lotte

#endif // LTESHADING_HPP
