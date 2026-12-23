#ifndef LTEMESHDATA_HPP
#define LTEMESHDATA_HPP
/**
 * @file LteMeshData.hpp
 * @brief The CPU-side mesh: a channel layout, an interleaved vertex blob, indices and
 *        submeshes - the thing every importer produces and `MeshBuilder` uploads.
 *
 * Three inputs produce this type, and that is the whole point of it existing:
 *
 * | Input | Producer |
 * |---|---|
 * | glTF 2.0 | `Asset/LteGltfMesh` (opt-in with the importer, `GLTF=1`) |
 * | Assimp (`aiMesh`) | `Asset/LteAssimpMesh` |
 * | the `.lmesh` binary | `GFX/LteMeshFormat` |
 *
 * A fourth producer - a procedural mesh, a debug shape, a GUI grid - writes the same object
 * directly. Nothing downstream knows where the bytes came from.
 *
 * @section lte_mesh_data_channels Channels, not structs
 *
 * A mesh is *one* interleaved vertex blob plus a @ref Lotte::Gfx::VertexLayout describing it
 * ([`LteVertexFormat.hpp`](LteVertexFormat.hpp)). A source with position, normals, one UV
 * set and joints produces a layout of four channels; a source with eight UV sets produces
 * eleven. The writer is typed by *channel and format*, not by a C++ struct:
 *
 * ```cpp
 * MeshData mesh { VertexLayoutBuilder {}
 *     .with(VertexChannel::Position)
 *     .with(VertexChannel::TexCoord0, Kld::F2x16)
 *     .build() };
 * for (const auto& vertex : source) {
 *     const std::uint32_t index = mesh.pushVertex();
 *     mesh.setVertexChannel(index, VertexChannel::Position, vertex.position);
 *     mesh.setVertexChannel(index, VertexChannel::TexCoord0, vertex.uv);
 * }
 * mesh.appendIndices(source.indices);
 * ```
 *
 * `setVertexChannel` converts the floats a source provides into whatever the layout says -
 * half floats, normalised 8-bit - so an importer never writes packing code and a packed mesh
 * never needs a different importer.
 *
 * @section lte_mesh_data_submeshes Submeshes
 *
 * One `aiMesh` or one glTF `mesh` can hold several materials, and one draw call cannot. A
 * submesh records `(material, indexOffset, indexCount, vertexOffset)`, which is exactly what
 * @ref Lotte::Gfx::MeshDrawRange needs, so a builder turns a submesh into a draw with no
 * re-derivation. A mesh with one material still has one submesh, so "number of submeshes" is
 * never a special case in a caller.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One byte of vertex or index data, as it sits in the blob. */
using MeshByte = std::byte;

/**
 * @brief One drawable range of a mesh: one material's share of the index buffer.
 *
 * `vertexOffset` is signed because a merge (meshoptimizer, a Blender exporter, our own
 * batching) can place a primitive's vertices before the base of its index range.
 */
struct MeshSubmesh {
	/// @brief Index into the asset's material table, or @ref Material::NoIndex.
	std::uint32_t material = ~std::uint32_t(0);
	/// @brief First index of this submesh.
	std::uint32_t indexOffset = 0;
	/// @brief Number of indices.
	std::uint32_t indexCount = 0;
	/// @brief Vertex offset added to every index of this submesh.
	std::int32_t vertexOffset = 0;
};

/** @brief One material's merged submeshes, preserving first-seen material order. */
struct MaterialBatch {
	std::uint32_t material = ~std::uint32_t(0);
	std::vector<MeshSubmesh> submeshes;
};

/**
 * @brief Groups submeshes by material for the first batching pass.
 * @param submeshes Submeshes in draw order.
 * @return Batches in first-seen material order, preserving submesh order within each batch.
 */
[[nodiscard]] inline std::vector<MaterialBatch> batchSubmeshesByMaterial(
		std::span<const MeshSubmesh> submeshes)
{
	std::vector<MaterialBatch> batches;
	for (const MeshSubmesh& submesh : submeshes) {
		if (submesh.indexCount == 0) continue;
		const auto found = std::find_if(batches.begin(), batches.end(),
			[&](const MaterialBatch& batch) { return batch.material == submesh.material; });
		if (found == batches.end()) {
			MaterialBatch batch;
			batch.material = submesh.material;
			batch.submeshes.push_back(submesh);
			batches.push_back(std::move(batch));
		} else {
			found->submeshes.push_back(submesh);
		}
	}
	return batches;
}

