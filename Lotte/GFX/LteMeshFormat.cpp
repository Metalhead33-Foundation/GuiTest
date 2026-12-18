#include <Lotte/GFX/LteMeshFormat.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Stream type used by the format: big endian, one device.
using MeshStream = Elv::Io::DataStream<Elv::Util::Endian::Big>;

/**
 * @brief Encodes one index buffer big-endian, word by word.
 * @param indices Indices to encode.
 * @return The bytes.
 */
std::vector<std::byte> encodeIndices(std::span<const std::uint32_t> indices)
{
	std::vector<std::byte> bytes(indices.size() * 4);
	for (std::size_t index = 0; index < indices.size(); ++index) {
		const std::uint32_t value = indices[index];
		bytes[index * 4 + 0] = static_cast<std::byte>((value >> 24) & 0xFFu);
		bytes[index * 4 + 1] = static_cast<std::byte>((value >> 16) & 0xFFu);
		bytes[index * 4 + 2] = static_cast<std::byte>((value >> 8) & 0xFFu);
		bytes[index * 4 + 3] = static_cast<std::byte>(value & 0xFFu);
	}
	return bytes;
}

/**
 * @brief Decodes one big-endian index buffer.
 * @param bytes Bytes to decode.
 * @param indices Receives the indices.
 * @return True when @p bytes holds a whole number of indices.
 */
bool decodeIndices(std::span<const std::byte> bytes, std::vector<std::uint32_t>& indices)
{
	if (bytes.size() % 4 != 0)
		return false;
	indices.resize(bytes.size() / 4);
	for (std::size_t index = 0; index < indices.size(); ++index) {
		const auto* word = reinterpret_cast<const unsigned char*>(bytes.data() + index * 4);
		indices[index] = (std::uint32_t(word[0]) << 24) | (std::uint32_t(word[1]) << 16)
			| (std::uint32_t(word[2]) << 8) | std::uint32_t(word[3]);
	}
	return true;
}

/**
 * @brief Fails a write with a message.
 * @param result Result to fill in.
 * @param status Status to report.
 * @param message Detail.
 * @return The same result, for `return failWrite(...)`.
 */
MeshWriteResult failWrite(MeshWriteResult result, MeshFileStatus status, std::string message)
{
	result.status = status;
	result.message = std::move(message);
	return result;
}

/**
 * @brief Fails a read with a message.
 * @param status Status to report.
 * @param message Detail.
 * @return A result that carries no mesh.
 */
MeshReadResult failRead(MeshFileStatus status, std::string message)
{
	MeshReadResult result;
	result.status = status;
	result.message = std::move(message);
	return result;
}

} // namespace

MeshWriteResult writeMesh(Elv::Io::Device& device, const MeshData& mesh)
{
	MeshWriteResult result;
	if (!device.isValid())
		return failWrite(result, MeshFileStatus::DeviceError, "the device is not open");

	const VertexLayout& layout = mesh.vertexLayout();
	if (layout.empty() || layout.stride() == 0)
		return failWrite(result, MeshFileStatus::BadLayout, "the mesh has no vertex layout");
	if (mesh.vertexBytes().size() > MeshFilePayloadLimit
		|| mesh.indices().size() * 4 > MeshFilePayloadLimit)
		return failWrite(result, MeshFileStatus::Truncated, "the mesh is too large to write");

	MeshStream stream(device);
	stream << MeshFileMagic << MeshFileVersion << std::uint16_t { 0 };
	stream << mesh.name();
	stream << std::uint32_t(layout.stride()) << mesh.vertexCount();

	const auto& attributes = layout.attributes();
	stream << static_cast<std::uint8_t>(attributes.size());
	for (const Kld::AttributeDescriptor& attribute : attributes) {
		VertexChannel channel = VertexChannel::Custom0;
		if (!channelFromSemantic(attribute.SemanticName, attribute.SemanticIndex, channel))
			return failWrite(result, MeshFileStatus::BadLayout,
							 "a layout attribute names no known channel");
		stream << static_cast<std::uint8_t>(channel)
			   << static_cast<std::uint16_t>(attribute.type);
	}

	if (device.write(mesh.vertexBytes()) != mesh.vertexBytes().size())
		return failWrite(result, MeshFileStatus::DeviceError,
						 "the vertex payload was not written");

	stream << mesh.indexCount();
	const std::vector<std::byte> indexBytes = encodeIndices(mesh.indices());
	if (!indexBytes.empty()
		&& device.write(std::span<const std::byte>(indexBytes)) != indexBytes.size())
		return failWrite(result, MeshFileStatus::DeviceError, "the index payload was not written");

	const std::span<const MeshSubmesh> submeshes = mesh.submeshes();
	stream << static_cast<std::uint32_t>(submeshes.size());
	for (const MeshSubmesh& submesh : submeshes) {
		stream << submesh.material << submesh.indexOffset << submesh.indexCount
			   << submesh.vertexOffset;
	}
	if (!device.flush())
		return failWrite(result, MeshFileStatus::DeviceError, "the device refused the flush");
	return result;
}

