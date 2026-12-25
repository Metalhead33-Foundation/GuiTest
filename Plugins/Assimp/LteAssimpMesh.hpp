#ifndef LTEASSIMPMESH_HPP
#define LTEASSIMPMESH_HPP
/**
 * @file LteAssimpMesh.hpp
 * @brief `aiMesh` to @ref Lotte::Gfx::MeshData - the Assimp half of the mesh pipeline.
 *
 * Assimp and glTF answer the same question differently: glTF hands over *accessors* that
 * point into a buffer, Assimp hands over *decoded arrays* (`mVertices`, `mNormals`,
 * `mTextureCoords[8]`, `mColors[8]`, `mTangents`, `mBitangents`, `mBones`). This header
 * flattens the second into the same channel-described mesh the first produces, so a mesh
 * from either source reaches the renderer through one type.
 *
 * @section lte_assimp_mesh_bones Bones are channels, and the engine caps influences
 *
 * `aiBone::mWeights` is a per-bone sparse list, so the per-vertex influence set has to be
 * inverted here: the builder walks every bone once, collects `(joint, weight)` per vertex,
 * keeps the strongest @ref Lotte::Asset::AssimpMeshOptions::maxInfluences and renormalises.
 * Four is the default because that is what the engine will skin with (hard skinning only,
 * see [`docs/graphics/MATERIALS.md`](../../docs/graphics/MATERIALS.md) §7); Assimp itself
 * imposes no cap, which is precisely why the cap belongs to the consumer.
 *
 * @note Assimp is a run-time dependency of Lotte today and is expected to move to tooling
 *       eventually (deferred indefinitely, `docs/graphics/MATERIALS.md` §6.1). This header is
 *       the only mesh code that includes an Assimp header, so that move deletes one file.
 */
#include <Lotte/LotteLib.hpp>
#include <Assimp/AssimpLib.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <cstdint>

struct aiMesh;

namespace Lotte {
namespace Asset {

/** @brief Per-channel storage choices for an Assimp mesh build. */
struct AssimpMeshOptions {
	/// @brief Format of positions.
	Kld::PrimitiveType positionFormat = Kld::F32x3;
	/// @brief Format of normals.
	Kld::PrimitiveType normalFormat = Kld::F32x3;
	/// @brief Format of tangents (handedness is not in `aiMesh`; the fourth lane is `1`).
	Kld::PrimitiveType tangentFormat = Kld::F32x4;
	/// @brief Format of every texture coordinate set.
	Kld::PrimitiveType texCoordFormat = Kld::F32x2;
	/// @brief Format of every colour set.
	Kld::PrimitiveType colourFormat = Kld::UN8x4;
	/// @brief Format of joint indices.
	Kld::PrimitiveType jointsFormat = Kld::U8x4;
	/// @brief Format of joint weights.
	Kld::PrimitiveType weightsFormat = Kld::UN8x4;
	/// @brief Influences kept per vertex; the rest are dropped and the rest renormalised.
	std::uint32_t maxInfluences = 4;
};

/**
 * @brief Builds one `aiMesh`.
 * @param mesh Assimp mesh to convert.
 * @param material Material index the submesh draws with, or
 *        `~std::uint32_t(0)` when unknown.
 * @param options Per-channel formats and the influence cap.
 * @return The mesh. Positions are mandatory; every other channel appears only when the
 *         source has it.
 *
 * Faces with more than three indices are fan-triangulated, which is what
 * `aiProcess_Triangulate` would have done and what a mesh without that flag still needs.
 */
MH_ASSIMP_API Gfx::MeshData buildMesh(const aiMesh& mesh, std::uint32_t material,
									 const AssimpMeshOptions& options = {});

/**
 * @brief Builds one `aiMesh` with no material.
 * @param mesh Assimp mesh to convert.
 * @param options Per-channel formats and the influence cap.
 * @return The mesh.
 */
MH_ASSIMP_API Gfx::MeshData buildMesh(const aiMesh& mesh,
									 const AssimpMeshOptions& options = {});

} // namespace Asset
} // namespace Lotte

#endif // LTEASSIMPMESH_HPP
