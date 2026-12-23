#ifndef ASSETCONVERT_HPP
#define ASSETCONVERT_HPP
/**
 * @file AssetConvert.hpp
 * @brief The asset converter's library half: glTF/Assimp to `.lmesh`/`.lss` and back.
 *
 * `docs/ASSET_PIPELINE.md` §3.1 describes the tool this header implements: a console
 * program in the shape of `Tools/ShaderGen` that turns third-party asset files into the
 * engine's canonical files and back again. The conversions live here rather than in
 * `main.cpp` so that the test suite exercises the same translation units the tool ships.
 *
 * @section assetconvert_directions Directions
 *
 * | Direction | Entry point | What it writes |
 * |---|---|---|
 * | glTF 2.0 (`.gltf`, `.glb`) to canonical | @ref AssetConvert::toCanonical | one `.lss` (the material table, in document order) and one `.lmesh` per primitive |
 * | Assimp-readable file to canonical | @ref AssetConvert::toCanonical | the same two, with Assimp's material indices as the table |
 * | canonical to glTF 2.0 | @ref AssetConvert::toGltf | `<output>.gltf` plus `<output>.bin` |
 * | canonical to an Assimp export format | @ref AssetConvert::toAssimp | whatever format id the caller names (`obj`, `collada`, `gltf2`, ...) |
 *
 * **Lossy is deliberate.** Skeletons, animations, morph targets and skins have no canonical
 * file yet (`docs/ASSET_PIPELINE.md` §2.3), so a conversion drops them and says so in the
 * report; a channel glTF can name but the canonical `.lmesh` vocabulary cannot (a custom
 * attribute) is dropped the same way. A conversion never invents a record for something the
 * engine cannot load.
 *
 * @section assetconvert_materials The material table
 *
 * A `.lmesh`'s submeshes carry a material *index*, and the `.lss` written beside it holds
 * that table in order: mesh submesh index `i` draws `.lss` surface `i`, which is the same
 * ordering glTF's `materials` array and Assimp's `aiScene::mMaterials` use. The conversion
 * into `.lss` goes through @ref AssetConvert::surfaceScriptFromMaterial, the inverse of
 * `Lotte::Material::toMaterial`, so a material that came from `.lss` in the first place
 * survives the round trip with its factors intact.
 *
 * @note The tool links Lotte for the shared model types (`Gfx::MeshData`,
 *       `Material::MaterialDescription`, the glTF and Assimp bridges). That is the
 *       permitted case of the licence policy (`docs/ASSET_PIPELINE.md` §3.2): a
 *       permissively licensed tool may link the Apache-2.0 engine libraries.
 */
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace AssetConvert {

/// @brief One conversion's report: the files written, the decisions taken, and the error.
struct ConversionReport {
	/// @brief What the conversion did, one line per file or lossy decision, in order.
	std::vector<std::string> lines;
	/// @brief Why the conversion failed; empty when it succeeded.
	std::string error;

	/// @brief True when no error was recorded.
	[[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

/**
 * @brief The authored surface script a material description came from.
 * @param material Description to invert.
 * @return The script; `toMaterial(result)` reproduces @p material's appearance fields.
 *
 * `Lotte::Material::toMaterial` copies nearly every field one for one and *derives* three:
 * the alpha mode from `state.blend` / `state.alphaTest` / `SurfaceFlag::Trans`, the cull
 * mode from `doubleSided`, and the unlit switch from `SurfaceFlag::NoLighting`. This
 * function writes those back, so the round trip is exact for everything a script can say.
 * Texture bindings keep the index they had: a caller that owns the description's texture
 * path table (the converter does) remaps them afterwards with
 * `SurfaceScript::addTexturePath`.
 */
Lotte::Material::SurfaceScript surfaceScriptFromMaterial(
	const Lotte::Material::MaterialDescription& material);

/**
 * @brief Converts a glTF/GLB or Assimp-readable file into canonical files.
 * @param source File to read; `.gltf`/`.glb` go through the glTF importer, anything else
 *        through Assimp.
 * @param outputDirectory Directory that receives `<stem>.lss` and `<stem>_<n>.lmesh`; created
 *        when missing.
 * @param report Receives the written file names and every lossy decision.
 * @return True on success; on failure @ref ConversionReport::error says why.
 */
bool toCanonical(const std::filesystem::path& source,
				 const std::filesystem::path& outputDirectory, ConversionReport& report);

/**
 * @brief Writes canonical meshes and their material table as a glTF 2.0 document.
 * @param meshes `.lmesh` files, one glTF mesh each.
 * @param materials `.lss` file holding the material table; may be empty.
 * @param output `.gltf` file to write; the buffer lands next to it as `<stem>.bin`.
 * @param report Receives the written file names and every lossy decision.
 * @return True on success.
 */
bool toGltf(const std::vector<std::filesystem::path>& meshes,
			const std::filesystem::path& materials, const std::filesystem::path& output,
			ConversionReport& report);

/**
 * @brief Exports canonical meshes and their material table through Assimp's exporters.
 * @param meshes `.lmesh` files, one Assimp mesh each.
 * @param materials `.lss` file holding the material table; may be empty.
 * @param output File to write.
 * @param formatId Assimp export format id (`obj`, `collada`, `gltf2`, ...).
 * @param report Receives the written file name and every lossy decision.
 * @return True on success.
 */
bool toAssimp(const std::vector<std::filesystem::path>& meshes,
			  const std::filesystem::path& materials, const std::filesystem::path& output,
			  const std::string& formatId, ConversionReport& report);

/**
 * @brief Reads a file whole.
 * @param path File to read.
 * @return The bytes; empty when the file cannot be read.
 */
std::vector<std::byte> readFileBytes(const std::filesystem::path& path);

/**
 * @brief Writes bytes to a file, creating parent directories.
 * @param path File to write.
 * @param bytes Contents.
 * @return True when the whole file was written.
 */
bool writeFileBytes(const std::filesystem::path& path, std::span<const std::byte> bytes);

/**
 * @brief Reads one `.lmesh` through the same reader the runtime uses.
 * @param path File to read.
 * @param error Receives a one-sentence reason on failure.
 * @return The mesh, or `std::nullopt`.
 */
std::optional<Lotte::Gfx::MeshData> loadMesh(const std::filesystem::path& path,
											 std::string& error);

/**
 * @brief Writes one `.lmesh` through the same writer the runtime uses.
 * @param path File to write.
 * @param mesh Mesh to serialise.
 * @param error Receives a one-sentence reason on failure.
 * @return True when the file was written.
 */
bool saveMesh(const std::filesystem::path& path, const Lotte::Gfx::MeshData& mesh,
			  std::string& error);

} // namespace AssetConvert

#endif // ASSETCONVERT_HPP
