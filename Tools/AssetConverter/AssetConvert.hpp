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
#include <Lotte/Asset/LteClipFormat.hpp>
#include <Lotte/Asset/LteMorphFormat.hpp>
#include <Lotte/Asset/LteSkeletonFormat.hpp>
#include <Lotte/Asset/LteSkinFormat.hpp>
#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct aiScene;

namespace Lotte {
namespace Asset {
struct GltfAsset;
} // namespace Asset
} // namespace Lotte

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

/// @brief The canonical files of one character, by record kind.
///
/// Every member is optional except the meshes: the four records of
/// [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.3 exist only when the source had
/// the data they carry. `morphs` is index-aligned with `meshes` (an empty path is a primitive
/// with no morph targets), so `.lmorph` pairs with `.lmesh` by position.
struct CanonicalAssets {
	std::vector<std::filesystem::path> meshes; ///< `.lmesh`, in mesh order.
	std::filesystem::path materials;           ///< `.lss`, or empty.
	std::filesystem::path skeleton;            ///< `.lskel`, or empty.
	std::vector<std::filesystem::path> skins;  ///< `.lskin`.
	std::vector<std::filesystem::path> morphs; ///< `.lmorph`, index-aligned with `meshes`.
	std::vector<std::filesystem::path> clips;  ///< `.lanim`.
};

/**
 * @brief The records a source file carries, before they are written.
 *
 * `morphs` is index-aligned with the built meshes: an empty entry is a primitive without morph
 * targets. That is the same order the `.lmesh` files are written in, so a `.lmorph` pairs with
 * its `.lmesh` by index.
 */
struct ConvertedRecords {
	/// @brief The master skeleton, when the source has a skin.
	std::optional<Lotte::Asset::SkeletonRecord> skeleton;
	/// @brief One skin per joint-index space.
	std::vector<Lotte::Asset::SkinRecord> skins;
	/// @brief Morph records, index-aligned with the built meshes.
	std::vector<std::optional<Lotte::Asset::MorphRecord>> morphs;
	/// @brief One clip per animation.
	std::vector<Lotte::Asset::ClipRecord> clips;
};

/**
 * @brief Builds the four records of a glTF 2.0 document.
 * @param asset Imported document with its buffer bytes.
 * @param meshes Built meshes, in @ref Lotte::Asset::buildMeshes order.
 * @param report Receives a line for every dropped or minted name.
 * @return The records; empty members when the document has nothing of that kind.
 */
ConvertedRecords gltfRecords(const Lotte::Asset::GltfAsset& asset,
							 const std::vector<Lotte::Gfx::MeshData>& meshes,
							 ConversionReport& report);

/**
 * @brief Builds the four records of an Assimp scene.
 * @param scene Parsed scene.
 * @param meshes Built meshes, one per `aiMesh`, in scene order.
 * @param meshWorlds World transform baked into each mesh's vertices, by mesh index.
 * @param report Receives a line for every lossy decision.
 * @return The records; Assimp sources give a skeleton, skins, morph targets and node
 *         translation/rotation/scale clips.
 *
 * The morph targets' deltas are rotated by @p meshWorlds too: Assimp hands both the base
 * vertices and the anim-mesh vertices in the node's space, so a delta read from them points
 * along the source's axes - and without the same rotation the `jawOpen` target of a Z-up FBX
 * pulled the chin backwards (`-Z`) instead of down (`-Y`) once the vertices were baked.
 */
ConvertedRecords assimpRecords(const aiScene& scene,
							   const std::vector<Lotte::Gfx::MeshData>& meshes,
							   const std::vector<glm::mat4>& meshWorlds,
							   ConversionReport& report);

/// @brief Reads one `.lskel` file through the runtime reader.
std::optional<Lotte::Asset::SkeletonRecord> loadSkeleton(const std::filesystem::path& path,
		std::string& error);
/// @brief Writes one `.lskel` file through the runtime writer.
bool saveSkeleton(const std::filesystem::path& path, const Lotte::Asset::SkeletonRecord& record,
		std::string& error);