/**
 * @brief One bicubic patch attached to a CPU mesh for displacement/tessellation.
 *
 * The control points are in mesh-local space, row-major `(u, v)`, matching `BezierPatch`.
 * Keeping them separate from the triangle vertex blob is what lets a `.lmesh`/procedural
 * producer retain patch topology until a tessellation pre-pass or `TessellationPass` consumes it.
 */
struct MeshPatch {
	std::array<glm::vec3, 16> controlPoints {};
	std::uint32_t material = ~std::uint32_t(0);
};

/**
 * @brief The CPU-side mesh: layout, vertices, indices, submeshes.
 *
 * Owns its storage and is interleaved: `vertexBytes().size() == vertexCount * stride`.
 */
class MH_LOTTE_API MeshData
{
  public:
	/**
	 * @brief Constructs an empty mesh with a fixed layout.
	 * @param vertexLayout Layout of the vertices; moved in.
	 */
	explicit MeshData(VertexLayout vertexLayout);

	/**
	 * @brief The vertex layout.
	 * @return The layout.
	 */
	[[nodiscard]] const VertexLayout& vertexLayout() const noexcept { return layout; }

	/**
	 * @brief The interleaved vertex bytes.
	 * @return The blob.
	 */
	[[nodiscard]] std::span<const MeshByte> vertexBytes() const noexcept { return vertices; }

	/**
	 * @brief Number of vertices.
	 * @return `vertexBytes().size() / stride`.
	 */
	[[nodiscard]] std::uint32_t vertexCount() const noexcept
	{
		return layout.stride() ? static_cast<std::uint32_t>(vertices.size() / layout.stride())
							   : 0;
	}

	/**
	 * @brief The index buffer.
	 * @return The indices.
	 */
	[[nodiscard]] std::span<const std::uint32_t> indices() const noexcept { return indexData; }

	/**
	 * @brief Number of indices.
	 * @return The index count.
	 */
	[[nodiscard]] std::uint32_t indexCount() const noexcept
	{
		return static_cast<std::uint32_t>(indexData.size());
	}

	/**
	 * @brief The submeshes, in the order they were opened.
	 * @return The submeshes.
	 */
	[[nodiscard]] std::span<const MeshSubmesh> submeshes() const noexcept { return ranges; }

	/**
	 * @brief Mesh name, for diagnostics and for the binary format.
	 * @return The name.
	 */
	[[nodiscard]] const std::string& name() const noexcept { return meshName; }

	/**
	 * @brief Renames the mesh.
	 * @param value New name.
	 */
	void setName(std::string value) { meshName = std::move(value); }

	/**
	 * @brief Appends one zero-filled vertex.
	 * @return Index of the new vertex, for @ref setVertexChannel.
	 */
	std::uint32_t pushVertex();

	/**
	 * @brief Copies one attribute of one vertex, converting into the layout's format.
	 * @param vertex Vertex index, as returned by @ref pushVertex.
	 * @param channel Channel to write.
	 * @param values Source components, in channel order.
	 * @return False when the vertex is out of range, the channel is absent from the layout,
	 *         or too few components were supplied.
	 */
	bool setVertexChannel(std::uint32_t vertex, VertexChannel channel,
						  std::span<const float> values);

	/**
	 * @brief Reads one attribute of one vertex back, as floats.
	 * @param vertex Vertex index.
	 * @param channel Channel to read.
	 * @param values Receives the components.
	 * @return The number of components written, `0` on failure.
	 */
	std::size_t vertexChannel(std::uint32_t vertex, VertexChannel channel,
							  std::span<float> values) const;

	/**
	 * @brief Appends whole vertices from a raw blob.
	 * @param bytes Interleaved vertex bytes; its size must be a multiple of the stride.
	 * @return True when the bytes were appended.
	 *
	 * This is how a reader (or a serializer) hands over vertices it did not build through
	 * @ref setVertexChannel; the stride invariant is enforced here, once.
	 */
	bool appendVertexBytes(std::span<const MeshByte> bytes);

	/**
	 * @brief Appends one already-formed submesh.
	 * @param submesh Submesh to append; ignored when its index count is zero.
	 */
	void addSubmesh(const MeshSubmesh& submesh);

	/**
	 * @brief Appends indices.
	 * @param values Indices to append; the caller applies the vertex base.
	 */
	void appendIndices(std::span<const std::uint32_t> values);

