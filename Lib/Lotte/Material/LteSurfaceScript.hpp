#ifndef LTESURFACESCRIPT_HPP
#define LTESURFACESCRIPT_HPP
/**
 * @file LteSurfaceScript.hpp
 * @brief The Lotte surface script dialect: a Quake-style material text file, parsed into
 *        the unified material model and written back out.
 *
 * A *surface script* - `.lss` - is Lotte's rebranding of the Quake 3 "shader" file. The
 * rename is not cosmetic: in this tree "shader" already means a SPIR-V module
 * ([`docs/graphics/SHADERS.md`](../../../docs/graphics/SHADERS.md)), and a surface script is
 * not a shader - it is the description of a *surface*: which textures it draws, in how many
 * passes, with which blend and depth state, and which flags the game logic attaches to it.
 *
 * @section lte_surface_script_why Why the dialect exists at all
 *
 * glTF can describe a PBR surface completely and cannot describe a *material class*
 * (`noSteps`, `metal`, `lava`), a multi-pass surface (base pass plus an additive glow), or
 * the render state a legacy engine attached to a texture name. Physically based rendering
 * does not remove the need for those; it moves them out of the renderer into the tooling.
 * A surface script is the compact text form of the parts glTF leaves to the engine, and it
 * is *unified* with glTF and Assimp by construction: all three produce
 * [`MaterialDescription`](LteMaterialModel.hpp).
 *
 * @section lte_surface_script_grammar The grammar
 *
 * Line oriented, like every Quake-era material file - one directive per line, `{` and `}`
 * on their own lines or after the opener, `//` to end of line. Tokens are whitespace
 * separated; a token may be a double-quoted string, which is how a texture path with spaces
 * survives.
 *
 * @code
 * textures/sfx/cloudshadow
 * {
 *     surfaceParm noMarks
 *     surfaceParm castShadow
 *     cull none
 *     blend additive        // or: blendFunc one one
 *     depthWrite off
 *     queue transparent
 *     stage
 *     {
 *         texture "textures/sfx/cloudshadow.tga"
 *         uvMod scroll 0.05 0
 *         colourGen wave sine 0.6 0.4 0 0.5
 *     }
 * }
 * @endcode
 *
 * The canonical spelling of every keyword is camel case (`surfaceParm`, `blendFunc`,
 * `uvMod`, `colourGen`, `deform`, `queue`). Keyword matching folds case, so `surfaceparm`
 * and `surfaceParm` are already the same word; the Quake spellings that are *different*
 * words (`map` for `texture`, `animMap` for `textureAnimation`, `tcMod` for `uvMod`,
 * `rgbGen` for `colourGen`, `blendfunc` for `blend`, `sort` for `queue`, `deformVertexes`
 * for `deform`, `qer_editorimage` for `editorImage`, `alphaFunc` for `alphaTest`,
 * `clampmap` for `texture`) are accepted as *compatibility aliases* when
 * @ref Lotte::Material::ScriptParseOptions::allowLegacyKeywords is set, which is the
 * default. The keyword table, the divergence from Quake 3, and the reasons are in
 * [`docs/graphics/MATERIALS.md`](../../../docs/graphics/MATERIALS.md) §3-§5; §3.3 of that note
 * is a tutorial with nine complete surfaces, one per dialect feature, from a plain wall to a
 * PBR panel and a converted Quake material.
 *
 * @section lte_surface_script_paths Texture paths
 *
 * The dialect names textures by *path*, the model binds them by *index*. A script therefore
 * carries a small string table (@ref Lotte::Material::SurfaceScript::texturePaths) and its
 * stages index into it; resolving those indices against an asset's texture table is the
 * caller's job (@ref Lotte::Material::resolveTexturePaths). Nothing in the model ever holds
 * a path, which is what keeps a shipped material free of file system knowledge.
 *
 * @note No third-party parser, and no JSON. The lexer is a hundred lines of `std::istream`
 *       work in the `.cpp` and the keyword tables are the model's enum tables, exactly as
 *       [`docs/PROCEDURAL.md`](../../../docs/PROCEDURAL.md) §1 requires.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Material {

/** @brief One problem found while parsing, with the line it was found on. */
struct ScriptDiagnostic {
	/// @brief One-based line number; `0` when the problem is not tied to a line.
	std::size_t line = 0;
	/// @brief What went wrong, in one sentence.
	std::string message;
};

