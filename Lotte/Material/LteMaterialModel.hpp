#ifndef LTEMATERIALMODEL_HPP
#define LTEMATERIALMODEL_HPP
/**
 * @file LteMaterialModel.hpp
 * @brief The one material description Lotte works with: glTF's PBR parameters, a script's
 *        render state, and the resolved state a pipeline actually needs.
 *
 * Lotte has exactly **one** material model. glTF materials
 * ([`LteGltfIO.hpp`](../Asset/LteGltfIO.hpp)) and Lotte surface scripts
 * ([`LteSurfaceScript.hpp`](LteSurfaceScript.hpp)) are two *border* dialects that both
 * produce a @ref Lotte::Material::MaterialDescription; nothing downstream ever sees a
 * glTF JSON object or a script line again. That is the rule
 * [`docs/PROCEDURAL.md`](../../docs/PROCEDURAL.md) §1 states - a string exists at the file
 * boundary, a struct and an enum exist everywhere else.
 *
 * @section lte_material_model_layers The three layers
 *
 * | Layer | Contents | Who owns it |
 * |---|---|---|
 * | **Appearance** | base colour, metalness, roughness, emissive, normal/occlusion scale | glTF's metallic-roughness model; a script fills what it can and leaves the rest at its default |
 * | **Binding** | one @ref Lotte::Material::TextureBinding per @ref Lotte::Material::TextureSlot, plus a @ref Lotte::Material::SamplerDescription | the importer |
 * | **State** | @ref Lotte::Material::RenderState - cull, depth, blend, alpha test, queue | @ref Lotte::Material::resolveRenderState derives it from `alphaMode`/`doubleSided`; a script may override every field |
 *
 * The separation matters because the three answer different questions. Appearance is what a
 * shader reads; binding is what the resource layer uploads; state is what the pipeline cache
 * keys on. A material that only changes its blend mode must not invalidate a pipeline that
 * differs in nothing else, and a material with no script must still get a complete state.
 *
 * @section lte_material_model_kaldi Kaldi semantics, not OpenGL 1.x
 *
 * Every state field is a Kaldi enum (@ref Kld::CullMode, @ref Kld::BlendFactor,
 * @ref Kld::BlendOp, @ref Kld::CompareOp, @ref Kld::SamplerFiltering,
 * @ref Kld::SamplerWrapping), so the model translates into `OpSetBlendState`,
 * `OpSetDepthStencilState`, `OpSetRasterizerState` and `OpCreateSampler` without a second
 * vocabulary. The Quake 3 vocabulary that has no meaning in a shader-based renderer
 * (`gl_*` extensions, the `tcGen environment` cubemap hack, `nopicmip`, `entityMergable`,
 * the `q3map_*` compiler directives) is deliberately absent; the mapping table and the
 * reasons live in [`docs/graphics/MATERIALS.md`](../../docs/graphics/MATERIALS.md).
 *
 * @section lte_material_model_stages Stages
 *
 * A glTF material is one pass. A Quake-style surface is a *list* of passes, and both
 * cornerstones of that style - an additive glow pass over a base pass, an animated
 * scrolling overlay - are expressed as several passes with their own blend state. So the
 * model carries `std::vector<MaterialStage>`: a glTF material fills stage 0 and stops, a
 * script fills as many as it wrote. `state` remains the draw state of the whole material;
 * a stage may override `blend` and `depthWrite`, which is exactly the set Quake's per-stage
 * `blendFunc` and `depthWrite` could change.
 *
 * @note Animations are **not** in this header on purpose. A glTF animation and a skeletal
 *       skin are geometry concerns, and their plan is recorded in
 *       [`docs/graphics/MATERIALS.md`](../../docs/graphics/MATERIALS.md) §7 - deferred, not
 *       forgotten.
 */
#include <Lotte/LotteLib.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Material {

/** @brief "No such element" for every index in this header. */
inline constexpr std::uint32_t NoIndex = ~std::uint32_t(0);

/** @brief glTF's transparency mode, which is what decides the resolved render state. */
enum class AlphaMode : std::uint8_t {
	Opaque, ///< Alpha is ignored; the material writes depth and blends nothing.
	Mask,   ///< Alpha below `alphaCutoff` is discarded; the fragment is otherwise opaque.
	Blend   ///< Alpha is blended; the default state disables depth writes.
};

/** @brief Where a material sits in the frame's draw order. */
enum class RenderQueue : std::uint8_t {
	Opaque,      ///< Depth-tested, depth-writing geometry.
	AlphaTest,   ///< Masked geometry: still writes depth, but sorts after opaque.
	Transparent, ///< Blended geometry: drawn back to front, no depth writes.
	Overlay      ///< Drawn last, depth test optional (HUD, decals, glow).
};

/** @brief The texture bindings a material can carry. */
enum class TextureSlot : std::uint8_t {
	BaseColour,         ///< glTF `baseColorTexture`; Quake's `map`.
	MetallicRoughness,  ///< glTF `metallicRoughnessTexture`; G roughness, B metallic.
	Normal,             ///< glTF `normalTexture`.
	Occlusion,          ///< glTF `occlusionTexture`; R occlusion.
	Emissive,           ///< glTF `emissiveTexture`.
	HeightMap,          ///< Our extension, not glTF: the height field parallax and displacement read.
	Clearcoat,          ///< `KHR_materials_clearcoat` `clearcoatTexture`; R intensity.
	ClearcoatRoughness, ///< `KHR_materials_clearcoat` `clearcoatRoughnessTexture`; G roughness.
	ClearcoatNormal,    ///< `KHR_materials_clearcoat` `clearcoatNormalTexture`; RGB normal + scale.
	SheenColour,        ///< `KHR_materials_sheen` `sheenColorTexture`; sRGB RGB.
	SheenRoughness,     ///< `KHR_materials_sheen` `sheenRoughnessTexture`; A roughness.
	Transmission,       ///< `KHR_materials_transmission` `transmissionTexture`; R fraction.
	Thickness,          ///< `KHR_materials_volume` `thicknessTexture`; G thickness.
	Iridescence,        ///< `KHR_materials_iridescence` `iridescenceTexture`; R factor.
	IridescenceThickness, ///< `KHR_materials_iridescence` thickness texture; G interpolates range.
	Anisotropy,         ///< `KHR_materials_anisotropy` `anisotropyTexture`; RG direction, B strength.
	Specular,           ///< `KHR_materials_specular` `specularTexture`; A factor.
	SpecularColour      ///< `KHR_materials_specular` `specularColorTexture`; sRGB RGB.
};

