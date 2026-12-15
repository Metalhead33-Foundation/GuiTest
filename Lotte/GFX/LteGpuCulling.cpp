#include <Lotte/GFX/LteGpuCulling.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

GpuCullResult cullInstances(const Elv::Util::Frustum& frustum,
		std::span<const CullInstance> instances)
{
	GpuCullResult result;
	result.visible.reserve(instances.size());
	result.commands.reserve(instances.size());
	std::vector<std::uint32_t> indices(instances.size(), 0u);
	const std::size_t count = Elv::Util::cullByFrustum(frustum, instances, indices);
	result.visible.assign(indices.begin(), indices.begin() + std::ptrdiff_t(count));
	for (std::size_t i = 0; i < count; ++i) {
		const CullInstance& instance = instances[indices[i]];
		CullIndirectCommand command;
		command.indexCount = instance.draw.x;
		command.instanceCount = instance.draw.y;
		command.firstIndex = instance.draw.z;
		command.baseVertex = static_cast<std::int32_t>(instance.draw.w);
		command.firstInstance = 0u;
		result.commands.push_back(command);
	}
	return result;
}

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 4> storage { {
		Kld::StorageBufferBindingLayout { 0, 48, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 80, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 4, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 3, 20, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

GpuCullPass::GpuCullPass() = default;
GpuCullPass::~GpuCullPass() = default;
GpuCullPass::GpuCullPass(GpuCullPass&&) noexcept = default;
GpuCullPass& GpuCullPass::operator=(GpuCullPass&&) noexcept = default;

GpuCullPass GpuCullPass::create(ResourceFactory& factory, std::uint32_t maxInstances)
{
	if (maxInstances == 0)
		throw std::invalid_argument("GpuCullPass: maxInstances must be non-zero");
	GpuCullPass pass;
	pass.factory_ = &factory;
	pass.maxInstances_ = maxInstances;
	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& compute = embeddedShader("gpu_cull.comp");
	layout->shader = compute.descriptor();
	layout->storage[0].size = maxInstances * static_cast<std::uint32_t>(sizeof(CullInstance));
	layout->storage[1].size = static_cast<std::uint32_t>(sizeof(Settings));
	layout->storage[2].size = maxInstances * static_cast<std::uint32_t>(sizeof(std::uint32_t));
	layout->storage[3].size = maxInstances * static_cast<std::uint32_t>(sizeof(CullIndirectCommand));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteGpuCull", &layout->shader,
		&layout->binding);
	pass.instances_ = factory.createBuffer(layout->storage[0].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(layout->storage[1].size, Kld::BUFFER_USAGE_STORAGE);
	pass.visible_ = factory.createBuffer(layout->storage[2].size, Kld::BUFFER_USAGE_STORAGE);
	pass.commands_ = factory.createBuffer(layout->storage[3].size,
		Kld::BUFFER_USAGE_STORAGE | Kld::BUFFER_USAGE_INDIRECT);
	pass.instanceData_.assign(maxInstances, CullInstance {});
	pass.settingsData_.parameters = glm::uvec4(maxInstances, 1u, 0u, 0u);
	return pass;
}

void GpuCullPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		std::span<const CullInstance> instances)
{
	if (!isValid())
		return;
	instanceData_.assign(maxInstances_, CullInstance {});
	const std::size_t count = std::min<std::size_t>(instances.size(), maxInstances_);
	std::copy_n(instances.begin(), count, instanceData_.begin());
	settingsData_.viewProjection = viewProjection;
	settingsData_.parameters.x = maxInstances_;
	const std::uint32_t instanceBytes = maxInstances_
		* static_cast<std::uint32_t>(sizeof(CullInstance));
	const std::uint32_t visibleBytes = maxInstances_
		* static_cast<std::uint32_t>(sizeof(std::uint32_t));
	const std::uint32_t commandBytes = maxInstances_
		* static_cast<std::uint32_t>(sizeof(CullIndirectCommand));
	instances_.update(0, instanceBytes, instanceData_.data());
	settings_.update(0, static_cast<std::uint32_t>(sizeof(Settings)), &settingsData_);
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, instances_.id(), 0, instanceBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, settings_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Settings)), Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2, visible_.id(), 0, visibleBytes,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 3, commands_.id(), 0, commandBytes,
			Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groups = (maxInstances_ + 63u) / 64u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groups, 1u), 1u, 1u } } });
}

void GpuCullPass::recordDraw(CommandBuffer& commands)
{
	if (!isValid())
		return;
	commands.push({ Kld::Opcode::DrawIndexedIndirect,
		{ .opDrawIndexedIndirect = { commands_.id(), 0, maxInstances_,
			static_cast<std::uint32_t>(sizeof(CullIndirectCommand)) } } });
}

} // namespace Gfx
} // namespace Lotte
