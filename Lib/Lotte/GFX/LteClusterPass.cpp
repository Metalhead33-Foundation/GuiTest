#include <Lotte/GFX/LteClusterPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

struct ClusterPass::Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 5> storageBuffers { {
		{ 0, static_cast<std::uint32_t>(sizeof(ClusterLightBox) * ClusterPass::MaxLights),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute },
		{ 1, static_cast<std::uint32_t>(sizeof(ClusterComputeSettings)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute },
		{ 2, static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterPass::ClusterCount),
			Kld::StorageAccess::ReadWrite, Kld::ShaderStage::Compute },
		{ 3, static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterPass::ClusterCount),
			Kld::StorageAccess::ReadWrite, Kld::ShaderStage::Compute },
		{ 4, static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterPass::ClusterCount
				* ClusterPass::Capacity),
			Kld::StorageAccess::ReadWrite, Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

ClusterPass::ClusterPass() = default;
ClusterPass::~ClusterPass() = default;
ClusterPass::ClusterPass(ClusterPass&&) noexcept = default;
ClusterPass& ClusterPass::operator=(ClusterPass&&) noexcept = default;

ClusterPass ClusterPass::create(ResourceFactory& factory)
{
	ClusterPass pass;
	pass.factory_ = &factory;

	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& shader = embeddedShader("light_cluster.comp");
	layout->shader = shader.descriptor();
	layout->binding.storageBuffers = layout->storageBuffers.data();
	layout->binding.storageBufferCount =
		static_cast<std::uint32_t>(layout->storageBuffers.size());
	factory.retain(layout);

	pass.pipeline_ = factory.createComputePipeline("LotteClusterPass", &layout->shader,
		&layout->binding);
	constexpr std::uint32_t lightBytes =
		static_cast<std::uint32_t>(sizeof(ClusterLightBox) * MaxLights);
	constexpr std::uint32_t clusterBytes =
		static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterCount);
	constexpr std::uint32_t indexBytes =
		static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterCount * Capacity);
	pass.lightData_.assign(MaxLights, ClusterLightBox {});
	pass.countsData_.assign(ClusterCount, 0u);
	pass.droppedData_.assign(ClusterCount, 0u);
	pass.lights_ = factory.createBuffer(lightBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(ClusterComputeSettings)), Kld::BUFFER_USAGE_STORAGE);
	pass.counts_ = factory.createBuffer(clusterBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.dropped_ = factory.createBuffer(clusterBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.indices_ = factory.createBuffer(indexBytes, Kld::BUFFER_USAGE_STORAGE);
	return pass;
}

void ClusterPass::record(CommandBuffer& commands, const ClusterComputeSettings& settings,
						 std::span<const ClusterLightBox> lights)
{
	if (!isValid()) {
		return;
	}
	settingsData_ = settings;
	settingsData_.lightCount = std::min<std::uint32_t>(settingsData_.lightCount, MaxLights);
	lightData_.assign(MaxLights, ClusterLightBox {});
	const std::size_t count = std::min<std::size_t>(lights.size(), lightData_.size());
	std::copy_n(lights.begin(), count, lightData_.begin());
	// Counters are the one piece of state the compute shader cannot reset itself; zero them
	// before the dispatch so the fragment stage never observes last frame's lists.
	std::fill(countsData_.begin(), countsData_.end(), 0u);
	std::fill(droppedData_.begin(), droppedData_.end(), 0u);
	settings_.update(0, static_cast<std::uint32_t>(sizeof(settingsData_)), &settingsData_);
	lights_.update(0, static_cast<std::uint32_t>(sizeof(ClusterLightBox) * MaxLights),
		lightData_.data());
	counts_.update(0, static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterCount),
		countsData_.data());
	dropped_.update(0, static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterCount),
		droppedData_.data());

	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	const auto bind = [&](std::uint32_t slot, const Buffer& buffer, std::uint32_t size,
						  Kld::StorageAccess access) {
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { slot, buffer.id(), 0, size, access } } });
	};
	bind(0, lights_, static_cast<std::uint32_t>(sizeof(ClusterLightBox) * MaxLights),
		Kld::StorageAccess::ReadOnly);
	bind(1, settings_, static_cast<std::uint32_t>(sizeof(ClusterComputeSettings)),
		Kld::StorageAccess::ReadOnly);
	bind(2, counts_, static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterCount),
		Kld::StorageAccess::ReadWrite);
	bind(3, dropped_, static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterCount),
		Kld::StorageAccess::ReadWrite);
	bind(4, indices_, static_cast<std::uint32_t>(sizeof(std::uint32_t) * ClusterCount * Capacity),
		Kld::StorageAccess::ReadWrite);
	const std::uint32_t groups = (settingsData_.lightCount + 63u) / 64u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groups, 1u), 1u, 1u } } });
}

} // namespace Gfx
} // namespace Lotte