/** @brief Number of entries in a material's texture array. */
inline constexpr std::size_t TextureSlotCount = 18;

/** @brief Name of one @ref TextureSlot; the inverse of @ref parseTextureSlot. */
MH_LOTTE_API std::string_view textureSlotName(TextureSlot slot);

/**
 * @brief Parses one @ref TextureSlot name.
 * @param name Spelling to parse, for example `clearcoat` or `specularColour`.
 * @param slot Receives the slot on success.
 * @return True when @p name named a slot.
 */
MH_LOTTE_API bool parseTextureSlot(std::string_view name, TextureSlot& slot);

/**
 * @brief Number of channels one slot's texture map carries, and which channel carries the scalar.
 * @param slot Slot to describe.
 * @return A human-readable channel contract for the slot.
 */
MH_LOTTE_API std::string_view textureSlotChannelContract(TextureSlot slot);

/**
 * @brief The dielectric reflectance at normal incidence, glTF's 4 % default.
 *
 * It lives here as well as in `LteShading.hpp`'s `kDielectricF0` because the *description* needs the
 * default `KHR_materials_specular` scales, and a header that describes a material must not depend on
 * the shading header that evaluates it. `[material]` asserts the two constants are equal.
 */
inline constexpr float kDefaultDielectricF0 = 0.04f;

/**
 * @brief The material extensions this tree can carry, as one bit each.
 *
 * `docs/graphics/RENDERING_ROADMAP.md` §5.2 states the rule these exist to obey: the glTF
 * extensions "change the material model's shape (layers, an extra lobe, a second roughness), so they
 * wait until the base BRDF has a reference and IBL parity ... an extension must extend the
 * description, not fork it". `MaterialExtensions` is that extension: one struct inside the one
 * `MaterialDescription`, with a bit per family so a renderer can key a shader variant, a pass or a
 * quality tier on what a material actually uses.
 */
enum class MaterialFeature : std::uint32_t {
	Clearcoat = 1u << 0,    ///< `KHR_materials_clearcoat`: a second, smoother specular lobe.
	Sheen = 1u << 1,        ///< `KHR_materials_sheen`: a retroreflective cloth rim.
	Transmission = 1u << 2, ///< `KHR_materials_transmission`: light passes through instead of scattering back.
	Volume = 1u << 3,       ///< `KHR_materials_volume`: thickness and Beer-Lambert attenuation.
	Iridescence = 1u << 4,  ///< `KHR_materials_iridescence`: a thin-film tint on the dielectric F0.
	Anisotropy = 1u << 5,   ///< `KHR_materials_anisotropy`: a stretched highlight.
	Dispersion = 1u << 6,   ///< `KHR_materials_dispersion`: per-wavelength IOR, so refraction separates.
	Specular = 1u << 7,     ///< `KHR_materials_specular`: the dielectric F0 is a material parameter.
	Ior = 1u << 8           ///< `KHR_materials_ior`: the dielectric F0 derives from an authored IOR.
};

/// @brief Bitmask of @ref MaterialFeature values.
using MaterialFeatures = std::uint32_t;

/// @brief Every feature bit set; the mask a "does this pipeline support it" test starts from.
inline constexpr MaterialFeatures kAllMaterialFeatures =
	static_cast<MaterialFeatures>(MaterialFeature::Clearcoat) |
	static_cast<MaterialFeatures>(MaterialFeature::Sheen) |
	static_cast<MaterialFeatures>(MaterialFeature::Transmission) |
	static_cast<MaterialFeatures>(MaterialFeature::Volume) |
	static_cast<MaterialFeatures>(MaterialFeature::Iridescence) |
	static_cast<MaterialFeatures>(MaterialFeature::Anisotropy) |
	static_cast<MaterialFeatures>(MaterialFeature::Dispersion) |
	static_cast<MaterialFeatures>(MaterialFeature::Specular) |
	static_cast<MaterialFeatures>(MaterialFeature::Ior);

/**
 * @brief The glTF extensions' parameters, as data in the one material description.
 *
 * Every field defaults to the value that means "the extension is off", which is what lets a
 * description built by the glTF importer, a surface script or hand-written code agree without a
 * second "is this set" flag: a factor of `0` is inert by definition in all of them, and `ior` is
 * glTF's default 1.5 whether or not `KHR_materials_ior` was present.
 */
