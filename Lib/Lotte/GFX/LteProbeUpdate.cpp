#include <Lotte/GFX/LteProbeUpdate.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief GPU light record, matching the shader's `ProbeLight` struct (64 bytes).
struct ProbeLightBlock {
	glm::fvec4 positionRange { 0.0f };  ///< xyz position, w range.
	glm::fvec4 colourIntensity { 0.0f }; ///< rgb colour, w intensity.
	glm::fvec4 directionKind { 0.0f };  ///< xyz direction, w 1 spot / 0 point.
	glm::fvec4 cone { 0.0f };           ///< x inner angle, y outer angle, z reserved, w legacy flag.
};
static_assert(sizeof(ProbeLightBlock) == 64,
		"the probe light block must stay four float4s");

ProbeLightBlock packProbeLight(const Lotte::Material::PunctualLight& light) noexcept
{
	ProbeLightBlock block;
	block.positionRange = glm::fvec4(light.position, light.range);
	block.colourIntensity = glm::fvec4(light.colour, Lotte::Material::lightIntensity(light));
	const float length = glm::length(light.direction);
	const glm::vec3 direction = length > 1e-6f ? light.direction / length
		: glm::vec3(0.0f, -1.0f, 0.0f);
	block.directionKind = glm::fvec4(direction,
		light.kind == Lotte::Material::LightKind::Spot ? 1.0f : 0.0f);
	block.cone = glm::fvec4(light.innerConeRadians, light.outerConeRadians, 0.0f, 0.0f);
	return block;
}

ProbeLightBlock legacyProbeLight(const ProbeUpdateSettings& settings) noexcept
{
	ProbeLightBlock block;
	block.positionRange = glm::fvec4(settings.lightPosition,
		std::max(settings.lightRange, 1e-4f));
	block.colourIntensity = glm::fvec4(settings.lightColour, 1.0f);
	block.directionKind = glm::fvec4(0.0f, -1.0f, 0.0f, 0.0f);
	block.cone = glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f);
	return block;
}

Lotte::Material::ShIrradiance directIrradiance(const ProbeUpdateSettings& settings,
		const glm::vec3& position) noexcept
{
	// The ambient term is directionless (the L0 band); each light is a delta light along the
	// direction it arrives from, projected with `ShIrradiance::addDirectionalLight`.
	Lotte::Material::ShIrradiance irradiance =
		Lotte::Material::ShIrradiance::constant(settings.ambient);
	if (settings.lights.empty()) {
		const float range = std::max(settings.lightRange, 1e-4f);
		const glm::vec3 offset = settings.lightPosition - position;
		const float distance = glm::length(offset);
		const float falloff = glm::clamp(1.0f - distance / range, 0.0f, 1.0f);
		irradiance.addDirectionalLight(offset, settings.lightColour * (falloff * falloff));
		return irradiance;
	}
	for (const Lotte::Material::PunctualLight& light : settings.lights) {
		irradiance.addDirectionalLight(light.position - position,
			Lotte::Material::incidentLight(light, position).radiance);
	}
	return irradiance;
}

Lotte::Material::ShIrradiance neighborAverage(
		const std::vector<Lotte::Material::ShIrradiance>& values, glm::uvec3 counts,
		std::uint32_t x, std::uint32_t y, std::uint32_t z) noexcept
{
	const auto at = [&values, counts](std::uint32_t nx, std::uint32_t ny,
						  std::uint32_t nz) -> const Lotte::Material::ShIrradiance& {
		return values[(std::size_t(nz) * counts.y + ny) * counts.x + nx];
	};
	Lotte::Material::ShIrradiance sum;
	std::uint32_t neighbours = 0u;
	const auto add = [&](int nx, int ny, int nz) {
		if (nx < 0 || ny < 0 || nz < 0
			|| std::uint32_t(nx) >= counts.x || std::uint32_t(ny) >= counts.y
			|| std::uint32_t(nz) >= counts.z)
			return;
		sum += at(std::uint32_t(nx), std::uint32_t(ny), std::uint32_t(nz));
		++neighbours;
	};
	add(int(x) - 1, int(y), int(z));
	add(int(x) + 1, int(y), int(z));
	add(int(x), int(y) - 1, int(z));
	add(int(x), int(y) + 1, int(z));
	add(int(x), int(y), int(z) - 1);
	add(int(x), int(y), int(z) + 1);
	return neighbours > 0u ? sum * (1.0f / float(neighbours))
		: Lotte::Material::ShIrradiance { };
}

} // namespace

