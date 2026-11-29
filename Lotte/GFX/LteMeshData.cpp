#include <Lotte/GFX/LteMeshData.hpp>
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
 * @brief Clamps a float to `[low, high]`.
 * @param value Value to clamp.
 * @param low Lower bound.
 * @param high Upper bound.
 * @return The clamped value.
 */
float clampValue(float value, float low, float high) noexcept
{
	return value < low ? low : (value > high ? high : value);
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
	std::uint32_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	const std::uint32_t sign = (bits >> 16) & 0x8000u;
	const int exponent = static_cast<int>((bits >> 23) & 0xFFu) - 127 + 15;
	std::uint32_t mantissa = bits & 0x7FFFFFu;

	if (exponent >= 0x1F)
		return static_cast<std::uint16_t>(sign | 0x7C00u);
	if (exponent <= 0) {
		if (exponent < -10)
			return static_cast<std::uint16_t>(sign);
		mantissa |= 0x800000u;
		const auto shift = static_cast<std::uint32_t>(14 - exponent);
		const std::uint32_t half = mantissa >> shift;
		const std::uint32_t remainder = mantissa & ((1u << shift) - 1u);
		const std::uint32_t halfway = 1u << (shift - 1u);
		return static_cast<std::uint16_t>(sign | (half + (remainder >= halfway ? 1u : 0u)));
	}
	const std::uint16_t base = static_cast<std::uint16_t>(
		sign | (static_cast<std::uint32_t>(exponent) << 10) | (mantissa >> 13));
	return static_cast<std::uint16_t>(base + ((mantissa & 0x1FFFu) >= 0x1000u ? 1u : 0u));
}

float fromHalfFloat(std::uint16_t value)
{
	const std::uint32_t sign = static_cast<std::uint32_t>(value & 0x8000u) << 16;
	const std::uint32_t exponent = (value >> 10) & 0x1Fu;
	std::uint32_t mantissa = value & 0x3FFu;
	std::uint32_t bits = 0;
	if (exponent == 0) {
		if (mantissa == 0) {
			bits = sign;
		} else {
			std::uint32_t shift = 0;
			while ((mantissa & 0x400u) == 0) {
				mantissa <<= 1;
				++shift;
			}
			mantissa &= 0x3FFu;
			bits = sign | ((127u - 15u - shift) << 23) | (mantissa << 13);
		}
	} else if (exponent == 0x1Fu) {
		bits = sign | 0x7F800000u | (mantissa << 13);
	} else {
		bits = sign | ((exponent + 127u - 15u) << 23) | (mantissa << 13);
	}
	float result = 0.0f;
	std::memcpy(&result, &bits, sizeof(result));
	return result;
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
			const long rounded = std::lround(
				normalized ? clampValue(value, 0.0f, 1.0f) * 255.0f
						   : clampValue(value, 0.0f, 255.0f));
			*cursor++ = static_cast<std::uint8_t>(rounded);
			break;
		}
		case Kld::TYPE_SBYTE: {
			const long rounded = std::lround(
				normalized ? clampValue(value, -1.0f, 1.0f) * 127.0f
						   : clampValue(value, -128.0f, 127.0f));
			*cursor++ = static_cast<std::uint8_t>(static_cast<std::int8_t>(rounded));
			break;
		}
		case Kld::TYPE_USHORT: {
			const long rounded = std::lround(
				normalized ? clampValue(value, 0.0f, 1.0f) * 65535.0f
						   : clampValue(value, 0.0f, 65535.0f));
			const auto narrow = static_cast<std::uint16_t>(rounded);
			std::memcpy(cursor, &narrow, 2);
			cursor += 2;
			break;
		}
		case Kld::TYPE_SSHORT: {
			const long rounded = std::lround(
				normalized ? clampValue(value, -1.0f, 1.0f) * 32767.0f
						   : clampValue(value, -32768.0f, 32767.0f));
			const auto narrow = static_cast<std::int16_t>(rounded);
			std::memcpy(cursor, &narrow, 2);
			cursor += 2;
			break;
		}
		case Kld::TYPE_UINT: {
			const auto wide = static_cast<std::uint32_t>(std::lround(clampValue(value, 0.0f, 4.0e9f)));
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
			values[index] = normalized ? float(*cursor) / 255.0f : float(*cursor);
			++cursor;
			break;
		case Kld::TYPE_SBYTE:
			values[index] = normalized ? std::max(float(static_cast<std::int8_t>(*cursor)) / 127.0f, -1.0f)
									   : float(static_cast<std::int8_t>(*cursor));
			++cursor;
			break;
		case Kld::TYPE_USHORT: {
			std::uint16_t narrow = 0;
			std::memcpy(&narrow, cursor, 2);
			cursor += 2;
			values[index] = normalized ? float(narrow) / 65535.0f : float(narrow);
			break;
		}
		case Kld::TYPE_SSHORT: {
			std::int16_t narrow = 0;
			std::memcpy(&narrow, cursor, 2);
			cursor += 2;
			values[index] = normalized
				? std::max(float(narrow) / 32767.0f, -1.0f)
				: float(narrow);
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
	open = -1;
}

} // namespace Gfx
} // namespace Lotte


