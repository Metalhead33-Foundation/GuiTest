#include <Lotte/Material/LteProbeGrid.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Material {

IrradianceProbeGrid::IrradianceProbeGrid(const glm::vec3& minimum, const glm::vec3& maximum,
		glm::uvec3 counts, const glm::vec3& fallback)
	: minimum_(minimum)
	, maximum_(maximum)
	, fallback_(fallback)
	, counts_(counts)
{
	if (counts_.x == 0 || counts_.y == 0 || counts_.z == 0)
		return;
	const std::size_t count = std::size_t(counts_.x) * counts_.y * counts_.z;
	probes_.assign(count, fallback_);
}

bool IrradianceProbeGrid::isValid() const noexcept
{
	if (counts_.x == 0 || counts_.y == 0 || counts_.z == 0)
		return false;
	if (probes_.size() != std::size_t(counts_.x) * counts_.y * counts_.z)
		return false;
	return glm::all(glm::lessThanEqual(minimum_, maximum_))
		&& std::isfinite(minimum_.x + minimum_.y + minimum_.z + maximum_.x + maximum_.y
			+ maximum_.z);
}

bool IrradianceProbeGrid::setProbe(glm::uvec3 index, const glm::vec3& irradiance) noexcept
{
	if (!isValid() || index.x >= counts_.x || index.y >= counts_.y || index.z >= counts_.z)
		return false;
	const std::size_t flat = (std::size_t(index.z) * counts_.y + index.y) * counts_.x + index.x;
	probes_[flat] = irradiance;
	return true;
}

glm::vec3 IrradianceProbeGrid::probe(glm::uvec3 index) const noexcept
{
	if (!isValid() || index.x >= counts_.x || index.y >= counts_.y || index.z >= counts_.z)
		return fallback_;
	const std::size_t flat = (std::size_t(index.z) * counts_.y + index.y) * counts_.x + index.x;
	return probes_[flat];
}

glm::vec3 sampleTrilinearGrid(const glm::vec3& minimum, const glm::vec3& maximum,
		glm::uvec3 counts, std::span<const glm::vec3> values,
		const glm::vec3& position) noexcept
{
	if (counts.x == 0 || counts.y == 0 || counts.z == 0)
		return glm::vec3(0.0f);
	const std::size_t count = std::size_t(counts.x) * counts.y * counts.z;
	if (values.size() < count)
		return glm::vec3(0.0f);
	const glm::vec3 extent = maximum - minimum;
	const glm::vec3 normalized = glm::fvec3(
		extent.x > 0.0f ? (position.x - minimum.x) / extent.x : 0.0f,
		extent.y > 0.0f ? (position.y - minimum.y) / extent.y : 0.0f,
		extent.z > 0.0f ? (position.z - minimum.z) / extent.z : 0.0f);
	const glm::vec3 clamped = glm::clamp(normalized, glm::fvec3(0.0f), glm::fvec3(1.0f));
	const glm::fvec3 coordinate(clamped.x * float(counts.x - 1u),
		clamped.y * float(counts.y - 1u), clamped.z * float(counts.z - 1u));
	const glm::ivec3 lower(static_cast<int>(std::floor(coordinate.x)),
		static_cast<int>(std::floor(coordinate.y)),
		static_cast<int>(std::floor(coordinate.z)));
	const glm::uvec3 low(static_cast<std::uint32_t>(lower.x),
		static_cast<std::uint32_t>(lower.y), static_cast<std::uint32_t>(lower.z));
	const glm::uvec3 high = glm::min(low + glm::uvec3(1u),
		glm::uvec3(counts.x - 1u, counts.y - 1u, counts.z - 1u));
	const glm::fvec3 fraction = coordinate - glm::fvec3(low);
	const auto at = [&values, counts](glm::uvec3 index) {
		const std::size_t flat =
			(std::size_t(index.z) * counts.y + index.y) * counts.x + index.x;
		return values[flat];
	};
	const glm::vec3 c00 = glm::mix(at(glm::uvec3(low.x, low.y, low.z)),
		at(glm::uvec3(high.x, low.y, low.z)), fraction.x);
	const glm::vec3 c10 = glm::mix(at(glm::uvec3(low.x, high.y, low.z)),
		at(glm::uvec3(high.x, high.y, low.z)), fraction.x);
	const glm::vec3 c01 = glm::mix(at(glm::uvec3(low.x, low.y, high.z)),
		at(glm::uvec3(high.x, low.y, high.z)), fraction.x);
	const glm::vec3 c11 = glm::mix(at(glm::uvec3(low.x, high.y, high.z)),
		at(glm::uvec3(high.x, high.y, high.z)), fraction.x);
	const glm::vec3 y0 = glm::mix(c00, c10, fraction.y);
	const glm::vec3 y1 = glm::mix(c01, c11, fraction.y);
	return glm::mix(y0, y1, fraction.z);
}

glm::vec3 IrradianceProbeGrid::irradiance(const glm::vec3& position,
		const glm::vec3& normal) const
{
	(void)normal;
	if (!isValid())
		return fallback_;
	return sampleTrilinearGrid(minimum_, maximum_, counts_, probes_, position);
}

} // namespace Material
} // namespace Lotte