std::uint32_t updateProbeGrid(Lotte::Material::IrradianceProbeGrid& grid,
		const ProbeUpdateSettings& settings) noexcept
{
	if (!grid.isValid())
		return 0u;
	const glm::vec3 minimum = grid.minimum();
	const glm::vec3 extent = grid.maximum() - minimum;
	const glm::uvec3 counts = grid.counts();
	const std::size_t count = grid.probeCount();
	std::vector<Lotte::Material::ShIrradiance> direct(count);
	for (std::uint32_t z = 0; z < counts.z; ++z) {
		for (std::uint32_t y = 0; y < counts.y; ++y) {
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				const glm::vec3 coordinate(
					counts.x > 1u ? float(x) / float(counts.x - 1u) : 0.0f,
					counts.y > 1u ? float(y) / float(counts.y - 1u) : 0.0f,
					counts.z > 1u ? float(z) / float(counts.z - 1u) : 0.0f);
				const glm::vec3 position = minimum + extent * coordinate;
				direct[(std::size_t(z) * counts.y + y) * counts.x + x] =
					directIrradiance(settings, position);
			}
		}
	}
	std::vector<Lotte::Material::ShIrradiance> current = direct;
	const std::uint32_t bounces = std::min(settings.bounces, ProbeUpdateMaxBounces);
	if (bounces > 0u) {
		std::vector<Lotte::Material::ShIrradiance> next(count);
		for (std::uint32_t bounce = 0; bounce < bounces; ++bounce) {
			for (std::uint32_t z = 0; z < counts.z; ++z) {
				for (std::uint32_t y = 0; y < counts.y; ++y) {
					for (std::uint32_t x = 0; x < counts.x; ++x) {
						const std::size_t flat =
							(std::size_t(z) * counts.y + y) * counts.x + x;
						next[flat] = direct[flat]
							+ neighborAverage(current, counts, x, y, z) * settings.bounceAlbedo;
					}
				}
			}
			current.swap(next);
		}
	}
	std::uint32_t written = 0;
	for (std::uint32_t z = 0; z < counts.z; ++z) {
		for (std::uint32_t y = 0; y < counts.y; ++y) {
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				const std::size_t flat = (std::size_t(z) * counts.y + y) * counts.x + x;
				if (grid.setProbeSh(glm::uvec3(x, y, z), current[flat]))
					++written;
			}
		}
	}
	return written;
}

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 4> storage { {
		Kld::StorageBufferBindingLayout { 0, 16, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 96, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 16, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 3,
			ProbeUpdateMaxLights * 64u, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

ProbeUpdatePass::ProbeUpdatePass() = default;
ProbeUpdatePass::~ProbeUpdatePass() = default;
ProbeUpdatePass::ProbeUpdatePass(ProbeUpdatePass&&) noexcept = default;
ProbeUpdatePass& ProbeUpdatePass::operator=(ProbeUpdatePass&&) noexcept = default;

ProbeUpdatePass ProbeUpdatePass::create(ResourceFactory& factory,
		const Lotte::Material::IrradianceProbeGrid& grid, const ProbeBudget& budget)
{
	if (!grid.isValid())
		throw std::invalid_argument("ProbeUpdatePass: the probe grid is invalid");
	if (budget.maxProbes == 0u)
		throw std::invalid_argument("ProbeUpdatePass: maxProbes must be at least one");
	if (grid.probeCount() > budget.maxProbes)
		throw std::invalid_argument("ProbeUpdatePass: the probe grid exceeds the GPU budget");
	if (budget.maxBounces > ProbeUpdateMaxBounces)
		throw std::invalid_argument("ProbeUpdatePass: maxBounces exceeds the update ceiling");
	ProbeUpdatePass pass;
	pass.factory_ = &factory;
	pass.budget_ = budget;
	pass.probeCount_ = static_cast<std::uint32_t>(grid.probeCount());
	pass.settingsData_.boundsMin = glm::fvec4(grid.minimum(), 0.0f);
	pass.settingsData_.boundsMax = glm::fvec4(grid.maximum(), 0.0f);
	pass.settingsData_.counts = glm::uvec4(grid.counts(), pass.probeCount_);
	// One probe is its L2 spherical-harmonic irradiance: `ShProbeFloat4s` `float4`s, one per
	// coefficient (`Material/LteSphericalHarmonics.hpp`).
	const std::uint32_t probeBytes = pass.probeCount_
		* Lotte::Material::ShProbeFloat4s * static_cast<std::uint32_t>(sizeof(glm::fvec4));
	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& compute = embeddedShader("probe_update.comp");
	layout->shader = compute.descriptor();
	layout->storage[0].size = probeBytes;
	layout->storage[1].size = static_cast<std::uint32_t>(sizeof(Settings));
	layout->storage[2].size = probeBytes;
	layout->storage[3].size = ProbeUpdateMaxLights
		* static_cast<std::uint32_t>(sizeof(ProbeLightBlock));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteProbeUpdate", &layout->shader,
		&layout->binding);
	pass.probesA_ = factory.createBuffer(probeBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.probesB_ = factory.createBuffer(probeBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(layout->storage[1].size, Kld::BUFFER_USAGE_STORAGE);
	pass.lights_ = factory.createBuffer(layout->storage[3].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_.update(0, layout->storage[1].size, &pass.settingsData_);
	pass.finalBuffer_ = pass.probesA_.id();
	return pass;
}

void ProbeUpdatePass::record(CommandBuffer& commands, const ProbeUpdateSettings& settings)
{
	if (!isValid())
		return;
	std::vector<ProbeLightBlock> lightBlocks;
	if (settings.lights.empty()) {
		lightBlocks.push_back(legacyProbeLight(settings));
	} else {
		const std::size_t count = std::min(settings.lights.size(),
			static_cast<std::size_t>(ProbeUpdateMaxLights));
		lightBlocks.reserve(count);
		for (std::size_t index = 0; index < count; ++index)
			lightBlocks.push_back(packProbeLight(settings.lights[index]));
	}
	const std::uint32_t lightCount = static_cast<std::uint32_t>(lightBlocks.size());
	if (lightCount > 0u) {
		lights_.update(0, lightCount * static_cast<std::uint32_t>(sizeof(ProbeLightBlock)),
			lightBlocks.data());
	}
	settingsData_.ambient = glm::fvec4(settings.ambient, 0.0f);
	settingsData_.bounceAlbedo = glm::fvec4(settings.bounceAlbedo, 0.0f);
	const std::uint32_t bounces = std::min(settings.bounces,
		std::min(budget_.maxBounces, ProbeUpdateMaxBounces));
	const std::uint32_t probeBytes = probeCount_
		* Lotte::Material::ShProbeFloat4s * static_cast<std::uint32_t>(sizeof(glm::fvec4));
	const std::uint32_t groups = std::max((probeCount_ + 63u) / 64u, 1u);
	const auto emit = [&](std::uint32_t outputIndex, std::uint32_t previousIndex,
						   std::uint32_t iteration) {
		Settings block = settingsData_;
		block.lightInfo = glm::uvec4(lightCount, iteration, bounces, 0u);
		settings_.update(0, static_cast<std::uint32_t>(sizeof(Settings)), &block);
		const Kld::HandleId output = outputIndex == 0u ? probesA_.id() : probesB_.id();
		const Kld::HandleId previous = previousIndex == 0u ? probesA_.id() : probesB_.id();
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { pipeline_.id() } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 0, output, 0, probeBytes,
				Kld::StorageAccess::ReadWrite } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 1, settings_.id(), 0,
				static_cast<std::uint32_t>(sizeof(Settings)),
				Kld::StorageAccess::ReadOnly } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 2, previous, 0, probeBytes,
				Kld::StorageAccess::ReadOnly } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 3, lights_.id(), 0,
				ProbeUpdateMaxLights * static_cast<std::uint32_t>(sizeof(ProbeLightBlock)),
				Kld::StorageAccess::ReadOnly } } });
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groups, 1u, 1u } } });
	};
	std::uint32_t outputIndex = 0u;
	std::uint32_t previousIndex = 1u;
	emit(outputIndex, previousIndex, 0u);
	for (std::uint32_t iteration = 1u; iteration <= bounces; ++iteration) {
		std::swap(outputIndex, previousIndex);
		emit(outputIndex, previousIndex, iteration);
	}
	finalBuffer_ = outputIndex == 0u ? probesA_.id() : probesB_.id();
	lastBounces_ = bounces;
}

} // namespace Gfx
} // namespace Lotte