/// @brief Reads one `.lskin` file through the runtime reader.
std::optional<Lotte::Asset::SkinRecord> loadSkin(const std::filesystem::path& path,
		std::string& error);
/// @brief Writes one `.lskin` file through the runtime writer.
bool saveSkin(const std::filesystem::path& path, const Lotte::Asset::SkinRecord& record,
		std::string& error);
/// @brief Reads one `.lmorph` file through the runtime reader.
std::optional<Lotte::Asset::MorphRecord> loadMorph(const std::filesystem::path& path,
		std::string& error);
/// @brief Writes one `.lmorph` file through the runtime writer.
bool saveMorph(const std::filesystem::path& path, const Lotte::Asset::MorphRecord& record,
		std::string& error);
/// @brief Reads one `.lanim` file through the runtime reader.
std::optional<Lotte::Asset::ClipRecord> loadClip(const std::filesystem::path& path,
		std::string& error);
/// @brief Writes one `.lanim` file through the runtime writer.
bool saveClip(const std::filesystem::path& path, const Lotte::Asset::ClipRecord& record,
		std::string& error);
/// @brief Reads one `.lvis` file through the runtime reader.
std::optional<Lotte::Asset::VisemeTrack> loadVisemeTrack(const std::filesystem::path& path,
		std::string& error);
/// @brief Writes one `.lvis` file through the runtime writer.
bool saveVisemeTrack(const std::filesystem::path& path, const Lotte::Asset::VisemeTrack& track,
		std::string& error);

/**
 * @brief Expands a `.lvis` viseme track against an `.lvmap` map into a `.lanim` clip.
 * @param track `.lvis` track (from `Tools/VoiceAnalyser`).
 * @param map `.lvmap` text map for the face (`Lotte::Asset::parseVisemeMap`).
 * @param morph `.lmorph` record of the face's morph set: the weight vector's length and order.
 * @param output `.lanim` file to write.
 * @param clipName Clip identity; empty keeps the track's name.
 * @param report Receives the written file name.
 * @return True on success.
 *
 * This is the "no new sampler" expansion of
 * [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.4, run at cook time: the result is
 * an ordinary clip a runtime plays through its existing morph sampler.
 */
bool expandVisemes(const std::filesystem::path& track, const std::filesystem::path& map,
		const std::filesystem::path& morph, const std::filesystem::path& output,
		const std::string& clipName, ConversionReport& report);

/**
 * @brief Writes the four records of a conversion into @p directory.
 * @param directory Output directory.
 * @param stem Output name stem.
 * @param records Records to write.
 * @param report Receives a "wrote" line per file.
 * @return False on a write failure (the report's error says which file).
 */
bool writeRecords(const std::filesystem::path& directory, const std::string& stem,
				  const ConvertedRecords& records, ConversionReport& report);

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
 * @brief Writes every canonical file in @p assets as one glTF 2.0 document.
 * @param assets Meshes, material table and the optional four records.
 * @param output `.gltf` file to write; the buffer lands next to it as `<stem>.bin`.
 * @param report Receives the written file names and every lossy decision.
 * @return True on success.
 *
 * A skeleton becomes the joint node tree, a skin its `skin` object (binding every mesh that
 * carries `JOINTS_0`/`WEIGHTS_0`), a morph record its mesh's `targets` and
 * `extras.targetNames`, and a clip an `animation`. What glTF cannot carry - a `Visibility`
 * track - is reported.
 */
bool toGltf(const CanonicalAssets& assets, const std::filesystem::path& output,
			ConversionReport& report);

/**
 * @brief Exports every canonical file in @p assets through Assimp's exporters.
 * @param assets Meshes, material table and the optional four records.
 * @param output File to write.
 * @param formatId Assimp export format id (`collada`, `gltf2`, ...).
 * @param report Receives the written file name and every lossy decision.
 * @return True on success.
 *
 * A skeleton becomes the node hierarchy and the mesh `aiBone`s, a skin their offsets, a clip
 * an `aiAnimation`, and a morph record the mesh's `aiAnimMesh` targets. Notes and visibility
 * tracks have no Assimp spelling and are reported.
 */
bool toAssimp(const CanonicalAssets& assets, const std::filesystem::path& output,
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
