#ifndef LTEGLFTMESH_HPP
#define LTEGLFTMESH_HPP
/**
 * @file LteGltfMesh.hpp
 * @brief glTF accessors to a @ref Lotte::Gfx::MeshData - the importer's other half.
 *
 * `LteGltfIO` answers "what does the document say"; this header answers "what are the
 * bytes". It reads the accessors the document points at (using the buffer bytes the importer
 * retains, see @ref Lotte::Asset::GltfAsset::buffers), maps glTF attributes onto
 * @ref Lotte::Gfx::VertexChannel values, and emits one @ref Lotte::Gfx::MeshData per
 * primitive - the form `MeshBuilder` uploads and `LteMeshFormat` serialises.
 *
 * The split is deliberate: materials and scene structure are useful without geometry (a tool
 * can inspect a file, a server can validate it), and geometry is what needs the megabytes.
 * It is also why this header lives in the same plugin as the importer.
 *
 * @section lte_gltf_mesh_formats Formats are a policy, not a fact
 *
 * Every channel's storage is a @ref Lotte::Asset::GltfMeshOptions field with a shipping default:
 * `F32x3` positions and normals, `F32x2` UVs, `UN8x4` colours and weights, `U8x4` joints. A
 * caller that wants a compact shadow-caster or a fat editor mesh changes the options, not the
 * code path, and the same document produces either.
 */
#include <Lotte/LotteLib.hpp>
#include <Gltf/GltfLib.hpp>
#include <Gltf/LteGltfIO.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMorphTarget.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Asset {

/** @brief Per-channel storage choices for a glTF mesh build. */
struct GltfMeshOptions {
	/// @brief Format of `POSITION`.
	Kld::PrimitiveType positionFormat = Kld::F32x3;
	/// @brief Format of `NORMAL`.
	Kld::PrimitiveType normalFormat = Kld::F32x3;
	/// @brief Format of `TANGENT` (the fourth component carries handedness).
	Kld::PrimitiveType tangentFormat = Kld::F32x4;
	/// @brief Format of every `TEXCOORD_n`.
	Kld::PrimitiveType texCoordFormat = Kld::F32x2;
	/// @brief Format of every `COLOR_n`.
	Kld::PrimitiveType colourFormat = Kld::UN8x4;
	/// @brief Format of `JOINTS_n`.
	Kld::PrimitiveType jointsFormat = Kld::U8x4;
	/// @brief Format of `WEIGHTS_n`.
	Kld::PrimitiveType weightsFormat = Kld::UN8x4;
	/// @brief Whether `JOINTS_n`/`WEIGHTS_n` are carried when the primitive has them.
	bool includeSkinning = true;
	/// @brief Whether `TANGENT` is carried when the primitive has it.
	bool includeTangents = true;
};

/**
 * @brief Builds one primitive of one mesh.
 * @param asset Imported document; must have its buffer bytes (@ref GltfAsset::hasBuffers).
 * @param meshIndex Index into @ref GltfAsset::meshes.
 * @param primitiveIndex Index into the mesh's primitives.
 * @param options Per-channel formats.
 * @param error Optional sink for a one-sentence reason on failure.
 * @return The mesh, or `std::nullopt`.
 */
MH_GLTF_API std::optional<Gfx::MeshData> buildPrimitive(
	const GltfAsset& asset, std::uint32_t meshIndex, std::uint32_t primitiveIndex,
	const GltfMeshOptions& options = {}, std::string* error = nullptr);

/**
 * @brief Reads one primitive's morph targets into a @ref Lotte::Gfx::MorphTargetSet.
 * @param asset Imported document; must have its buffer bytes.
 * @param meshIndex Index into @ref GltfAsset::meshes.
 * @param primitiveIndex Index into the mesh's primitives.
 * @param output Receives the targets and the mesh's default weights; cleared first.
 * @param error Optional sink for a one-sentence reason on failure.
 * @return True when the primitive has no targets or every target was read; false on a malformed
 *         target accessor (the output is empty then).
 *
 * POSITION/NORMAL/TANGENT target accessors map to `MorphTarget`'s position/normal/tangent arrays
 * in the same vertex order @ref buildPrimitive uses (the base POSITION accessor's count). The
 * mesh's `weights` become the initial target weights; a missing weight is zero.
 */
MH_GLTF_API bool buildMorphTargetSet(const GltfAsset& asset, std::uint32_t meshIndex,
		std::uint32_t primitiveIndex, Gfx::MorphTargetSet& output,
		std::string* error = nullptr);