struct MaterialExtensions {
	/// @brief Clearcoat layer weight; `0` is no layer.
	float clearcoatFactor = 0.0f;
	/// @brief Perceptual roughness of the clearcoat layer; `0` is the smoothest allowed.
	float clearcoatRoughness = 0.0f;
	/// @brief Clearcoat normal map scale (`clearcoatNormalTexture.scale`); `1` is unscaled.
	float clearcoatNormalScale = 1.0f;
	/// @brief Sheen colour (linear); all zero is no sheen.
	glm::vec3 sheenColourFactor { 0.0f, 0.0f, 0.0f };
	/// @brief Perceptual roughness of the sheen lobe.
	float sheenRoughness = 0.0f;
	/// @brief Fraction of light transmitted through the surface, `[0, 1]`.
	float transmissionFactor = 0.0f;
	/// @brief Volume thickness in metres; `0` disables the volume extension's tint.
	float thicknessFactor = 0.0f;
	/// @brief Distance at which the volume's transmittance reaches @ref attenuationColour.
	float attenuationDistance = std::numeric_limits<float>::infinity();
	/// @brief Per-channel transmittance at @ref attenuationDistance; white is no tint.
	glm::vec3 attenuationColour { 1.0f, 1.0f, 1.0f };
	/// @brief Index of refraction; glTF's default 1.5 is air-to-glass.
	float ior = 1.5f;
	/// @brief Iridescence layer weight, `[0, 1]`.
	float iridescenceFactor = 0.0f;
	/// @brief IOR of the thin film.
	float iridescenceIor = 1.3f;
	/// @brief Lower end of the thin-film thickness range, in nanometres.
	float iridescenceThicknessMinimum = 100.0f;
	/// @brief Upper end of the thin-film thickness range, in nanometres.
	float iridescenceThicknessMaximum = 400.0f;
	/// @brief Anisotropy strength, `[0, 1]`.
	float anisotropyStrength = 0.0f;
	/// @brief Anisotropy direction in radians, counter-clockwise from the tangent.
	float anisotropyRotation = 0.0f;
	/// @brief Dispersion strength (`KHR_materials_dispersion`), `0` for a single IOR.
	float dispersion = 0.0f;
	/// @brief Dielectric F0 multiplier (`KHR_materials_specular`), `1` is the 4 % default.
	float specularFactor = 1.0f;
	/// @brief Dielectric F0 colour (`KHR_materials_specular`), white is the 4 % default.
	glm::vec3 specularColourFactor { 1.0f, 1.0f, 1.0f };

	/**
	 * @brief Every extension whose parameters are actually in play.
	 * @return The bits derived from the factors above.
	 *
	 * A factor of zero is not a feature: a description that says nothing about clearcoat must not
	 * produce a clearcoat shader variant, or every material in every asset would carry every layer.
	 */
	[[nodiscard]] MaterialFeatures features() const noexcept
	{
		MaterialFeatures mask = 0;
		if (clearcoatFactor > 0.0f)
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Clearcoat);
		if (sheenColourFactor != glm::vec3(0.0f))
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Sheen);
		if (transmissionFactor > 0.0f)
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Transmission);
		if (thicknessFactor > 0.0f)
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Volume);
		if (iridescenceFactor > 0.0f)
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Iridescence);
		if (anisotropyStrength > 0.0f)
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Anisotropy);
		if (dispersion > 0.0f)
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Dispersion);
		if (specularFactor != 1.0f || specularColourFactor != glm::vec3(1.0f))
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Specular);
		if (ior != 1.5f)
			mask |= static_cast<MaterialFeatures>(MaterialFeature::Ior);
		return mask;
	}

	/** @brief True when @p feature's parameters are in play. */
	[[nodiscard]] bool has(MaterialFeature feature) const noexcept
	{
		return (features() & static_cast<MaterialFeatures>(feature)) != 0u;
	}

	/**
	 * @brief The dielectric F0 `KHR_materials_specular` asks for.
	 * @return `min(0.04 * specularFactor, 1) * specularColourFactor`, per channel.
	 *
	 * The extension replaces the hard-coded 4 %: `specularFactor` scales it and
	 * `specularColourFactor` tints it, and glTF says the scaled value is clamped before the tint -
	 * a factor of 30 is a factor of 25, not a value above white.
	 */
	[[nodiscard]] glm::vec3 dielectricF0() const noexcept
	{
		const float safeIor = std::max(ior, 1.0f);
		const float ratio = (safeIor - 1.0f) / (safeIor + 1.0f);
		const float base = ratio * ratio;
		const float scaled = std::min(base * specularFactor, 1.0f);
		return glm::fvec3(scaled) * glm::max(specularColourFactor, glm::fvec3(0.0f));
	}
};

/// @brief The spelling @ref materialFeatureName returns and @ref parseMaterialFeature accepts.
MH_LOTTE_API std::string_view materialFeatureName(MaterialFeature feature);
/**
 * @brief Parses a feature name.
 * @param name Spelling to parse, as written in the table (camel case).
 * @param feature Receives the feature when the name is known.
 * @return True when the name named a feature.
 */
MH_LOTTE_API bool parseMaterialFeature(std::string_view name, MaterialFeature& feature);


/** @brief Coarse flags a surface script attaches to its surface ("surface parameters"). */
enum class SurfaceFlag : std::uint32_t {
	NoDraw = 1u << 0,          ///< Never rendered; exists for collision or tooling only.
	NoMarks = 1u << 1,         ///< Bullet impact marks and decals are not projected onto it.
	CastShadow = 1u << 2,      ///< Participates in shadow casting.
	NoLightMap = 1u << 3,      ///< Receives no baked light map.
	NoDynamicLight = 1u << 4,  ///< Receives no dynamic light.
	NoLighting = 1u << 5,      ///< Rendered unlit (glTF's `KHR_materials_unlit`).
	Trans = 1u << 6,           ///< Semi-transparent; informational, `alphaMode` decides the state.
	Sky = 1u << 7,             ///< Sky dome surface.
	Flesh = 1u << 8,           ///< Material class: flesh (footstep and impact tables).
	Metal = 1u << 9,           ///< Material class: metal.
	Wood = 1u << 10,           ///< Material class: wood.
	Stone = 1u << 11,          ///< Material class: stone.
	Water = 1u << 12,          ///< Material class: water.
	Lava = 1u << 13,           ///< Material class: lava; damages.
	Slime = 1u << 14,          ///< Material class: slime; slows.
	Portal = 1u << 15,         ///< Renders another view into the frame.
	Mirror = 1u << 16,         ///< A portal with a reflected view.
	PlayerClip = 1u << 17,     ///< Blocks players only.
	MonsterClip = 1u << 18,    ///< Blocks monsters only.
	ClusterPortal = 1u << 19,  ///< Visibility-cluster portal (culling).
	Detail = 1u << 20,         ///< Detail geometry: culled harder than structural geometry.
	NoDamage = 1u << 21,       ///< Not damaged by explosions.
	NoDrop = 1u << 22,         ///< Items cannot be dropped on it.
	NoImpact = 1u << 23,       ///< No impact effects at all.
	NoSteps = 1u << 24,        ///< No footstep sounds.
	Slick = 1u << 25,          ///< No friction.
	NonSolid = 1u << 26,       ///< No collision.
	Fog = 1u << 27,            ///< Participates in fog.
	NoFog = 1u << 28,          ///< Excluded from fog; the inverse of @ref SurfaceFlag::Fog.
	LightFilter = 1u << 29,    ///< Filters light passing through it.
	Hint = 1u << 30,           ///< A hint surface: structural, never visible.
	AutoSpriteFlag = 1u << 31  ///< Renders as a camera-facing sprite.
};

