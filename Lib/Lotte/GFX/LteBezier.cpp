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

bool BezierTopology::isValid() const noexcept
{
	if (patchesU == 0 || patchesV == 0)
		return false;
	const std::size_t width = std::size_t(patchesU) * 3u + 1u;
	const std::size_t height = std::size_t(patchesV) * 3u + 1u;
	return controlPoints.size() == width * height;
}

BezierPatch patchAt(const BezierTopology& topology, std::uint32_t u, std::uint32_t v) noexcept
{
	BezierPatch patch;
	if (!topology.isValid() || u >= topology.patchesU || v >= topology.patchesV)
		return patch;
	const std::size_t width = std::size_t(topology.patchesU) * 3u + 1u;
	for (std::uint32_t row = 0; row < 4; ++row)
		for (std::uint32_t column = 0; column < 4; ++column)
			patch.controlPoints[row * 4 + column] =
				topology.controlPoints[(std::size_t(v) * 3u + row) * width
					+ (std::size_t(u) * 3u + column)];
	return patch;
}

namespace {

/// @brief Largest distance of a cubic's interior control points from its chord.
float cubicChordError(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2,
		const glm::vec3& p3) noexcept
{
	const glm::vec3 chord = p3 - p0;
	const float lengthSquared = glm::dot(chord, chord);
	if (lengthSquared <= 1e-12f)
		return std::max(glm::length(p1 - p0), glm::length(p2 - p0));
	const glm::vec3 direction = chord / std::sqrt(lengthSquared);
	const glm::vec3 a = (p1 - p0) - direction * glm::dot(p1 - p0, direction);
	const glm::vec3 b = (p2 - p0) - direction * glm::dot(p2 - p0, direction);
	return std::max(glm::length(a), glm::length(b));
}

} // namespace

std::uint32_t bezierPatchLevel(const BezierPatch& patch, const glm::vec3& viewPosition,
		const BezierTessellationSettings& settings) noexcept
{
	const float tolerance = std::max(settings.tolerance, 1e-6f);
	std::uint32_t maxLevel = std::clamp(settings.maxLevel, 1u, 64u);
	const std::uint32_t minLevel = std::clamp(settings.minLevel, 1u, maxLevel);
	maxLevel = std::max(maxLevel, minLevel);
	const std::array<glm::vec3, 16>& p = patch.controlPoints;
	float error = 0.0f;
	for (std::uint32_t row = 0; row < 4; ++row)
		error = std::max(error, cubicChordError(p[row * 4], p[row * 4 + 1],
			p[row * 4 + 2], p[row * 4 + 3]));
	for (std::uint32_t column = 0; column < 4; ++column)
		error = std::max(error, cubicChordError(p[column], p[4 + column],
			p[8 + column], p[12 + column]));
	const glm::vec3 centre = evaluate(patch, 0.5f, 0.5f);
	const float distance = std::max(glm::length(viewPosition - centre), 1e-3f);
	const float scale = error / (distance * tolerance);
	const auto level = static_cast<std::uint32_t>(std::ceil(std::sqrt(std::max(scale, 0.0f))));
	return std::clamp(level, minLevel, maxLevel);
}

std::size_t BezierTessellation::vertexCount() const noexcept
{
	std::size_t total = 0;
	for (const BezierPatchMesh& mesh : patches)
		total += mesh.vertices.size();
	return total;
}

std::size_t BezierTessellation::triangleCount() const noexcept
{
	std::size_t total = 0;
	for (const BezierPatchMesh& mesh : patches)
		total += mesh.indices.size() / 3u;
	return total;
}