	/**
	 * @brief Appends one index.
	 * @param value Index to append.
	 */
	void pushIndex(std::uint32_t value) { indexData.push_back(value); }

	/**
	 * @brief Opens a submesh that collects the indices appended after this call.
	 * @param material Material index the submesh draws with.
	 * @param vertexOffset Base vertex added to every index of the submesh.
	 * @return The submesh index, for diagnostics.
	 *
	 * The default is `0`, because every producer in this tree writes *absolute* indices: an
	 * importer that appends a primitive's vertices and then its indices addresses them
	 * directly. A producer that writes indices *relative* to the submesh's first vertex (a
	 * meshoptimizer remap, a merged atlas) passes the base explicitly - and only then.
	 */
	std::uint32_t openSubmesh(std::uint32_t material = ~std::uint32_t(0),
							  std::int32_t vertexOffset = 0);

	/**
	 * @brief Closes the open submesh.
	 * @return The finished submesh; `indexCount` is `0` when no indices were appended.
	 */
	MeshSubmesh closeSubmesh();

	/** @brief Appends one displacement/tessellation patch. */
	void addPatch(const MeshPatch& patch) { patches_.push_back(patch); }
	/** @brief Patch topology stored with the mesh (empty for triangle-only meshes). */
	[[nodiscard]] std::span<const MeshPatch> patches() const noexcept { return patches_; }
	/** @brief Number of stored patches. */
	[[nodiscard]] std::uint32_t patchCount() const noexcept
	{
		return static_cast<std::uint32_t>(patches_.size());
	}

	/**
	 * @brief Whether a submesh is currently open.
	 * @return True between @ref openSubmesh and @ref closeSubmesh.
	 */
	[[nodiscard]] bool hasOpenSubmesh() const noexcept { return open >= 0; }

	/** @brief Drops all vertices, indices and submeshes, keeping the layout. */
	void clear() noexcept;

  private:
	/// @brief The vertex layout.
	VertexLayout layout;
	/// @brief Interleaved vertex bytes.
	std::vector<MeshByte> vertices;
	/// @brief The index buffer.
	std::vector<std::uint32_t> indexData;
	/// @brief Closed submeshes.
	std::vector<MeshSubmesh> ranges;
	/// @brief Optional Bézier/displacement patch topology.
	std::vector<MeshPatch> patches_;
	/// @brief Mesh name.
	std::string meshName;
	/// @brief Frame the open submesh started at; `-1` when none is open.
	std::int64_t open = -1;
	/// @brief Index the open submesh started at.
	std::uint32_t openIndexStart = 0;
	/// @brief Base vertex the open submesh declares.
	std::int32_t openVertexOffset = 0;
	/// @brief Material of the open submesh.
	std::uint32_t openMaterial = ~std::uint32_t(0);
};

/**
 * @brief Writes one attribute into a vertex, converting floats to the destination format.
 * @param destination First byte of the attribute (`vertex + descriptor.offset`).
 * @param type Destination format.
 * @param values Source components.
 * @return True when the write fit the format; false when @p count is too small.
 *
 * Supported: `F32xN`, `F1x16`-`F4x16` (half), `U8xN`, `UN8xN` (clamped to `[0, 1]`),
 * `S8xN`, `U16xN`, `UN16xN`, `U32xN`. Anything Kaldi cannot express yet (packed normals) is
 * unreachable, because @ref VertexLayoutBuilder cannot name it.
 */
MH_LOTTE_API bool writeAttribute(MeshByte* destination, Kld::PrimitiveType type,
								 std::span<const float> values);

/**
 * @brief Reads one attribute and converts it to floats.
 * @param source First byte of the attribute.
 * @param type Source format.
 * @param values Receives the components.
 * @return The number of components written.
 */
MH_LOTTE_API std::size_t readAttribute(const MeshByte* source, Kld::PrimitiveType type,
									   std::span<float> values);

/**
 * @brief Converts a float to IEEE 754 binary16.
 * @param value Value to convert.
 * @return The half-float bit pattern.
 *
 * A byte-level adapter over `half_float::half` from `Elvavena/Util/Math/half.hpp`; the
 * conversion itself stays owned there.
 */
MH_LOTTE_API std::uint16_t toHalfFloat(float value);

/**
 * @brief Converts IEEE 754 binary16 to a float.
 * @param value Half-float bit pattern.
 * @return The value.
 */
MH_LOTTE_API float fromHalfFloat(std::uint16_t value);

} // namespace Gfx
} // namespace Lotte

#endif // LTEMESHDATA_HPP