/**
 * @brief Builds every primitive of one mesh.
 * @param asset Imported document.
 * @param meshIndex Index into @ref GltfAsset::meshes.
 * @param options Per-channel formats.
 * @param error Optional sink for a one-sentence reason.
 * @return One mesh per primitive, in document order; empty on failure.
 */
MH_GLTF_API std::vector<Gfx::MeshData> buildMesh(const GltfAsset& asset,
												 std::uint32_t meshIndex,
												 const GltfMeshOptions& options = {},
												 std::string* error = nullptr);

/**
 * @brief Builds every primitive of every mesh in a document.
 * @param asset Imported document.
 * @param options Per-channel formats.
 * @param error Optional sink for a one-sentence reason.
 * @return One mesh per primitive, in document order; empty on failure.
 *
 * Each mesh is named `<mesh name>#<primitive index>`, because a glTF mesh can hold several
 * primitives with different attribute sets and therefore different layouts.
 */
MH_GLTF_API std::vector<Gfx::MeshData> buildMeshes(const GltfAsset& asset,
													const GltfMeshOptions& options = {},
													std::string* error = nullptr);

/**
 * @brief Reads one accessor as a flat float array, every component in document order.
 * @param asset Imported document; must have its buffer bytes (@ref GltfAsset::hasBuffers).
 * @param accessorIndex Index into @ref GltfAsset::accessors.
 * @param output Receives `count * components` floats; cleared first.
 * @param error Optional sink for a one-sentence reason on failure.
 * @return True when every element was read and converted to float.
 *
 * This is the reader an animation clip needs: a keyframe input or output accessor is a flat
 * float array whose element count and width come from the accessor itself. A normalized integer
 * component decodes to its float value, exactly as a vertex attribute does.
 */
MH_GLTF_API bool readFloatAccessor(const GltfAsset& asset, std::uint32_t accessorIndex,
								      std::vector<float>& output, std::string* error = nullptr);

/**
 * @brief Reads a skin's inverse bind matrices as `mat4`s, one per joint, in joint order.
 * @param asset Imported document; must have its buffer bytes (@ref GltfAsset::hasBuffers).
 * @param skinIndex Index into @ref GltfAsset::skins.
 * @param output Receives one matrix per joint; identities when the document omits the accessor.
 * @param error Optional sink for a one-sentence reason on failure.
 * @return True when every matrix was read.
 *
 * This is the data half of [`LteSkinPalette.hpp`](../../Lib/Lotte/GFX/LteSkinPalette.hpp)'s palette: the
 * bind matrices are what a scene-side skin record carries (`Scene::SceneSkinNode`), what a
 * future `.lskin` draft would store, and what @ref buildSkinPalette composes with a joint's
 * world transform. A document that omits `inverseBindMatrices` is legal - the bind pose is the
 * node's own - and produces identities.
 */
MH_GLTF_API bool readInverseBindMatrices(const GltfAsset& asset, std::uint32_t skinIndex,
									   std::vector<glm::mat4>& output, std::string* error = nullptr);

/**
 * @brief Builds a skin's joint palette from its inverse bind matrices.
 * @param asset Imported document.
 * @param skinIndex Index into @ref GltfAsset::skins.
 * @param jointWorldTransforms World transform of each joint, in the skin's joint order.
 * @param palette Receives one `jointWorld * inverseBind` matrix per joint.
 * @param error Optional sink for a one-sentence reason.
 * @return True when the palette was filled.
 *
 * A skin whose document omits `inverseBindMatrices` (legal: the bind pose is the node's own)
 * produces the world transforms unchanged, which is what the specification means. The bind
 * matrices themselves come from @ref readInverseBindMatrices, which is also what a scene-side
 * skin record reads them through. The
 * matrices are `mat4`, the first of the two palette representations
 * ([`LteSkinPalette.hpp`](../../Lib/Lotte/GFX/LteSkinPalette.hpp)); a dual-quaternion palette would be a
 * conversion of this same array.
 */
MH_GLTF_API bool buildSkinPalette(const GltfAsset& asset, std::uint32_t skinIndex,
								   std::span<const glm::mat4> jointWorldTransforms,
								   Gfx::SkinPalette& palette, std::string* error = nullptr);

} // namespace Asset
} // namespace Lotte

#endif // LTEGLFTMESH_HPP
