#include <Lotte/GFX/LteProbeUpdate.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

std::uint32_t updateProbeGrid(Lotte::Material::IrradianceProbeGrid& grid,
		const ProbeUpdateSettings& settings) noexcept
{
	if (!grid.isValid())
		return 0u;
	const glm::vec3 minimum = grid.minimum();
	const glm::vec3 extent = grid.maximum() - minimum;
	const glm::uvec3 counts = grid.counts();
	const float range = std::max(settings.lightRange, 1e-4f);
	std::uint32_t written = 0;
	for (std::uint32_t z = 0; z < counts.z; ++z) {
		for (std::uint32_t y = 0; y < counts.y; ++y) {
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				const glm::vec3 coordinate(
					counts.x > 1u ? float(x) / float(counts.x - 1u) : 0.0f,
					counts.y > 1u ? float(y) / float(counts.y - 1u) : 0.0f,
					counts.z > 1u ? float(z) / float(counts.z - 1u) : 0.0f);
				const glm::vec3 position = minimum + extent * coordinate;
				const float falloff = glm::clamp(
					1.0f - glm::length(position - settings.lightPosition) / range, 0.0f, 1.0f);
				const glm::vec3 irradiance = settings.ambient
					+ settings.lightColour * (falloff * falloff);
				if (grid.setProbe(glm::uvec3(x, y, z), irradiance))
					++written;
			}
		}
	}
	return written;
}

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 2> storage { {
		Kld::StorageBufferBindingLayout { 0, 16, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 96, Kld::StorageAccess::ReadOnly,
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
		const Lotte::Material::IrradianceProbeGrid& grid)
{
	if (!grid.isValid())
		throw std::invalid_argument("ProbeUpdatePass: the probe grid is invalid");
	ProbeUpdatePass pass;
	pass.factory_ = &factory;
	pass.probeCount_ = static_cast<std::uint32_t>(grid.probeCount());
	pass.settingsData_.boundsMin = glm::fvec4(grid.minimum(), 0.0f);
	pass.settingsData_.boundsMax = glm::fvec4(grid.maximum(), 0.0f);
	pass.settingsData_.counts = glm::uvec4(grid.counts(), pass.probeCount_);
	const std::uint32_t probeBytes = pass.probeCount_
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& compute = embeddedShader("probe_update.comp");
	layout->shader = compute.descriptor();
	layout->storage[0].size = probeBytes;
	layout->storage[1].size = static_cast<std::uint32_t>(sizeof(Settings));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteProbeUpdate", &layout->shader,
		&layout->binding);
	pass.probes_ = factory.createBuffer(probeBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(layout->storage[1].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_.update(0, layout->storage[1].size, &pass.settingsData_);
	return pass;
}

void ProbeUpdatePass::record(CommandBuffer& commands, const ProbeUpdateSettings& settings)
{
	if (!isValid())
		return;
	settingsData_.ambient = glm::fvec4(settings.ambient, 0.0f);
	settingsData_.lightPositionRange = glm::fvec4(settings.lightPosition,
		std::max(settings.lightRange, 1e-4f));
	settingsData_.lightColour = glm::fvec4(settings.lightColour, 0.0f);
	const std::uint32_t probeBytes = probeCount_
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	settings_.update(0, static_cast<std::uint32_t>(sizeof(Settings)), &settingsData_);
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, probes_.id(), 0, probeBytes,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, settings_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Settings)), Kld::StorageAccess::ReadOnly } } });
	const std::uint32_t groups = (probeCount_ + 63u) / 64u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groups, 1u), 1u, 1u } } });
}

} // namespace Gfx
} // namespace Lotte