/** @brief Bit mask of @ref SurfaceFlag values. */
using SurfaceFlags = std::uint32_t;

/**
 * @brief Returns the bit of one flag.
 * @param flag Flag to convert.
 * @return The mask with exactly that bit set.
 */
constexpr SurfaceFlags surfaceFlag(SurfaceFlag flag) noexcept
{
	return static_cast<SurfaceFlags>(flag);
}

/**
 * @brief Tests one flag.
 * @param flags Mask to inspect.
 * @param flag Flag to test.
 * @return True when the bit is set.
 */
constexpr bool hasSurfaceFlag(SurfaceFlags flags, SurfaceFlag flag) noexcept
{
	return (flags & surfaceFlag(flag)) != 0;
}

/** @brief Names one @ref SurfaceFlag; the inverse of @ref parseSurfaceFlag. */
MH_LOTTE_API std::string_view surfaceFlagName(SurfaceFlag flag);

/**
 * @brief Parses one @ref SurfaceFlag name.
 * @param name Name to parse, for example `noMarks`.
 * @param flag Receives the flag on success.
 * @return True when @p name is a known flag.
 */
MH_LOTTE_API bool parseSurfaceFlag(std::string_view name, SurfaceFlag& flag);

/**
 * @brief Every @ref SurfaceFlag, in declaration order.
 * @return The flags; the writer iterates this, so the canonical file order is one list.
 */
MH_LOTTE_API std::span<const SurfaceFlag> allSurfaceFlags();


/** @brief Alpha state of one blend target. */
struct BlendState {
	/// @brief Whether blending is enabled at all.
	bool enabled = false;
	/// @brief Source factor for the colour channels.
	Kld::BlendFactor srcColour = Kld::BlendFactor::One;
	/// @brief Destination factor for the colour channels.
	Kld::BlendFactor dstColour = Kld::BlendFactor::Zero;
	/// @brief Source factor for the alpha channel.
	Kld::BlendFactor srcAlpha = Kld::BlendFactor::One;
	/// @brief Destination factor for the alpha channel.
	Kld::BlendFactor dstAlpha = Kld::BlendFactor::Zero;
	/// @brief Arithmetic applied to the colour channels.
	Kld::BlendOp colourOp = Kld::BlendOp::Add;
	/// @brief Arithmetic applied to the alpha channels.
	Kld::BlendOp alphaOp = Kld::BlendOp::Add;

	/// @brief Value-compares every field.
	bool operator==(const BlendState&) const = default;
};

/**
 * @brief Blend states that have a name, the way a Quake surface names its blend.
 *
 * The names are the vocabulary a script writes (`blend alpha`, `blendFunc add`); the
 * numbers are what Kaldi's `OpSetBlendState` takes. Keeping the presets in one table is
 * what makes `blend additive` in a script and an additive glTF material comparable.
 */
enum class BlendPreset : std::uint8_t {
	Opaque,                 ///< Blending disabled.
	Alpha,                  ///< `srcAlpha, oneMinusSrcAlpha` - ordinary translucency.
	PremultipliedAlpha,     ///< `one, oneMinusSrcAlpha` - translucency over premultiplied colour.
	Additive,               ///< `one, one` - glow, sparks, light shafts.
	Multiply,               ///< `zero, srcColour` - darkening overlays.
	Filter,                 ///< `dstColour, zero` - Quake's `filter`.
	InverseDestinationAlpha ///< `oneMinusDstAlpha, dstAlpha` - Quake's blackout blend.
};

/** @brief Depth test and write state. */
struct DepthState {
	/// @brief Whether the depth test runs.
	bool testEnabled = true;
	/// @brief Whether a passing fragment writes depth.
	bool writeEnabled = true;
	/// @brief Comparison the test uses.
	Kld::CompareOp compare = Kld::CompareOp::LessOrEqual;

	/// @brief Value-compares every field.
	bool operator==(const DepthState&) const = default;
};

/** @brief Alpha cut-out test. */
struct AlphaTestState {
	/// @brief Whether fragments are discarded by alpha.
	bool enabled = false;
	/// @brief Comparison applied to `alpha` and @ref reference.
	Kld::CompareOp compare = Kld::CompareOp::GreaterOrEqual;
	/// @brief Cut-off the comparison uses.
	float reference = 0.5f;

	/// @brief Value-compares every field.
	bool operator==(const AlphaTestState&) const = default;
};

/**
 * @brief The complete fixed-function state one draw with this material needs.
 *
 * One field group per Kaldi state opcode: `cull` is
 * `OpSetRasterizerState::cullMode`, `depth` and `alphaTest` are `OpSetDepthStencilState`,
 * `blend` is `OpSetBlendState`. The remaining fields are the parts of that state Quake
 * scripts tweak and glTF does not express (`polygonOffset`, `colourWriteMask`, `fog`).
 */
struct RenderState {
	/// @brief Face culling; glTF's `doubleSided` maps to @ref Kld::CullMode::NoCulling.
	Kld::CullMode cull = Kld::CullMode::Back;
	/// @brief Depth test and write.
	DepthState depth;
	/// @brief Colour blending.
	BlendState blend;
	/// @brief Alpha cut-out test.
	AlphaTestState alphaTest;
	/// @brief Writable colour channels (`Kld::COLOR_WRITE_*` bits).
	std::uint8_t colourWriteMask = Kld::COLOR_WRITE_ALL;
	/// @brief Whether polygon offset is applied (decals, z-fighting surfaces).
	bool polygonOffset = false;
	/// @brief Constant factor of the polygon offset.
	float polygonOffsetFactor = 0.0f;
	/// @brief Slope-scaled factor of the polygon offset.
	float polygonOffsetUnits = 0.0f;
	/// @brief Where the material is drawn in the frame.
	RenderQueue queue = RenderQueue::Opaque;
	/// @brief Signed bias applied inside @ref queue for ordering equal-queue draws.
	std::int16_t queueOffset = 0;
	/// @brief Whether fog is applied to this material.
	bool fog = true;

