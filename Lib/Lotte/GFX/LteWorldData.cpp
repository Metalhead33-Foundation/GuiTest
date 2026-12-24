#include <Lotte/GFX/LteWorldData.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Extinction one box adds at @p world.
float volumeDensity(const FogVolume& volume, const glm::vec3& world) noexcept
{
	if (volume.density <= 0.0f)
		return 0.0f;
	const glm::vec3 extent = glm::max(volume.halfExtent, glm::vec3(1e-6f));
	const glm::vec3 relative = glm::abs(world - volume.centre) / extent;
	const float q = std::max(relative.x, std::max(relative.y, relative.z));
	if (q >= 1.0f)
		return 0.0f;
	const float falloff = std::min(volume.falloff, 1.0f);
	if (falloff <= 1e-6f)
		return volume.density;
	const float start = 1.0f - falloff;
	if (q <= start)
		return volume.density;
	return volume.density * ((1.0f - q) / std::max(1.0f - start, 1e-6f));
}

} // namespace

bool LightgridField::isValid() const noexcept
{
	if (counts.x == 0 || counts.y == 0 || counts.z == 0)
		return false;
	const std::size_t count = std::size_t(counts.x) * counts.y * counts.z;
	if (irradiance.size() != count)
		return false;
	return glm::all(glm::greaterThanEqual(maximum, minimum))
		&& std::isfinite(minimum.x + minimum.y + minimum.z + maximum.x + maximum.y + maximum.z);
}

glm::vec3 LightgridField::sample(const glm::vec3& position) const noexcept
{
	if (!isValid())
		return glm::vec3(0.0f);
	return Lotte::Material::sampleTrilinearGrid(minimum, maximum, counts, irradiance, position);
}

Lotte::Material::IrradianceProbeGrid LightgridField::toProbeGrid(const glm::vec3& fallback) const
{
	if (!isValid())
		return Lotte::Material::IrradianceProbeGrid(glm::vec3(0.0f), glm::vec3(0.0f), glm::uvec3(0u),
			fallback);
	Lotte::Material::IrradianceProbeGrid grid(minimum, maximum, counts, fallback);
	for (std::uint32_t z = 0; z < counts.z; ++z)
		for (std::uint32_t y = 0; y < counts.y; ++y)
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				const std::size_t flat = (std::size_t(z) * counts.y + y) * counts.x + x;
				grid.setProbe(glm::uvec3(x, y, z), irradiance[flat]);
			}
	return grid;
}

float FogVolumeScene::densityAt(const glm::vec3& world) const noexcept
{
	float total = std::max(ambientDensity, 0.0f);
	for (const FogVolume& volume : volumes)
		total += volumeDensity(volume, world);
	return total;
}

glm::vec3 FogVolumeScene::scatteringAt(const glm::vec3& world) const noexcept
{
	const float ambient = std::max(ambientDensity, 0.0f);
	float total = ambient;
	glm::vec3 weighted = ambientScattering * ambient;
	for (const FogVolume& volume : volumes) {
		const float density = volumeDensity(volume, world);
		if (density <= 0.0f)
			continue;
		total += density;
		weighted += volume.scattering * density;
	}
	if (total <= 0.0f)
		return glm::vec3(0.0f);
	return weighted / total;
}

FroxelVolume bakeFogVolume(const FogVolumeScene& scene, const glm::vec3& minimum,
		const glm::vec3& maximum, glm::uvec3 counts)
{
	FroxelVolume volume;
	if (counts.x == 0 || counts.y == 0 || counts.z == 0)
		return volume;
	volume.width = counts.x;
	volume.height = counts.y;
	volume.depth = counts.z;
	const std::size_t cells = std::size_t(counts.x) * counts.y * counts.z;
	volume.transmittance.assign(cells, 1.0f);
	volume.inscatter.assign(cells, glm::vec3(0.0f));
	const glm::vec3 extent = maximum - minimum;
	const float cellThickness = std::max(extent.y / float(counts.y), 1e-4f);
	for (std::uint32_t z = 0; z < counts.z; ++z) {
		for (std::uint32_t y = 0; y < counts.y; ++y) {
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				const glm::vec3 cell(extent.x / float(counts.x), extent.y / float(counts.y),
					extent.z / float(counts.z));
				const glm::vec3 centre = minimum
					+ glm::vec3(float(x) + 0.5f, float(y) + 0.5f, float(z) + 0.5f) * cell;
				const std::size_t flat = (std::size_t(z) * counts.y + y) * counts.x + x;
				const float density = scene.densityAt(centre);
				const float transmittance = std::exp(-density * cellThickness);
				volume.transmittance[flat] = transmittance;
				volume.inscatter[flat] = scene.scatteringAt(centre) * (1.0f - transmittance);
			}
		}
	}
	return volume;
}

glm::vec3 sampleSkyShell(const Lotte::Material::CubemapImage& sky,
		const Lotte::Material::CubemapImage& clouds, const SkyShell& shell,
		const glm::vec3& direction, float time) noexcept
{
	if (!sky.valid() || glm::dot(direction, direction) < 1e-12f)
		return glm::vec3(0.0f);
	const glm::vec3 dir = glm::normalize(direction);
	const glm::vec3 skyColour = Lotte::Material::sampleCubemap(sky, dir);
	const bool validShell = shell.outer > 0.0f && shell.inner >= 0.0f
		&& shell.outer > shell.inner;
	const bool cloudsApply = validShell && clouds.valid() && shell.cloudOpacity > 0.0f
		&& shell.cloudHeight > shell.inner && shell.cloudHeight < shell.outer;
	if (!cloudsApply)
		return skyColour;
	const float yaw = time * shell.cloudScroll.x;
	const float cosine = std::cos(yaw);
	const float sine = std::sin(yaw);
	glm::vec3 rotated(cosine * dir.x + sine * dir.z, dir.y,
		-sine * dir.x + cosine * dir.z);
	rotated.y += shell.cloudHeight / shell.outer;
	const float lengthSquared = glm::dot(rotated, rotated);
	const glm::vec3 cloudDirection = lengthSquared > 1e-12f ? rotated / std::sqrt(lengthSquared)
		: dir;
	const glm::vec3 cloudColour = Lotte::Material::sampleCubemap(clouds, cloudDirection);
	return glm::mix(skyColour, cloudColour, std::clamp(shell.cloudOpacity, 0.0f, 1.0f));
}

} // namespace Gfx
} // namespace Lotte