MeshReadResult readMesh(Elv::Io::Device& device)
{
	if (!device.isValid())
		return failRead(MeshFileStatus::DeviceError, "the device is not open");

	MeshStream stream(device);
	std::uint32_t magic = 0;
	std::uint16_t version = 0;
	std::uint16_t flags = 0;
	stream >> magic >> version >> flags;
	if (magic != MeshFileMagic)
		return failRead(MeshFileStatus::BadMagic, "the stream is not a .lmesh file");
	if (version != MeshFileVersion)
		return failRead(MeshFileStatus::BadVersion,
						"unsupported .lmesh version " + std::to_string(version));

	std::string name;
	stream >> name;
	std::uint32_t stride = 0;
	std::uint32_t vertexCount = 0;
	stream >> stride >> vertexCount;
	if (stride == 0)
		return failRead(MeshFileStatus::BadLayout, "the file declares a zero stride");
	if (std::uint64_t(stride) * vertexCount > MeshFilePayloadLimit)
		return failRead(MeshFileStatus::Truncated, "the vertex payload is implausibly large");

	std::uint8_t channelCount = 0;
	stream >> channelCount;
	if (channelCount == 0 || channelCount > VertexChannelCount)
		return failRead(MeshFileStatus::BadLayout, "the file declares an impossible channel count");

	VertexLayoutBuilder builder;
	for (std::uint8_t index = 0; index < channelCount; ++index) {
		std::uint8_t channelValue = 0;
		std::uint16_t formatValue = 0;
		stream >> channelValue >> formatValue;
		if (channelValue >= VertexChannelCount)
			return failRead(MeshFileStatus::BadLayout, "the file names an unknown channel");
		const auto format = static_cast<Kld::PrimitiveType>(formatValue);
		if (primitiveTypeSize(format) == 0)
			return failRead(MeshFileStatus::BadLayout, "the file names an unknown vertex format");
		builder.with(static_cast<VertexChannel>(channelValue), format);
	}
	VertexLayout layout = builder.build();
	if (layout.stride() != stride)
		return failRead(MeshFileStatus::BadLayout,
						"the file's stride disagrees with its channel list");

	MeshData mesh(std::move(layout));
	mesh.setName(std::move(name));

	const std::size_t vertexBytes = std::size_t(stride) * vertexCount;
	if (vertexBytes != 0) {
		std::vector<std::byte> vertices(vertexBytes);
		if (device.read(std::span<std::byte>(vertices)) != vertexBytes)
			return failRead(MeshFileStatus::Truncated, "the vertex payload ended early");
		if (!mesh.appendVertexBytes(vertices))
			return failRead(MeshFileStatus::BadLayout, "the vertex payload is not a whole number of vertices");
	}

	std::uint32_t indexCount = 0;
	stream >> indexCount;
	if (std::uint64_t(indexCount) * 4 > MeshFilePayloadLimit)
		return failRead(MeshFileStatus::Truncated, "the index payload is implausibly large");
	std::vector<std::uint32_t> indices;
	if (indexCount != 0) {
		std::vector<std::byte> indexBytes(std::size_t(indexCount) * 4);
		if (device.read(std::span<std::byte>(indexBytes)) != indexBytes.size())
			return failRead(MeshFileStatus::Truncated, "the index payload ended early");
		if (!decodeIndices(indexBytes, indices))
			return failRead(MeshFileStatus::Truncated,
							"the index payload is not a whole number of words");
		mesh.appendIndices(indices);
	}

	std::uint32_t submeshCount = 0;
	stream >> submeshCount;
	if (submeshCount > (1u << 20))
		return failRead(MeshFileStatus::Truncated,
						"the file declares an implausible submesh count");
	for (std::uint32_t index = 0; index < submeshCount; ++index) {
		MeshSubmesh submesh;
		stream >> submesh.material >> submesh.indexOffset >> submesh.indexCount
			>> submesh.vertexOffset;
		mesh.addSubmesh(submesh);
	}

	MeshReadResult result;
	result.mesh = std::move(mesh);
	return result;
}