BezierTessellation tessellateBezierSurface(const BezierTopology& topology,
		const glm::vec3& viewPosition, const BezierTessellationSettings& settings)
{
	BezierTessellation result;
	if (!topology.isValid())
		return result;
	const std::size_t count = topology.patchCount();
	std::vector<BezierPatch> patches;
	patches.reserve(count);
	std::vector<std::uint32_t> levels(count, 1u);
	for (std::uint32_t v = 0; v < topology.patchesV; ++v) {
		for (std::uint32_t u = 0; u < topology.patchesU; ++u) {
			const BezierPatch patch = patchAt(topology, u, v);
			patches.push_back(patch);
			levels[std::size_t(v) * topology.patchesU + u] = bezierPatchLevel(patch, viewPosition,
				settings);
		}
	}
	// Seam stitching: raise both sides of every shared edge to the larger level until the grid is
	// consistent. Levels only grow, so the flood terminates.
	bool changed = true;
	while (changed) {
		changed = false;
		for (std::uint32_t v = 0; v < topology.patchesV; ++v) {
			for (std::uint32_t u = 0; u < topology.patchesU; ++u) {
				const std::size_t index = std::size_t(v) * topology.patchesU + u;
				const auto raise = [&levels, &changed](std::size_t first, std::size_t second) {
					if (levels[first] == levels[second])
						return;
					const std::uint32_t level = std::max(levels[first], levels[second]);
					levels[first] = level;
					levels[second] = level;
					changed = true;
				};
				if (u + 1 < topology.patchesU)
					raise(index, index + 1);
				if (v + 1 < topology.patchesV)
					raise(index, index + topology.patchesU);
			}
		}
	}
	for (std::uint32_t v = 0; v < topology.patchesV; ++v) {
		for (std::uint32_t u = 0; u < topology.patchesU; ++u) {
			const std::size_t index = std::size_t(v) * topology.patchesU + u;
			const BezierPatch& patch = patches[index];
			BezierPatchMesh mesh;
			mesh.patchU = u;
			mesh.patchV = v;
			mesh.level = levels[index];
			const std::uint32_t level = mesh.level;
			const std::uint32_t stride = level + 1u;
			mesh.vertices.reserve(std::size_t(stride) * stride);
			for (std::uint32_t iv = 0; iv < stride; ++iv) {
				for (std::uint32_t iu = 0; iu < stride; ++iu) {
					const float fu = float(iu) / float(level);
					const float fv = float(iv) / float(level);
					BezierMeshVertex vertex;
					vertex.position = evaluateBezierPatch(patch, fu, fv);
					vertex.normal = bezierNormal(patch, fu, fv);
					vertex.uv = glm::fvec2(fu, fv);
					mesh.vertices.push_back(vertex);
				}
			}
			mesh.indices.reserve(std::size_t(level) * level * 6u);
			for (std::uint32_t iv = 0; iv < level; ++iv) {
				for (std::uint32_t iu = 0; iu < level; ++iu) {
					const std::uint32_t a = iv * stride + iu;
					const std::uint32_t b = a + 1u;
					const std::uint32_t c = a + stride;
					const std::uint32_t d = c + 1u;
					mesh.indices.push_back(a);
					mesh.indices.push_back(b);
					mesh.indices.push_back(c);
					mesh.indices.push_back(b);
					mesh.indices.push_back(d);
					mesh.indices.push_back(c);
				}
			}
			result.patches.push_back(std::move(mesh));
		}
	}
	return result;
}

std::size_t displaceBezierTopology(BezierTopology& topology,
				   const BezierDisplacementSettings& settings)
{
	if (!topology.isValid() || settings.amplitude == 0.0f)
		return 0u;
	glm::vec3 direction = settings.direction;
	const float lengthSquared = glm::dot(direction, direction);
	if (lengthSquared <= 1e-12f)
		direction = glm::vec3(0.0f, 1.0f, 0.0f);
	else
		direction /= std::sqrt(lengthSquared);
	const float frequency = settings.frequency != 0.0f ? settings.frequency : 1.0f;
	for (glm::vec3& point : topology.controlPoints) {
		const float height = settings.amplitude
			* std::sin(point.x * frequency) * std::cos(point.z * frequency);
		point += direction * height;
	}
	return topology.controlPoints.size();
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

BezierPatchStream buildBezierPatchStream(std::span<const MeshPatch> patches)
{
	BezierPatchStream stream;
	stream.patchCount = static_cast<std::uint32_t>(patches.size());
	if (patches.empty()) {
		return stream;
	}
	stream.vertices.reserve(patches.size() * 16u);
	stream.indices.reserve(patches.size() * 16u);
	for (std::size_t patch = 0; patch < patches.size(); ++patch) {
		for (std::size_t corner = 0; corner < 16u; ++corner) {
			stream.vertices.push_back(patches[patch].controlPoints[corner]);
			stream.indices.push_back(static_cast<std::uint32_t>(patch * 16u + corner));
		}
	}
	return stream;
}

} // namespace Gfx
} // namespace Lotte