/**
 * @brief One parsed surface: its flags, its state, its stages and its texture names.
 *
 * This is the *authored* form. `state` starts at @ref RenderState's defaults and is
 * overwritten only by the directives the file actually writes, which is what lets
 * @ref toMaterial distinguish "the script said back-face culling" from "the script said
 * nothing".
 */
struct SurfaceScript {
	/// @brief The surface's name - the string a mesh or a map refers to it by.
	std::string name;
	/// @brief Flags the script set through `surfaceParm`.
	SurfaceFlags surfaceFlags = 0;
	/// @brief Legacy compatibility switches (`autosprite2`, `nomipmaps`, `tesssize`, ...).
	LegacySurfaceOptions legacy;
	/// @brief Authored render state.
	RenderState state;
	/// @brief Passes, in draw order.
	std::vector<MaterialStage> stages;
	/// @brief Tool-only preview texture (`editorImage`); never loaded by the renderer.
	std::string editorImage;
	/// @brief Sampler the script applies to every stage that does not state its own.
	///
	/// Empty when the script says nothing, which is the common case: a stage that binds a
	/// texture gets the default sampler. Writing `sampler` once at surface level is the
	/// opt-in for a multi-stage material whose passes share one sampler.
	std::optional<SamplerDescription> sampler;
	/// @brief Script-local texture name table; stage and slot indices index into this.
	std::vector<std::string> texturePaths;
	/// @brief Named per-slot texture bindings (`textureSlot <slot> { ... }` blocks).
	///
	/// Each binding owns its path index, sampler, texCoord set, UV transform and factor, which is
	/// what lets a script author clearcoat normals, sheen roughness or transmission masks without
	/// faking them as extra stages.
	std::array<TextureBinding, TextureSlotCount> textures {};
	/// @brief Additional texture-stack layers (`textureLayer <slot> <stack> { ... }` blocks).
	std::vector<TextureLayer> textureLayers;
	/// @brief Core base-colour factor; white means "the texture's own colour".
	glm::vec4 baseColourFactor { 1.0f, 1.0f, 1.0f, 1.0f };
	/// @brief Core metallic factor; a legacy script surface stays dielectric unless it says otherwise.
	float metallicFactor = 0.0f;
	/// @brief Core perceptual roughness factor; a legacy script surface is fully rough by default.
	float roughnessFactor = 1.0f;
	/// @brief Core emissive factor.
	glm::vec3 emissiveFactor { 0.0f, 0.0f, 0.0f };
	/// @brief Core emissive multiplier.
	float emissiveStrength = 1.0f;
	/// @brief Core normal-map scale.
	float normalScale = 1.0f;
	/// @brief Core occlusion strength.
	float occlusionStrength = 1.0f;
	/// @brief Legacy ambient colour (`AI_MATKEY_COLOR_AMBIENT`).
	glm::vec3 ambientColour { 0.0f, 0.0f, 0.0f };
	/// @brief Legacy Phong/Blinn specular colour (`AI_MATKEY_COLOR_SPECULAR`).
	glm::vec3 specularColour { 0.0f, 0.0f, 0.0f };
	/// @brief Legacy transparent colour (`AI_MATKEY_COLOR_TRANSPARENT`).
	glm::vec3 transparentColour { 0.0f, 0.0f, 0.0f };
	/// @brief Legacy reflective colour (`AI_MATKEY_COLOR_REFLECTIVE`).
	glm::vec3 reflectiveColour { 0.0f, 0.0f, 0.0f };
	/// @brief Legacy reflectivity scale (`AI_MATKEY_REFLECTIVITY`).
	float reflectivity = 0.0f;
	/// @brief Legacy Phong specular exponent (`AI_MATKEY_SHININESS`).
	float shininess = 0.0f;
	/// @brief Legacy specular strength multiplier (`AI_MATKEY_SHININESS_STRENGTH`).
	float shininessStrength = 1.0f;
	/// @brief Shading model the surface was authored for.
	ShadingModel shadingModel = ShadingModel::Pbr;
	/// @brief Optional custom SPIR-V shader program/stages for this surface.
	CustomShaderSpec customShader;
	/// @brief Clearcoat layer weight; `0` is no layer.
	float clearcoatFactor = 0.0f;
	/// @brief Clearcoat layer roughness.
	float clearcoatRoughness = 0.0f;
	/// @brief Clearcoat normal-map scale.
	float clearcoatNormalScale = 1.0f;
	/// @brief Sheen colour (linear).
	glm::vec3 sheenColourFactor { 0.0f, 0.0f, 0.0f };
	/// @brief Sheen roughness.
	float sheenRoughness = 0.0f;
	/// @brief Transmission fraction.
	float transmissionFactor = 0.0f;
	/// @brief Volume thickness in metres.
	float thicknessFactor = 0.0f;
	/// @brief Volume attenuation distance.
	float attenuationDistance = std::numeric_limits<float>::infinity();
	/// @brief Volume attenuation colour.
	glm::vec3 attenuationColour { 1.0f, 1.0f, 1.0f };
	/// @brief Index of refraction.
	float ior = 1.5f;
	/// @brief Iridescence layer weight.
	float iridescenceFactor = 0.0f;
	/// @brief Thin-film IOR.
	float iridescenceIor = 1.3f;
	/// @brief Lower thin-film thickness bound, nanometres.
	float iridescenceThicknessMinimum = 100.0f;
	/// @brief Upper thin-film thickness bound, nanometres.
	float iridescenceThicknessMaximum = 400.0f;
	/// @brief Anisotropy strength.
	float anisotropyStrength = 0.0f;
	/// @brief Anisotropy rotation in radians.
	float anisotropyRotation = 0.0f;
	/// @brief Dispersion strength.
	float dispersion = 0.0f;
	/// @brief Where transmitted radiance comes from (`refractionMode` directive, §5.6).
	RefractionMode refractionMode = RefractionMode::ScreenSpace;
	/// @brief What `thicknessFactor` means (`refractionType` directive, §5.6).
	RefractionType refractionType = RefractionType::Solid;
	/// @brief Dielectric F0 multiplier.
	float specularFactor = 1.0f;
	/// @brief Dielectric F0 colour.
	glm::vec3 specularColourFactor { 1.0f, 1.0f, 1.0f };
	/// @brief Scattered transmission strength (`KHR_materials_scatter`).
	float scatterStrength = 0.0f;
	/// @brief Scattered transmission tint (linear RGB).
	glm::vec3 multiscatterColourFactor { 1.0f, 1.0f, 1.0f };
	/// @brief Scattered transmission anisotropy.
	float scatterAnisotropy = 0.0f;
	/// @brief Parallax/displacement height scale; `0` is flat.
	float heightScale = 0.0f;
	/// @brief SPOM silhouette clipping switch.
	bool parallaxSilhouetteClip = false;
	/// @brief SPOM curved-surface horizon clipping switch.
	bool parallaxCurvedHorizon = false;
	/// @brief SPOM per-axis curvature for curved-surface horizon clipping.
	glm::vec2 parallaxCurvature { 0.0f, 0.0f };
	/// @brief SPOM light-side self-shadow strength in `[0, 1]`.
	float parallaxSelfShadow = 0.0f;
	/// @brief SPOM march iteration count (`1..64`).
	std::uint32_t parallaxSteps = 16;
	/// @brief Detail layer strength in `[0, 1]`; `0` disables the layer.
	float detailStrength = 0.5f;
	/// @brief Detail layer tiling multiplier, relative to the base UVs; positive.
	float detailScale = 8.0f;
	/// @brief Detail quality policy (`off`, `cheap`, `full`).
	DetailQuality detailQuality = DetailQuality::Full;
	/// @brief Detail normal layer strength (`detailNormal` directive, §5.1).
	float detailNormalStrength = 0.0f;
	/// @brief How the detail normal blends with the base normal (`detailNormal` directive).
	DetailNormalBlend detailNormalBlend = DetailNormalBlend::Reoriented;
	/// @brief Macro-variation strength in `[0, 1]`.
	float macroStrength = 0.5f;
	/// @brief Macro-variation tiling multiplier.
	float macroScale = 1.0f;

