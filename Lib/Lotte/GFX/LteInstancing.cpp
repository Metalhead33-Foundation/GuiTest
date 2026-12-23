#include <Lotte/GFX/LteInstancing.hpp>

namespace Lotte {
namespace Gfx {

InstanceBuffer::~InstanceBuffer() = default;
InstanceBuffer::InstanceBuffer(InstanceBuffer&&) noexcept = default;
InstanceBuffer& InstanceBuffer::operator=(InstanceBuffer&&) noexcept = default;

InstanceBuffer InstanceBuffer::create(ResourceFactory& factory,
				      std::span<const InstanceRecord> instances)
{
	InstanceBuffer result;
	result.count_ = static_cast<std::uint32_t>(instances.size());
	result.texels_ = std::make_shared<std::vector<glm::fvec4>>(instanceTexels(instances));
	const std::uint32_t bytes = static_cast<std::uint32_t>(
		result.texels_->size() * sizeof(glm::fvec4));
	if (bytes == 0) return result;
	result.buffer_ = factory.createBuffer(bytes, Kld::BUFFER_USAGE_STORAGE,
					      result.texels_->data(), result.texels_);
	return result;
}

void InstanceBuffer::recordBind(CommandBuffer& commands, std::uint32_t slot) const
{
	if (!isValid()) return;
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { slot, buffer_.id(), 0, byteSize(),
					   Kld::StorageAccess::ReadOnly } } });
}

std::uint32_t InstanceBuffer::byteSize() const noexcept
{
	return static_cast<std::uint32_t>(count_ * InstanceTexels * sizeof(glm::fvec4));
}

} // namespace Gfx
} // namespace Lotte