	/// @brief Value-compares every field.
	bool operator==(const RenderState&) const = default;
};

/** @brief `KHR_texture_transform`: an affine map applied before sampling. */
struct UvTransform {
	/// @brief Whether the transform is applied at all.
	bool enabled = false;
	/// @brief Translation in UV space.
	glm::vec2 offset { 0.0f, 0.0f };
	/// @brief Scale in UV space.
	glm::vec2 scale { 1.0f, 1.0f };
	/// @brief Rotation in radians around the UV origin.
	float rotation = 0.0f;

	/// @brief Value-compares every field.
	bool operator==(const UvTransform&) const = default;
};

/**
 * @brief Everything `OpCreateSampler` needs, plus the LOD bias the model carries.
 *
 * Defaults are glTF's: repeat wrapping and an "auto" filter, which the model states
 * explicitly as trilinear because a sampler has no "auto" value.
 */
struct SamplerDescription {
	/// @brief Minification and magnification filter, as `Kld::SamplerFiltering`.
	Kld::SamplerFiltering filtering = Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR;
	/// @brief Wrapping along U.
	Kld::SamplerWrapping wrapS = Kld::SamplerWrapping::REPEAT;
	/// @brief Wrapping along V.
	Kld::SamplerWrapping wrapT = Kld::SamplerWrapping::REPEAT;
	/// @brief Wrapping along W (3D and cube textures).
	Kld::SamplerWrapping wrapR = Kld::SamplerWrapping::REPEAT;
	/// @brief Maximum anisotropy; `1` disables it.
	float maxAnisotropy = 1.0f;
	/// @brief LOD bias added to every sample.
	float lodBias = 0.0f;

	/// @brief Value-compares every field.
	bool operator==(const SamplerDescription&) const = default;
};

/**
 * @brief The sampler a material falls back to: repeat wrapping, trilinear filtering.
 *
 * glTF's own default is "repeat, auto filter". A sampler has no "auto", so the model states
 * the one the renderer uses, once, here - not as a default argument repeated in five places.
 */
inline constexpr SamplerDescription defaultSampler {};

/** @brief One texture a material binds, with its coordinate set and optional transform. */
struct TextureBinding {
	/// @brief Index into the asset's texture table, or @ref NoIndex when unbound.
	std::uint32_t texture = NoIndex;
	/// @brief Which `TEXCOORD_n` set the texture samples.
	std::uint32_t texCoord = 0;
	/// @brief Normal scale or occlusion strength; `1` for the slots that do not use it.
	float factor = 1.0f;
	/// @brief Per-binding UV transform.
	UvTransform transform;
	/**
	 * @brief Sampler for this texture alone, when the material states one.
	 *
	 * This is glTF's own model - one sampler per texture - and it is the default: an asset
	 * whose normal map clamps while its base colour repeats keeps both behaviours. When it
	 * is empty, @ref MaterialDescription::samplerOverride applies; when that is empty too,
	 * @ref defaultSampler applies.
	 */
	std::optional<SamplerDescription> sampler;

	/// @brief True when a texture is bound.
	[[nodiscard]] bool isBound() const noexcept { return texture != NoIndex; }
};


/** @brief One periodic function a script uses for colour, alpha, UVs or deformation. */
struct WaveformSpec {
	/// @brief Shape of the function.
	Euph::Util::Noise::Waveform kind = Euph::Util::Noise::Waveform::Sine;
	/// @brief Value the waveform oscillates around.
	float base = 0.0f;
	/// @brief Peak deviation from @ref base.
	float amplitude = 1.0f;
	/// @brief Phase offset in cycles.
	float phase = 0.0f;
	/// @brief Cycles per second (colour, alpha, UVs) or per world unit (deformation).
	float frequency = 1.0f;

	/**
	 * @brief Evaluates the waveform at a point in time.
	 * @param time Seconds since the material became visible.
	 * @return `base + amplitude * waveform(kind, phase + frequency * time)`.
	 */
	[[nodiscard]] float sample(float time) const noexcept;
};

/** @brief How a stage modifies texture coordinates before sampling. */
enum class UvModifierKind : std::uint8_t {
	Scroll,    ///< Adds `speed * time` to the coordinates.
	Scale,     ///< Multiplies the coordinates.
	Rotate,    ///< Rotates the coordinates around the origin.
	Stretch,   ///< Scales one axis by a waveform (pulsing).
	Turbulent  ///< Warps the coordinates with noise.
};

/** @brief One UV modification of a stage, in order of application. */
struct UvModifier {
	/// @brief What the modifier does.
	UvModifierKind kind = UvModifierKind::Scroll;
	/// @brief Translation per second, for @ref UvModifierKind::Scroll.
	glm::vec2 scroll { 0.0f, 0.0f };
	/// @brief Scale, for @ref UvModifierKind::Scale.
	glm::vec2 scale { 1.0f, 1.0f };
	/// @brief Rotation in radians per second, for @ref UvModifierKind::Rotate.
	float rotateSpeed = 0.0f;
	/// @brief Stretch amount, for @ref UvModifierKind::Stretch.
	float stretch = 0.0f;
	/// @brief Noise scale of the warp, for @ref UvModifierKind::Turbulent.
	float turbulenceScale = 0.0f;
	/// @brief Waveform driving @ref UvModifierKind::Stretch.
	WaveformSpec wave;
};