	/**
	 * @brief Returns the index of a texture path, appending it when it is new.
	 * @param path Path as written in the file.
	 * @return Index into @ref texturePaths.
	 */
	std::uint32_t addTexturePath(std::string_view path);

	/**
	 * @brief Returns the index of a texture path.
	 * @param path Path to look for.
	 * @return Index into @ref texturePaths, or @ref NoIndex when absent.
	 */
	[[nodiscard]] std::uint32_t findTexturePath(std::string_view path) const;
};

/** @brief Switches that change what the parser accepts. */
struct ScriptParseOptions {
	/// @brief Accept Quake's spellings as aliases of the canonical keywords.
	bool allowLegacyKeywords = true;
	/// @brief Reject an unknown keyword instead of reporting it and continuing.
	bool strict = false;
};

/**
 * @brief Parses `.lss` text into surface scripts.
 *
 * The parser is a value: constructing it is free, @ref parse can be called repeatedly, and
 * @ref diagnostics accumulates until @ref clearDiagnostics. A malformed directive is
 * reported and skipped - the rest of the file still parses - because one bad line in a
 * hand-written material file must not hide the other twenty surfaces.
 */
class MH_LOTTE_API ScriptParser
{
  public:
	/**
	 * @brief Constructs a parser.
	 * @param options Accept/diagnose policy.
	 */
	explicit ScriptParser(ScriptParseOptions options = {});

