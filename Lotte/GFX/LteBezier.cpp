#include <Lotte/GFX/LteBezier.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gfx {
namespace {

glm::fvec4 bernstein(float t) noexcept
{
	const float u = 1.0f - t;
	return glm::fvec4(u * u * u, 3.0f * u * u * t, 3.0f * u * t * t, t * t * t);
}

glm::vec3 evaluate(const BezierPatch& patch, float u, float v) noexcept
{
	const glm::fvec4 bu = bernstein(u);
	const glm::fvec4 bv = bernstein(v);
	glm::vec3 result(0.0f);
	for (std::uint32_t row = 0; row < 4; ++row)
		for (std::uint32_t column = 0; column < 4; ++column)
			result += patch.controlPoints[row * 4 + column] * (bu[column] * bv[row]);
	return result;
}

} // namespace

glm::vec3 evaluateBezierPatch(const BezierPatch& patch, float u, float v) noexcept
{
	return evaluate(patch, std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f));
}

glm::vec3 bezierNormal(const BezierPatch& patch, float u, float v) noexcept
{
	const float cu = std::clamp(u, 0.0f, 1.0f);
	const float cv = std::clamp(v, 0.0f, 1.0f);
	constexpr float epsilon = 1e-3f;
	const glm::vec3 du = evaluate(patch, std::min(cu + epsilon, 1.0f), cv)
		- evaluate(patch, std::max(cu - epsilon, 0.0f), cv);
	const glm::vec3 dv = evaluate(patch, cu, std::min(cv + epsilon, 1.0f))
		- evaluate(patch, cu, std::max(cv - epsilon, 0.0f));
	const glm::vec3 n = glm::cross(du, dv);
	if (glm::dot(n, n) <= 1e-12f)
		return glm::vec3(0.0f, 1.0f, 0.0f);
	return glm::normalize(n);
}

void recordBezierDraw(CommandBuffer& commands, Kld::HandleId pipeline,
		Kld::HandleId indexBuffer, std::uint32_t firstIndex, std::int32_t baseVertex,
		std::uint32_t firstPatch, std::uint32_t patchCount, std::uint32_t controlPoints)
{
	if (pipeline == 0 || patchCount == 0)
		return;
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline } } });
	const std::uint32_t points = controlPoints == 0 ? 16u : controlPoints;
	commands.push({ Kld::Opcode::DrawPatches,
		{ .opDrawPatches = { indexBuffer, firstIndex, baseVertex, firstPatch, patchCount,
			points } } });
}

} // namespace Gfx
} // namespace Lotte