namespace {

std::uint32_t floatBits(float value) noexcept
{
	std::uint32_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	return bits;
}

float bitsFloat(std::uint32_t bits) noexcept
{
	float value = 0.0f;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

} // namespace

MeshWriteResult writeBezierTopology(Elv::Io::Device& device, const BezierTopology& topology)
{
	MeshWriteResult result;
	if (!device.isValid())
		return failWrite(result, MeshFileStatus::DeviceError, "the device is not open");
	if (!topology.isValid())
		return failWrite(result, MeshFileStatus::BadLayout, "the topology lattice is invalid");
	const std::uint32_t points = static_cast<std::uint32_t>(topology.controlPoints.size());
	if (std::uint64_t(points) * 12u > MeshFilePayloadLimit)
		return failWrite(result, MeshFileStatus::Truncated, "the lattice is implausibly large");
	MeshStream stream(device);
	stream << BezierPatchFileMagic << BezierPatchFileVersion << std::uint16_t { 0 };
	stream << topology.patchesU << topology.patchesV << points;
	for (const glm::vec3& point : topology.controlPoints) {
		stream << floatBits(point.x) << floatBits(point.y) << floatBits(point.z);
	}
	if (!device.flush())
		return failWrite(result, MeshFileStatus::DeviceError, "the device refused the flush");
	return result;
}

BezierTopologyReadResult readBezierTopology(Elv::Io::Device& device)
{
	BezierTopologyReadResult result;
	const auto fail = [&result](MeshFileStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		return result;
	};
	if (!device.isValid())
		return fail(MeshFileStatus::DeviceError, "the device is not open");
	MeshStream stream(device);
	std::uint32_t magic = 0;
	std::uint16_t version = 0;
	std::uint16_t flags = 0;
	stream >> magic >> version >> flags;
	if (magic != BezierPatchFileMagic)
		return fail(MeshFileStatus::BadMagic, "the stream is not a Bézier patch file");
	if (version != BezierPatchFileVersion)
		return fail(MeshFileStatus::BadVersion,
"unsupported Bézier patch version " + std::to_string(version));
	std::uint32_t patchesU = 0;
	std::uint32_t patchesV = 0;
	std::uint32_t points = 0;
	stream >> patchesU >> patchesV >> points;
	if (patchesU == 0 || patchesV == 0)
		return fail(MeshFileStatus::BadLayout, "the file declares zero patches");
	const std::uint64_t expected = std::uint64_t(patchesU * 3u + 1u) * (patchesV * 3u + 1u);
	if (expected != points || expected * 12u > MeshFilePayloadLimit)
		return fail(MeshFileStatus::BadLayout, "the lattice size disagrees with the patch counts");
	BezierTopology topology;
	topology.patchesU = patchesU;
	topology.patchesV = patchesV;
	topology.controlPoints.resize(points);
	for (glm::vec3& point : topology.controlPoints) {
		std::uint32_t x = 0;
		std::uint32_t y = 0;
		std::uint32_t z = 0;
		stream >> x >> y >> z;
		point = glm::vec3(bitsFloat(x), bitsFloat(y), bitsFloat(z));
	}
	result.topology = std::move(topology);
	return result;
}

} // namespace Gfx
} // namespace Lotte


