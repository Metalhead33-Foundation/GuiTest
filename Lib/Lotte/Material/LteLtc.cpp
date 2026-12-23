/**
 * @file LteLtc.cpp
 * @brief Decodes the bundled 64 x 64 Heitz LTC table and packs its GPU texel pairs.
 *
 * `LteLtcTableData.inc` holds the offline-generated table as binary16 bit patterns (the same
 * precision an RGBA16F texture upload would carry). The decoded `LtcTable` is the one source of
 * truth for both the CPU reference and the forward shader's `StructuredBuffer<float4>`.
 */
#include <Lotte/Material/LteLtc.hpp>
#include <Elvavena/Util/Math/half.hpp>
#include <cstdint>
#include <cstring>
#include <vector>

namespace Lotte {
namespace Material {
namespace {
#include "LteLtcTableData.inc"

/// @brief Decodes one IEEE-754 binary16 bit pattern through the tree's half owner.
/// @param bits Raw half bits from `LteLtcTableData.inc`.
/// @return The value widened to float.
[[nodiscard]] float halfToFloat(std::uint16_t bits) noexcept
{
	static_assert(sizeof(half_float::half) == sizeof(std::uint16_t),
		      "half_float::half must be one 16-bit word");
	half_float::half value;
	std::memcpy(&value, &bits, sizeof(bits));
	return static_cast<float>(value);
}
} // namespace

LtcTable::LtcTable()
{
	matrices_.resize(std::size_t(Size) * Size);
	for (std::uint32_t y = 0; y < Size; ++y) {
		for (std::uint32_t x = 0; x < Size; ++x) {
			const std::size_t index = std::size_t(y) * Size + x;
			const std::uint16_t* matrixHalf = &kLtcMatrixHalf[index * 4u];
			const float inv00 = halfToFloat(matrixHalf[0]);
			const float inv02 = halfToFloat(matrixHalf[1]);
			const float inv20 = halfToFloat(matrixHalf[2]);
			const float inv22 = halfToFloat(matrixHalf[3]);
			LtcMatrix cell;
			cell.matrix = glm::mat3(1.0f);
			// GLM is column-major: these are the four non-zero entries of the normalized
			// inverse matrix (inv00 in column 0 row 0, inv02 in column 0 row 2, inv20 in
			// column 2 row 0, inv22 in column 2 row 2).
			cell.matrix[0][0] = inv00;
			cell.matrix[0][2] = inv02;
			cell.matrix[2][0] = inv20;
			cell.matrix[2][2] = inv22;
			cell.magnitude = glm::fvec2(
				halfToFloat(kLtcGrazingHalf[index * 2u + 0u]),
				halfToFloat(kLtcGrazingHalf[index * 2u + 1u]));
			matrices_[index] = cell;
		}
	}
}

std::vector<glm::fvec4> ltcTableTexels(const LtcTable& table)
{
	const std::span<const LtcMatrix> cells = table.data();
	std::vector<glm::fvec4> texels;
	texels.reserve(cells.size() * 2u);
	for (const LtcMatrix& cell : cells) {
		texels.emplace_back(cell.matrix[0][0], cell.matrix[0][2],
			cell.matrix[2][0], cell.matrix[2][2]);
		texels.emplace_back(cell.magnitude.x, cell.magnitude.y, 0.0f, 0.0f);
	}
	return texels;
}

} // namespace Material
} // namespace Lotte