/** @brief Which coordinates a stage samples with. */
enum class UvSource : std::uint8_t {
	Base,       ///< The mesh's `TEXCOORD_0`.
	Lightmap,   ///< The baked light map coordinates (`TEXCOORD_1`); needs a light-map pass.
	Environment ///< A reflection vector; replaces Quake's `tcGen environment` cubemap hack.
};

/** @brief Where a stage's colour comes from. */
enum class ColourSource : std::uint8_t {
	Identity, ///< White: the texture's own colour.
	Vertex,   ///< The interpolated vertex colour.
	Exact,    ///< A constant colour.
	Wave      ///< A waveform over time.
};

/** @brief Per-stage colour generation. */
struct ColourGenerator {
	/// @brief What the generator produces.
	ColourSource source = ColourSource::Identity;
	/// @brief Constant colour, for @ref ColourSource::Exact.
	glm::vec3 exact { 1.0f, 1.0f, 1.0f };
	/// @brief Time function, for @ref ColourSource::Wave.
	WaveformSpec wave;
};

/** @brief Where a stage's alpha comes from. */
enum class AlphaSource : std::uint8_t {
	Identity, ///< The texture's own alpha.
	Vertex,   ///< The interpolated vertex alpha.
	Constant, ///< A fixed alpha.
	Wave      ///< A waveform over time.
};

/** @brief Per-stage alpha generation. */
struct AlphaGenerator {
	/// @brief What the generator produces.
	AlphaSource source = AlphaSource::Identity;
	/// @brief Fixed alpha, for @ref AlphaSource::Constant.
	float constant = 1.0f;
	/// @brief Time function, for @ref AlphaSource::Wave.
	WaveformSpec wave;
};

/** @brief How vertices are displaced before rasterization. */
enum class DeformKind : std::uint8_t {
	Wave,      ///< Displace along the normal by a waveform.
	Normal,    ///< Displace along the normal by a waveform scaled by position.
	Bulge,     ///< Displace along the normal, strongest at the centre of a sphere.
	Move,      ///< Translate along a direction by a waveform.
	AutoSprite ///< Orient the quad towards the camera.
};

/** @brief One vertex deformation of a stage. */
struct Deform {
	/// @brief What the deformation does.
	DeformKind kind = DeformKind::Wave;
	/// @brief Displacement per axis, for @ref DeformKind::Move.
	glm::vec3 move { 0.0f, 0.0f, 0.0f };
	/// @brief Radius of the effect, for @ref DeformKind::Bulge.
	float spread = 0.0f;
	/// @brief Driving waveform.
	WaveformSpec wave;
};

/**
 * @brief One rendering pass of a material.
 *
 * A glTF material produces exactly one (index 0). A surface script produces one per `stage`
 * block, in file order, which is draw order.
 */
struct MaterialStage {
	/// @brief Texture this stage samples, if any.
	TextureBinding texture;
	/// @brief Frame textures of an animated sequence; empty for a still texture.
	std::vector<std::uint32_t> animationFrames;
	/// @brief Frames per second of @ref animationFrames.
	float animationFps = 0.0f;
	/// @brief Coordinates the stage samples with.
	UvSource uvSource = UvSource::Base;
	/// @brief UV modifications, applied in order.
	std::vector<UvModifier> uvModifiers;
	/// @brief Per-stage colour.
	ColourGenerator colour;
	/// @brief Per-stage alpha.
	AlphaGenerator alpha;
	/// @brief Vertex deformations, applied in order.
	std::vector<Deform> deforms;
	/// @brief Blend state that overrides the material's, if the stage sets one.
	std::optional<BlendState> blend;
	/// @brief Depth-write override, if the stage sets one.
	std::optional<bool> depthWrite;
};

/**
 * @brief The unified material: appearance, bindings and resolved state.
 *
 * Produced by [`LteGltfIO.hpp`](../Asset/LteGltfIO.hpp) for glTF and by
 * [`LteSurfaceScript.hpp`](LteSurfaceScript.hpp) for `.lss` text. See the file
 * documentation for what each field group is for.
 */
struct MaterialDescription {
	/// @brief Material name; an asset identity, never a user-visible caption.
	std::string name;
	/// @brief Transparency mode the appearance and state were derived from.
	AlphaMode alphaMode = AlphaMode::Opaque;
	/// @brief Cut-off used by @ref AlphaMode::Mask, in `[0, 1]`.
	float alphaCutoff = 0.5f;
	/// @brief Whether both faces are rendered (`cull` becomes @ref Kld::CullMode::NoCulling).
	bool doubleSided = false;
	/// @brief Whether the material ignores lighting (`KHR_materials_unlit`).
	bool unlit = false;
	/// @brief Linear RGBA base colour factor, multiplied with the base-colour texture.
	glm::vec4 baseColourFactor { 1.0f, 1.0f, 1.0f, 1.0f };
	/// @brief Metalness factor in `[0, 1]`.
	float metallicFactor = 1.0f;
	/// @brief Perceptual roughness factor in `[0, 1]`.
	float roughnessFactor = 1.0f;
	/// @brief Linear RGB emissive factor.
	glm::vec3 emissiveFactor { 0.0f, 0.0f, 0.0f };
	/// @brief Emissive multiplier (`KHR_materials_emissive_strength`).
	float emissiveStrength = 1.0f;
	/// @brief Normal-map scale (`normalTexture.scale`).
	float normalScale = 1.0f;
	/// @brief Occlusion strength (`occlusionTexture.strength`).
	float occlusionStrength = 1.0f;
	/// @brief Parallax/displacement height scale; `0` is a flat surface.
	///
	/// Our own input rather than a glTF one: glTF has no height convention, and the two techniques
	/// that need it (parallax mapping and displacement) both read the `heightMap` slot with this
	/// scale applied in tangent-space metres. `Material::parallaxOffset` is the reference that uses
	/// it, so a shader binding the map has a formula rather than an invention.
	float heightScale = 0.0f;
	/// @brief The glTF extensions' parameters, in the one description (§5.2).
	///
	/// Default-constructed, every extension is off, so a description that never mentions them
	/// behaves exactly like the metallic-roughness base model. `Material::shadeExtended` is the
	/// reference that evaluates them and `Material::extensionsOf` reads them through the texture
	/// samples.
	MaterialExtensions extensions;
	/// @brief Sampler applied to every binding that does not carry its own, when set.
	///
	/// Empty by default, because glTF gives every texture its own sampler. It is the
	/// *opt-in* for a multi-texture material whose author decides that one sampler is the
	/// whole story - a surface script writes it once instead of once per stage.
	std::optional<SamplerDescription> samplerOverride;
	/// @brief Surface flags from a script; `0` for a pure glTF material.
	SurfaceFlags surfaceFlags = 0;
	/// @brief Index of the surface script this material was resolved from, or @ref NoIndex.
	std::uint32_t script = NoIndex;
	/// @brief Resolved fixed-function state.
	RenderState state;
	/// @brief One binding per @ref TextureSlot, indexed by its value.
	std::array<TextureBinding, TextureSlotCount> textures {};
	/// @brief Rendering passes, in draw order; a glTF material has exactly one.
	std::vector<MaterialStage> stages;