	/**
	 * @brief Parses every surface in a stream.
	 * @param input Text to parse.
	 * @param surfaces Receives the surfaces in file order; appended to.
	 * @return True when the text parsed without a diagnostic.
	 */
	bool parse(std::istream& input, std::vector<SurfaceScript>& surfaces);

	/**
	 * @brief Every diagnostic produced so far, in line order.
	 * @return The diagnostics.
	 */
	[[nodiscard]] const std::vector<ScriptDiagnostic>& diagnostics() const noexcept
	{
		return messages;
	}

	/**
	 * @brief Reports whether anything was diagnosed.
	 * @return True when at least one diagnostic was produced.
	 */
	[[nodiscard]] bool hasErrors() const noexcept { return !messages.empty(); }

	/** @brief Forgets every diagnostic. */
	void clearDiagnostics() noexcept { messages.clear(); }

  private:
	/// @brief Accept/diagnose policy.
	ScriptParseOptions options;
	/// @brief Diagnostics collected so far.
	std::vector<ScriptDiagnostic> messages;
};

/**
 * @brief Parses `.lss` text in one call.
 * @param input Text to parse.
 * @param surfaces Receives the surfaces.
 * @param diagnostics Optional sink for the parser's diagnostics.
 * @param options Accept/diagnose policy.
 * @return True when the text parsed without a diagnostic.
 */
MH_LOTTE_API bool parseSurfaceScripts(std::istream& input, std::vector<SurfaceScript>& surfaces,
									  std::vector<ScriptDiagnostic>* diagnostics = nullptr,
									  ScriptParseOptions options = {});

/**
 * @brief Writes surfaces back as canonical `.lss` text.
 * @param output Stream to write to.
 * @param surfaces Surfaces to write, in order.
 *
 * The writer emits the canonical spellings, so `write(parse(text))` is the normalised form
 * of @p text: parsing it again yields the same surfaces. That round trip is what the tests
 * pin, and it is what makes the writer usable for converting a Quake material into a
 * readable Lotte one.
 */
MH_LOTTE_API void writeSurfaceScripts(std::ostream& output,
									  std::span<const SurfaceScript> surfaces);

/**
 * @brief Finds a surface script by name.
 * @param scripts Scripts to search.
 * @param name Name to look for.
 * @return The script, or `nullptr` when absent.
 */
MH_LOTTE_API const SurfaceScript* findSurfaceScript(std::span<const SurfaceScript> scripts,
													std::string_view name);

/**
 * @brief Resolves a script's texture indices against an external table.
 * @param script Script whose paths are resolved; held by reference, not modified.
 * @param lookup Callback mapping a path to a global texture index, or @ref NoIndex.
 * @return A copy of @p script with every stage index replaced by the resolved one.
 */
MH_LOTTE_API SurfaceScript resolveTexturePaths(
	const SurfaceScript& script,
	const std::function<std::uint32_t(std::string_view)>& lookup);

/**
 * @brief Converts an authored script into the unified material description.
 * @param script Script to convert.
 * @param scriptIndex Index of @p script in its table; stored in
 *        @ref MaterialDescription::script.
 * @return A material whose state starts from glTF's rules and is then overridden by what
 *         the script wrote.
 *
 * The two flags that change the *appearance* rather than the state are applied here:
 * `noLighting` sets @ref MaterialDescription::unlit, and `trans` promotes the alpha mode to
 * @ref AlphaMode::Blend when the script did not say otherwise. Everything else is state,
 * flags and stages.
 */
MH_LOTTE_API MaterialDescription toMaterial(const SurfaceScript& script,
											std::uint32_t scriptIndex = NoIndex);

} // namespace Material
} // namespace Lotte

#endif // LTESURFACESCRIPT_HPP


