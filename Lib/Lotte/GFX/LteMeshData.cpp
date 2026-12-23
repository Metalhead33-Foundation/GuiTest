#include <Lotte/GFX/LteMeshData.hpp>
#include <Elvavena/Util/Math/ElvNormDenorm.hpp>
#include <Elvavena/Util/Math/half.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Lotte {
namespace Gfx {

namespace {

/**
 * @brief Byte size of one component of a primitive type.
 * @param kind `Kld::TYPE_*` bits of the type.
 * @return Bytes per component, `0` for an unknown kind.
 */
std::uint32_t componentBytes(std::uint8_t kind) noexcept
{
	switch (kind) {
	case Kld::TYPE_FLOAT:
	case Kld::TYPE_UINT:
	case Kld::TYPE_SINT:
		return 4;
	case Kld::TYPE_HALF_FLOAT:
	case Kld::TYPE_USHORT:
	case Kld::TYPE_SSHORT:
		return 2;
	case Kld::TYPE_DOUBLE:
		return 8;
	case Kld::TYPE_UBYTE:
	case Kld::TYPE_SBYTE:
		return 1;
	default:
		return 0;
	}
}

/**
 * @brief Finds the attribute descriptor of one channel.
 * @param layout Layout to search.
 * @param channel Channel to find.
 * @return The descriptor, or `nullptr` when the layout has no such channel.
 *
 * Matching is by the Direct3D semantic and index the channel maps to, which is unique per
 * channel in @ref Lotte::Gfx::VertexChannel - including the custom streams, whose index
 * namespace is separate from the texture coordinate one.
 */
const Kld::AttributeDescriptor* findChannel(const VertexLayout& layout, VertexChannel channel)
{
	const std::string_view name = channelSemanticName(channel);
	const std::uint32_t index = channelSemanticIndex(channel);
	for (const Kld::AttributeDescriptor& attribute : layout.attributes()) {
		if (attribute.SemanticName == name && attribute.SemanticIndex == index)
			return &attribute;
	}
	return nullptr;
}

} // namespace

std::uint16_t toHalfFloat(float value)
{
	static_assert(sizeof(half_float::half) == sizeof(std::uint16_t),
			  "half_float::half must be one 16-bit word");
	const half_float::half half(value);
	std::uint16_t bits = 0;
	std::memcpy(&bits, &half, sizeof(bits));
	return bits;
}

float fromHalfFloat(std::uint16_t value)
{
	static_assert(sizeof(half_float::half) == sizeof(std::uint16_t),
			  "half_float::half must be one 16-bit word");
	half_float::half half;
	std::memcpy(&half, &value, sizeof(value));
	return static_cast<float>(half);
}



bool writeAttribute(MeshByte* destination, Kld::PrimitiveType type,
					std::span<const float> values)
{
	const auto bits = static_cast<std::uint8_t>(type);
	const auto width = bits & Kld::SIZE_MASK;
	const auto kind = static_cast<std::uint8_t>(bits & Kld::TYPE_MASK);
	const bool normalized = (bits & Kld::IS_NORMALIZED) != 0;
	if (width == 0 || componentBytes(kind) == 0 || values.size() < width)
		return false;

	auto* cursor = reinterpret_cast<std::uint8_t*>(destination);
	for (std::uint32_t index = 0; index < width; ++index) {
		const float value = values[index];
		switch (kind) {
		case Kld::TYPE_FLOAT: {
			std::memcpy(cursor, &value, 4);
			cursor += 4;
			break;
		}
		case Kld::TYPE_HALF_FLOAT: {
			const std::uint16_t half = toHalfFloat(value);
			std::memcpy(cursor, &half, 2);
			cursor += 2;
			break;
		}
		case Kld::TYPE_DOUBLE: {
			const double wide = value;
			std::memcpy(cursor, &wide, 8);
			cursor += 8;
			break;
		}
		case Kld::TYPE_UBYTE: {
			if (normalized) {
				*cursor++ = Elv::Util::fdenormalize<std::uint8_t>(value, Elv::Util::Rounding::Nearest);
			} else {
				*cursor++ = static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 255.0f)));
			}
			break;
		}
		case Kld::TYPE_SBYTE: {
			if (normalized) {
				*cursor++ = static_cast<std::uint8_t>(
					Elv::Util::fdenormalize<std::int8_t>(value, Elv::Util::Rounding::Nearest));
			} else {
				*cursor++ = static_cast<std::uint8_t>(
					static_cast<std::int8_t>(std::lround(std::clamp(value, -128.0f, 127.0f))));
			}
			break;
		}
		case Kld::TYPE_USHORT: {
			const auto narrow = normalized
				? Elv::Util::fdenormalize<std::uint16_t>(value, Elv::Util::Rounding::Nearest)
				: static_cast<std::uint16_t>(std::lround(std::clamp(value, 0.0f, 65535.0f)));
			std::memcpy(cursor, &narrow, 2);
			cursor += 2;
			break;
		}
		case Kld::TYPE_SSHORT: {
			const auto narrow = normalized
				? Elv::Util::fdenormalize<std::int16_t>(value, Elv::Util::Rounding::Nearest)
				: static_cast<std::int16_t>(std::lround(std::clamp(value, -32768.0f, 32767.0f)));
			std::memcpy(cursor, &narrow, 2);
			cursor += 2;
			break;
		}
		case Kld::TYPE_UINT: {
			const auto wide = static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 4.0e9f)));
			std::memcpy(cursor, &wide, 4);
			cursor += 4;
			break;
		}
		case Kld::TYPE_SINT: {
			const auto wide = static_cast<std::int32_t>(std::lround(value));
			std::memcpy(cursor, &wide, 4);
			cursor += 4;
			break;
		}
		default:
			return false;
		}
	}
	return true;
}