	/// @brief True when the material has no rendering pass at all.
	[[nodiscard]] bool hasStages() const noexcept { return !stages.empty(); }
};

/**
 * @brief Reads one texture slot.
 * @param material Material to read.
 * @param slot Slot to read.
 * @return The binding; @ref TextureBinding::isBound returns false when empty.
 */
MH_LOTTE_API const TextureBinding& textureAt(const MaterialDescription& material,
											 TextureSlot slot);

/**
 * @brief The sampler a binding is used with.
 * @param material Material that owns the binding.
 * @param slot Slot to resolve, or specify @p binding directly.
 * @return The binding's own sampler, else the material's override, else
 *         @ref defaultSampler.
 */
MH_LOTTE_API const SamplerDescription& samplerFor(const MaterialDescription& material,
												  TextureSlot slot);

/**
 * @brief The sampler a binding is used with.
 * @param material Material that owns the binding.
 * @param binding Binding to resolve.
 * @return The binding's own sampler, else the material's override, else
 *         @ref defaultSampler.
 */
MH_LOTTE_API const SamplerDescription& samplerFor(const MaterialDescription& material,
												  const TextureBinding& binding);


/**
 * @brief Derives the render state glTF's material description implies.
 * @param mode Transparency mode.
 * @param doubleSided Whether both faces are visible (@ref Kld::CullMode::NoCulling).
 * @param alphaCutoff Cut-off for @ref AlphaMode::Mask.
 * @return A complete state: cull, depth, blend and queue.
 *
 * The rules are glTF's, stated once here so both importers agree: opaque and masked
 * materials test and write depth, blended ones test but do not write, masked ones run the
 * alpha comparison, blended ones blend `srcAlpha`/`oneMinusSrcAlpha`, and `doubleSided`
 * turns culling off.
 */
MH_LOTTE_API RenderState resolveRenderState(AlphaMode mode, bool doubleSided,
											float alphaCutoff = 0.5f);

/**
 * @brief Expands one blend preset into a complete @ref BlendState.
 * @param preset Preset to expand.
 * @return The blend state the preset names.
 */
MH_LOTTE_API BlendState blendStateFor(BlendPreset preset);

/** @brief Name of one @ref AlphaMode; the inverse of @ref parseAlphaMode. */
MH_LOTTE_API std::string_view alphaModeName(AlphaMode mode);

/**
 * @brief Parses one @ref AlphaMode name.
 * @param name Name to parse (`opaque`, `mask`, `blend`).
 * @param mode Receives the mode on success.
 * @return True when @p name is a known mode.
 */
MH_LOTTE_API bool parseAlphaMode(std::string_view name, AlphaMode& mode);

/** @brief Name of one @ref RenderQueue; the inverse of @ref parseRenderQueue. */
MH_LOTTE_API std::string_view renderQueueName(RenderQueue queue);

/**
 * @brief Parses one @ref RenderQueue name.
 * @param name Name to parse (`opaque`, `alphaTest`, `transparent`, `overlay`).
 * @param queue Receives the queue on success.
 * @return True when @p name is a known queue.
 */
MH_LOTTE_API bool parseRenderQueue(std::string_view name, RenderQueue& queue);

/** @brief Name of one @ref BlendPreset; the inverse of @ref parseBlendPreset. */
MH_LOTTE_API std::string_view blendPresetName(BlendPreset preset);

/**
 * @brief Parses one @ref BlendPreset name.
 * @param name Name to parse (`opaque`, `alpha`, `premultipliedAlpha`, `additive`,
 *             `multiply`, `filter`, `inverseDestinationAlpha`). Quake's `blend` is accepted
 *             as another spelling of `alpha`, because that is what `blendfunc blend` meant.
 * @param preset Receives the preset on success.
 * @return True when @p name is a known preset.
 */
MH_LOTTE_API bool parseBlendPreset(std::string_view name, BlendPreset& preset);

/** @brief Name of one @ref Kld::BlendFactor; the inverse of @ref parseBlendFactor. */
MH_LOTTE_API std::string_view blendFactorName(Kld::BlendFactor factor);

/**
 * @brief Parses one @ref Kld::BlendFactor name.
 * @param name Name to parse (`one`, `srcAlpha`, `oneMinusDstAlpha`, ...).
 * @param factor Receives the factor on success.
 * @return True when @p name is a known factor.
 */
MH_LOTTE_API bool parseBlendFactor(std::string_view name, Kld::BlendFactor& factor);

/** @brief Name of one @ref Kld::BlendOp; the inverse of @ref parseBlendOp. */
MH_LOTTE_API std::string_view blendOpName(Kld::BlendOp op);

/**
 * @brief Parses one @ref Kld::BlendOp name.
 * @param name Name to parse (`add`, `subtract`, `reverseSubtract`, `min`, `max`).
 * @param op Receives the operation on success.
 * @return True when @p name is a known operation.
 */
