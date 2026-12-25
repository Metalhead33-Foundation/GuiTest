#ifndef LTEASSIMMATERIAL_HPP
#define LTEASSIMMATERIAL_HPP
/**
 * @file LteAssimpMaterial.hpp
 * @brief `aiMaterial` to @ref Lotte::Material::MaterialDescription - the Assimp material bridge.
 *
 * Assimp's material model is older than glTF's metallic-roughness model: it carries diffuse,
 * specular, ambient, emissive, transparent and reflective colours, Phong shininess, a shading
 * model, blend flags, opacity, and *stacks* of textures with per-layer blend, operation,
 * mapping, axis, UV source, wrap modes and flags. This bridge reads all of those
 * `AI_MATKEY_*` properties into the one `MaterialDescription`, where they are also expressed by
 * `.lss`; nothing downstream sees an `aiMaterial`.
 *
 * The bridge is intentionally a separate translation unit and the public header only forward
 * declares `aiMaterial`: Assimp is a temporary run-time dependency of Lotte and may move to
 * tooling later. The returned path table is the analogue of `GltfAsset::textures`: indices in
 * @ref Lotte::Material::TextureBinding::texture name entries in it.
 *
 * @note `AI_MATKEY_NAME` is copied to @ref Lotte::Material::MaterialDescription::name;
 *       `AI_MATKEY_COLOR_DIFFUSE` becomes `baseColourFactor.rgb`, `OPACITY` becomes
 *       `baseColourFactor.a`, and `TWOSIDED` / `BLEND_FUNC` / `ENABLE_WIREFRAME` /
 *       `SHADING_MODEL` drive the resolved state and shading model. Assimp's legacy fields
 *       (`ambientColour`, `specularColour`, `transparentColour`, `reflectiveColour`,
 *       `reflectivity`, `shininess`, `shininessStrength`) stay first-class on the
 *       `MaterialDescription` and are not folded into unrelated PBR fields.
 */
#include <Lotte/LotteLib.hpp>
#include <Assimp/AssimpLib.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <string>
#include <vector>

struct aiMaterial;

namespace Lotte {
namespace Asset {

/** @brief The result of converting one `aiMaterial`: the unified description and its paths. */
struct AssimpMaterialData {
	/// @brief The unified material description; texture indices point into @ref texturePaths.
	Material::MaterialDescription material;
	/**
	 * @brief Texture path table indexed by @ref Material::TextureBinding::texture.
	 *
	 * Duplicate paths are collapsed to one entry, because the model binds textures by index and
	 * the asset's texture table is path-keyed.
	 */
	std::vector<std::string> texturePaths;
};

/**
 * @brief Converts one `aiMaterial` into the unified material model.
 * @param source Assimp material to read.
 * @return The description and its texture-path table.
 *
 * Missing properties keep Assimp's documented defaults (`COLOR_DIFFUSE` black, `OPACITY` 1,
 * `SHININESS` 0, `SHININESS_STRENGTH` 1, `REFRACTI` 1, `SHADING_MODEL` Gouraud, `BLEND_FUNC`
 * Default, `TWOSIDED`/`WIREFRAME` false, texture operation multiply, mapping UV, wrap repeat,
 * flags none). The installed Assimp header's PBR `AI_MATKEY_*` additions are mapped too when
 * present, so a modern Assimp material keeps its metallic/roughness, clearcoat, sheen,
 * transmission, volume, emissive-intensity and anisotropy values.
 */
MH_ASSIMP_API AssimpMaterialData importAssimpMaterial(const aiMaterial& source);

} // namespace Asset
} // namespace Lotte

#endif // LTEASSIMMATERIAL_HPP
