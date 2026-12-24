#ifndef LTEMESHREADY_HPP
#define LTEMESHREADY_HPP
/**
 * @file LteMeshUpload.hpp
 * @brief The last hop: `MeshData` into Kaldi buffers, and its submeshes into draw ranges.
 *
 * `MeshData` ([`LteMeshData.hpp`](LteMeshData.hpp)) is CPU-side on purpose - it is what an
 * importer produces, what the `.lmesh` format stores and what a test can inspect without a
 * device. This header is the one function between it and a draw:
 *
 * ```cpp
 * const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
 * const UploadedMesh uploaded = uploadMesh(commands, mesh);
 * uploaded.recordBind(commands);
 * for (const MeshDrawRange& range : ranges)
 *     recordDraw(commands, uploaded.view(mesh), range);
 * ```
 *
 * @section lte_mesh_upload_lifetime The two lifetimes, stated once
 *
 * - **The `MeshData` outlives the recorded commands.** Kaldi's payloads carry *pointers* into
 *   caller memory (`OpCreateBufferObject::data`), and the backend reads them at submit time -
 *   the same contract `MeshBuilder` and every other recorder in this tree follows.
 * - **The `MeshData` also outlives the `MeshView`.** A `MeshView` holds a pointer to the
 *   layout's descriptor array, and that array lives inside the `MeshData`'s `VertexLayout`.
 *   `view()` therefore takes the mesh as an argument instead of caching the pointer: a
 *   `MeshView` that outlived its mesh would be a dangling layout, and the type system cannot
 *   express "borrowed from that other object" for a plain aggregate.
 *
 * @section lte_mesh_upload_indexes Indices are 32-bit
 *
 * `MeshData` stores `std::uint32_t` indices, so the uploaded buffer is `Uint32` and
 * `MeshView::indexType` says so. A later 16-bit narrowing pass is a conversion, not a second
 * mesh type - and the 65 535-vertex assets are the minority.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <cstdint>
#include <optional>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief A `MeshData` uploaded into one vertex and one index buffer.
 *
 * Owns the Kaldi buffer proxies (RAII), so dropping it destroys the GPU buffers; the handles
 * stay valid exactly as long as this object does.
 */
class MH_LOTTE_API UploadedMesh
{
  public:
	/** @brief Constructs an empty, invalid mesh. */
	UploadedMesh() = default;

	/** @brief Move-constructs. */
	UploadedMesh(UploadedMesh&&) noexcept = default;
	/** @brief Move-assigns. */
	UploadedMesh& operator=(UploadedMesh&&) noexcept = default;
	/** @brief Not copyable: the buffers are owned. */
	UploadedMesh(const UploadedMesh&) = delete;
	/** @brief Not copyable: the buffers are owned. */
	UploadedMesh& operator=(const UploadedMesh&) = delete;

	/**
	 * @brief Whether both buffers exist.
	 * @return True when @ref uploadMesh found geometry to upload.
	 */
	[[nodiscard]] bool isValid() const noexcept { return vertexBuffer.has_value() && indexBuffer.has_value(); }

	/**
	 * @brief Number of vertices uploaded.
	 * @return The count.
	 */
	[[nodiscard]] std::uint32_t vertexCount() const noexcept { return vertexCounter; }

	/**
	 * @brief Number of indices uploaded.
	 * @return The count.
	 */
	[[nodiscard]] std::uint32_t indexCount() const noexcept { return indexCounter; }

	/**
	 * @brief A view of this mesh, borrowing its layout from @p data.
	 * @param data Mesh whose layout and counts describe the buffers; must outlive the view.
	 * @return The view.
	 */
	[[nodiscard]] MeshView view(const MeshData& data) const;

	/**
	 * @brief Records the vertex and index buffer bindings.
	 * @param commands Dispatcher that receives the commands.
	 * @param binding Vertex buffer binding slot.
	 * @param data Mesh whose layout is bound.
	 */
	void recordBind(CommandBuffer& commands, const MeshData& data, std::uint32_t binding = 0) const;

	/**
	 * @brief Records an update of the vertex buffer from a MeshData with the same vertex count.
	 * @param commands Dispatcher that receives the command.
	 * @param data Mesh supplying the new vertex bytes; must outlive `commands` submission.
	 *
	 * The upload covers the whole vertex buffer. The caller must pass the same layout and vertex
	 * count that were uploaded, because the buffer size is not resized; this is the animation path
	 * for baked world-space vertices.
	 */
	void recordVertexUpdate(CommandBuffer& commands, const MeshData& data) const;

  private:
	/// @brief Lets @ref uploadMesh construct a valid mesh without a public builder.
	friend MH_LOTTE_API UploadedMesh uploadMesh(CommandBuffer& commands, const MeshData& data);

	/// @brief The vertex buffer, when uploaded.
	std::optional<Buffer> vertexBuffer;
	/// @brief The index buffer, when uploaded.
	std::optional<Buffer> indexBuffer;
	/// @brief Vertex count of the upload.
	std::uint32_t vertexCounter = 0;
	/// @brief Index count of the upload.
	std::uint32_t indexCounter = 0;
};

/**
 * @brief Records the creation of both buffers from one `MeshData`.
 * @param commands Dispatcher that receives the commands.
 * @param data Mesh to upload; must outlive the commands (see the file documentation).
 * @return The uploaded mesh, invalid when @p data has no geometry.
 *
 * The payloads point into @p data - no copy is made here, because the backend only needs the
 * bytes once, at submit time.
 */
MH_LOTTE_API UploadedMesh uploadMesh(CommandBuffer& commands, const MeshData& data);

/**
 * @brief Turns a mesh's submeshes into draw ranges.
 * @param data Mesh to read.
 * @return One range per submesh, in submesh order.
 *
 * A `MeshDrawRange` and a `MeshSubmesh` answer the same question (which indices, which
 * material, which vertex base), so the conversion is a field-for-field copy with the signed
 * vertex offset clamped - `recordDraw` takes it unsigned.
 */
MH_LOTTE_API std::vector<MeshDrawRange> drawRangesOf(const MeshData& data);

} // namespace Gfx
} // namespace Lotte

#endif // LTEMESHREADY_HPP