MH_LOTTE_API bool parseBlendOp(std::string_view name, Kld::BlendOp& op);

/** @brief Name of one @ref Kld::CompareOp; the inverse of @ref parseCompareOp. */
MH_LOTTE_API std::string_view compareOpName(Kld::CompareOp op);

/**
 * @brief Parses one @ref Kld::CompareOp name.
 * @param name Name to parse (`less`, `lessOrEqual`, `equal`, `always`, ...).
 * @param op Receives the operation on success.
 * @return True when @p name is a known comparison.
 *
 * `always` is accepted as well as `alwaysPass`, because the latter exists only to dodge
 * `<X11/X.h>`'s `Always` macro; a script should not have to know that.
 */
MH_LOTTE_API bool parseCompareOp(std::string_view name, Kld::CompareOp& op);

/** @brief Name of one @ref Kld::CullMode; the inverse of @ref parseCullMode. */
MH_LOTTE_API std::string_view cullModeName(Kld::CullMode mode);

/**
 * @brief Parses one @ref Kld::CullMode name.
 * @param name Name to parse (`back`, `front`, `none`, `both`).
 * @param mode Receives the mode on success.
 * @return True when @p name is a known mode.
 */
MH_LOTTE_API bool parseCullMode(std::string_view name, Kld::CullMode& mode);

/** @brief Name of one @ref Kld::SamplerWrapping; the inverse of @ref parseSamplerWrapping. */
MH_LOTTE_API std::string_view samplerWrappingName(Kld::SamplerWrapping wrapping);

/**
 * @brief Parses one sampler wrapping name.
 * @param name Name to parse (`repeat`, `clamp`, `mirror`, `border`).
 * @param wrapping Receives the mode on success.
 * @return True when @p name is a known wrapping mode.
 */
MH_LOTTE_API bool parseSamplerWrapping(std::string_view name, Kld::SamplerWrapping& wrapping);

/** @brief Name of one @ref Kld::SamplerFiltering; the inverse of @ref parseSamplerFiltering. */
MH_LOTTE_API std::string_view samplerFilteringName(Kld::SamplerFiltering filtering);

/**
 * @brief Parses one sampler filtering name.
 * @param name Name to parse (`nearest`, `linear`, `bilinear`, `trilinear`, ...).
 * @param filtering Receives the mode on success.
 * @return True when @p name is a known filter.
 */
MH_LOTTE_API bool parseSamplerFiltering(std::string_view name,
										Kld::SamplerFiltering& filtering);

/** @brief Name of one @ref UvSource; the inverse of @ref parseUvSource. */
MH_LOTTE_API std::string_view uvSourceName(UvSource source);

/**
 * @brief Parses one @ref UvSource name.
 * @param name Name to parse (`base`, `lightmap`, `environment`).
 * @param source Receives the source on success.
 * @return True when @p name is a known source.
 */
MH_LOTTE_API bool parseUvSource(std::string_view name, UvSource& source);

/** @brief Name of one @ref UvModifierKind; the inverse of @ref parseUvModifierKind. */
MH_LOTTE_API std::string_view uvModifierName(UvModifierKind kind);

/**
 * @brief Parses one @ref UvModifierKind name.
 * @param name Name to parse (`scroll`, `scale`, `rotate`, `stretch`, `turbulent`).
 * @param kind Receives the kind on success.
 * @return True when @p name is a known modifier.
 */
MH_LOTTE_API bool parseUvModifierKind(std::string_view name, UvModifierKind& kind);

/** @brief Name of one @ref ColourSource; the inverse of @ref parseColourSource. */
MH_LOTTE_API std::string_view colourSourceName(ColourSource source);

/**
 * @brief Parses one @ref ColourSource name.
 * @param name Name to parse (`identity`, `vertex`, `exact`, `wave`).
 * @param source Receives the source on success.
 * @return True when @p name is a known source.
 */
MH_LOTTE_API bool parseColourSource(std::string_view name, ColourSource& source);

/** @brief Name of one @ref AlphaSource; the inverse of @ref parseAlphaSource. */
MH_LOTTE_API std::string_view alphaSourceName(AlphaSource source);

/**
 * @brief Parses one @ref AlphaSource name.
 * @param name Name to parse (`identity`, `vertex`, `constant`, `wave`).
 * @param source Receives the source on success.
 * @return True when @p name is a known source.
 */
MH_LOTTE_API bool parseAlphaSource(std::string_view name, AlphaSource& source);

/** @brief Name of one @ref DeformKind; the inverse of @ref parseDeformKind. */
MH_LOTTE_API std::string_view deformKindName(DeformKind kind);

/**
 * @brief Parses one @ref DeformKind name.
 * @param name Name to parse (`wave`, `normal`, `bulge`, `move`, `autoSprite`).
 * @param kind Receives the kind on success.
 * @return True when @p name is a known deformation.
 */
MH_LOTTE_API bool parseDeformKind(std::string_view name, DeformKind& kind);

/** @brief Name of one @ref Euph::Util::Noise::Waveform; the inverse of @ref parseWaveform. */
MH_LOTTE_API std::string_view waveformName(Euph::Util::Noise::Waveform kind);

/**
 * @brief Parses one waveform name.
 * @param name Name to parse (`sine`, `triangle`, `sawtooth`, `square`).
 * @param kind Receives the waveform on success.
 * @return True when @p name is a known waveform.
 *
 * The waveform vocabulary is Euphemy's, not a copy of it: a script's `wave` and a
 * procedural recipe's stripe must name the same function with the same name.
 */
MH_LOTTE_API bool parseWaveform(std::string_view name, Euph::Util::Noise::Waveform& kind);

/**
 * @brief Finds a material by name.
 * @param materials Materials to search.
 * @param name Name to look for.
 * @return The material, or `nullptr` when no material has that name.
 */
MH_LOTTE_API const MaterialDescription* findMaterial(
	std::span<const MaterialDescription> materials, std::string_view name);

} // namespace Material
} // namespace Lotte

#endif // LTEMATERIALMODEL_HPP







