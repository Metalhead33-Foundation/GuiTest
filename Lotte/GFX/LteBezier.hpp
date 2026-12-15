#ifndef LTEBezier_HPP
#define LTEBezier_HPP
/**
 * @file LteBezier.hpp
 * @brief Bicubic Bézier patch evaluation and the `OpDrawPatches` tessellation seam.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>

namespace Lotte {
namespace Gfx {

/** @brief A bicubic Bézier patch: 16 control points in row-major `(u, v)` order. */
struct BezierPatch {
	std::array<glm::vec3, 16> controlPoints {};
};

/** @brief Evaluates the patch at `(u, v)` in `[0, 1]^2` using the Bernstein basis. */
[[nodiscard]] MH_LOTTE_API glm::vec3 evaluateBezierPatch(const BezierPatch& patch, float u,
		float v) noexcept;

/** @brief Evaluates the patch's geometric normal at `(u, v)`, or `(0, 1, 0)` when degenerate. */
[[nodiscard]] MH_LOTTE_API glm::vec3 bezierNormal(const BezierPatch& patch, float u,
		float v) noexcept;

/** @brief Records one `OpDrawPatches` tessellated draw; `controlPoints` defaults to 16. */
void recordBezierDraw(CommandBuffer& commands, Kld::HandleId pipeline,
		Kld::HandleId indexBuffer, std::uint32_t firstIndex, std::int32_t baseVertex,
		std::uint32_t firstPatch, std::uint32_t patchCount,
		std::uint32_t controlPoints = 16);

} // namespace Gfx
} // namespace Lotte

#endif // LTEBezier_HPP