std::size_t readAttribute(const MeshByte* source, Kld::PrimitiveType type,
						  std::span<float> values)
{
	const auto bits = static_cast<std::uint8_t>(type);
	const auto width = bits & Kld::SIZE_MASK;
	const auto kind = static_cast<std::uint8_t>(bits & Kld::TYPE_MASK);
	const bool normalized = (bits & Kld::IS_NORMALIZED) != 0;
	if (width == 0 || componentBytes(kind) == 0 || values.size() < width)
		return 0;

	const auto* cursor = reinterpret_cast<const std::uint8_t*>(source);
	for (std::uint32_t index = 0; index < width; ++index) {
		switch (kind) {
		case Kld::TYPE_FLOAT: {
			float value = 0.0f;
			std::memcpy(&value, cursor, 4);
			cursor += 4;
			values[index] = value;
			break;
		}
		case Kld::TYPE_HALF_FLOAT: {
			std::uint16_t half = 0;
			std::memcpy(&half, cursor, 2);
			cursor += 2;
			values[index] = fromHalfFloat(half);
			break;
		}
		case Kld::TYPE_DOUBLE: {
			double wide = 0.0;
			std::memcpy(&wide, cursor, 8);
			cursor += 8;
			values[index] = static_cast<float>(wide);
			break;
		}
		case Kld::TYPE_UBYTE:
			values[index] = normalized ? Elv::Util::fnormalize(static_cast<std::uint8_t>(*cursor))
									 : float(*cursor);
			++cursor;
			break;
		case Kld::TYPE_SBYTE:
			values[index] = normalized
				? Elv::Util::fnormalize(static_cast<std::int8_t>(*cursor))
				: float(static_cast<std::int8_t>(*cursor));
			++cursor;
			break;
		case Kld::TYPE_USHORT: {
			std::uint16_t narrow = 0;
			std::memcpy(&narrow, cursor, 2);
			cursor += 2;
			values[index] = normalized ? Elv::Util::fnormalize(narrow) : float(narrow);
			break;
		}
		case Kld::TYPE_SSHORT: {
			std::int16_t narrow = 0;
			std::memcpy(&narrow, cursor, 2);
			cursor += 2;
			values[index] = normalized ? Elv::Util::fnormalize(narrow) : float(narrow);
			break;
		}
		case Kld::TYPE_UINT: {
			std::uint32_t wide = 0;
			std::memcpy(&wide, cursor, 4);
			cursor += 4;
			values[index] = static_cast<float>(wide);
			break;
		}
		case Kld::TYPE_SINT: {
			std::int32_t wide = 0;
			std::memcpy(&wide, cursor, 4);
			cursor += 4;
			values[index] = static_cast<float>(wide);
			break;
		}
		default:
			return 0;
		}
	}
	return width;
}

MeshData::MeshData(VertexLayout vertexLayout)
	: layout(std::move(vertexLayout))
{
}

std::uint32_t MeshData::pushVertex()
{
	const std::uint32_t index = vertexCount();
	vertices.resize(vertices.size() + layout.stride());
	return index;
}

bool MeshData::setVertexChannel(std::uint32_t vertex, VertexChannel channel,
								std::span<const float> values)
{
	if (vertex >= vertexCount())
		return false;
	const Kld::AttributeDescriptor* attribute = findChannel(layout, channel);
	if (!attribute)
		return false;
	MeshByte* destination = vertices.data() + std::size_t(vertex) * layout.stride()
		+ attribute->offset;
	return writeAttribute(destination, attribute->type, values);
}

std::size_t MeshData::vertexChannel(std::uint32_t vertex, VertexChannel channel,
									std::span<float> values) const
{
	if (vertex >= vertexCount())
		return 0;
	const Kld::AttributeDescriptor* attribute = findChannel(layout, channel);
	if (!attribute)
		return 0;
	const MeshByte* source = vertices.data() + std::size_t(vertex) * layout.stride()
		+ attribute->offset;
	return readAttribute(source, attribute->type, values);
}

void MeshData::appendIndices(std::span<const std::uint32_t> values)
{
	indexData.insert(indexData.end(), values.begin(), values.end());
}

bool MeshData::appendVertexBytes(std::span<const MeshByte> bytes)
{
	if (layout.stride() == 0 || bytes.size() % layout.stride() != 0)
		return false;
	vertices.insert(vertices.end(), bytes.begin(), bytes.end());
	return true;
}

void MeshData::addSubmesh(const MeshSubmesh& submesh)
{
	if (submesh.indexCount)
		ranges.push_back(submesh);
}

std::uint32_t MeshData::openSubmesh(std::uint32_t material, std::int32_t vertexOffset)
{
	if (open >= 0)
		closeSubmesh();
	open = 0;
	openMaterial = material;
	openVertexOffset = vertexOffset;
	openIndexStart = indexCount();
	return static_cast<std::uint32_t>(ranges.size());
}

MeshSubmesh MeshData::closeSubmesh()
{
	MeshSubmesh range;
	if (open < 0)
		return range;
	range.material = openMaterial;
	range.indexOffset = openIndexStart;
	range.indexCount = indexCount() - openIndexStart;
	range.vertexOffset = openVertexOffset;
	if (range.indexCount)
		ranges.push_back(range);
	open = -1;
	return range;
}

void MeshData::clear() noexcept
{
	vertices.clear();
	indexData.clear();
	ranges.clear();
	patches_.clear();
	open = -1;
}

} // namespace Gfx
} // namespace Lotte


