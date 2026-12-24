#include <Lotte/GFX/LteMeshUpload.hpp>
#include <algorithm>

namespace Lotte {
namespace Gfx {

UploadedMesh uploadMesh(CommandBuffer& commands, const MeshData& data)
{
	UploadedMesh mesh;
	const std::span<const MeshByte> vertices = data.vertexBytes();
	const std::span<const std::uint32_t> indices = data.indices();
	if (vertices.empty() || indices.empty() || data.vertexLayout().empty())
		return mesh;

	mesh.vertexBuffer.emplace(KldOopDetail::createBuffer(
		commands, static_cast<std::uint32_t>(vertices.size()), Kld::BUFFER_USAGE_VERTEX,
		vertices.data()));
	mesh.indexBuffer.emplace(KldOopDetail::createBuffer(
		commands, static_cast<std::uint32_t>(indices.size() * sizeof(std::uint32_t)),
		Kld::BUFFER_USAGE_INDEX, indices.data()));
	mesh.vertexCounter = data.vertexCount();
	mesh.indexCounter = data.indexCount();
	return mesh;
}

MeshView UploadedMesh::view(const MeshData& data) const
{
	MeshView meshView;
	if (vertexBuffer)
		meshView.vertexBuffer = vertexBuffer->id();
	if (indexBuffer)
		meshView.indexBuffer = indexBuffer->id();
	meshView.layout = &data.vertexLayout().descriptor();
	meshView.vertexCount = vertexCounter;
	meshView.indexCount = indexCounter;
	meshView.indexType = Kld::IndexType::Uint32;
	return meshView;
}

void UploadedMesh::recordBind(CommandBuffer& commands, const MeshData& data,
							  std::uint32_t binding) const
{
	// Qualified: the free recorder in `LteMesh.hpp` shares this member's name.
	Lotte::Gfx::recordBind(commands, view(data), binding);
}

void UploadedMesh::recordVertexUpdate(CommandBuffer& commands, const MeshData& data) const
{
	if (!vertexBuffer || data.vertexCount() != vertexCounter)
		return;
	const std::span<const MeshByte> vertices = data.vertexBytes();
	if (vertices.empty())
		return;
	commands.push({ Kld::Opcode::UpdateBufferObject,
					{ .opUpdateBufferObject = { vertexBuffer->id(), 0,
												static_cast<std::uint32_t>(vertices.size()),
												vertices.data() } } });
}

std::vector<MeshDrawRange> drawRangesOf(const MeshData& data)
{
	std::vector<MeshDrawRange> ranges;
	ranges.reserve(data.submeshes().size());
	for (const MeshSubmesh& submesh : data.submeshes()) {
		MeshDrawRange range;
		range.indexOffset = submesh.indexOffset;
		range.indexCount = submesh.indexCount;
		range.vertexOffset = static_cast<std::uint32_t>(std::max(submesh.vertexOffset, 0));
		range.instanceCount = 1;
		ranges.push_back(range);
	}
	return ranges;
}

} // namespace Gfx
} // namespace Lotte
