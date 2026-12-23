#include <Lotte/GFX/LteSkinPalette.hpp>
#include <cstring>

namespace Lotte {
namespace Gfx {

SkinPalette::SkinPalette(std::uint32_t jointCount)
	: matrices_(jointCount, glm::mat4(1.0f))
{
}

void SkinPalette::resize(std::uint32_t jointCount)
{
	matrices_.resize(jointCount, glm::mat4(1.0f));
}

void SkinPalette::setJoint(std::uint32_t joint, const glm::mat4& skinningMatrix)
{
	if (joint >= matrices_.size())
		return;
	matrices_[joint] = skinningMatrix;
}

void SkinPalette::setJoint(std::uint32_t joint, const glm::mat4& jointWorld,
						   const glm::mat4& inverseBindMatrix)
{
	if (joint >= matrices_.size())
		return;
	matrices_[joint] = jointWorld * inverseBindMatrix;
}

std::span<const std::byte> SkinPalette::bytes() const noexcept
{
	return { reinterpret_cast<const std::byte*>(matrices_.data()),
			 matrices_.size() * sizeof(glm::mat4) };
}

std::vector<float> SkinPalette::texels() const
{
	// Texture order is row-major over (joint, column): texel (c, j) is column c of matrix j.
	std::vector<float> image(matrices_.size() * 16);
	std::size_t cursor = 0;
	for (const glm::mat4& matrix : matrices_) {
		for (glm::length_t column = 0; column < 4; ++column) {
			for (glm::length_t row = 0; row < 4; ++row)
				image[cursor++] = matrix[column][row];
		}
	}
	return image;
}

UploadedSkinPalette::UploadedSkinPalette(std::uint32_t jointCount)
	: cpu(jointCount)
{
}

void UploadedSkinPalette::recordCreate(CommandBuffer& commands)
{
	if (cpu.jointCount() == 0)
		return;
	buffer.emplace(KldOopDetail::createBuffer(commands, sizeBytes(), Kld::BUFFER_USAGE_STORAGE,
											  cpu.bytes().data()));
}

void UploadedSkinPalette::recordUpdate(CommandBuffer& commands)
{
	(void)commands; // the buffer proxy records into the dispatcher it already owns
	if (!buffer || cpu.jointCount() == 0)
		return;
	buffer->update(0, sizeBytes(), cpu.bytes().data());
}

} // namespace Gfx
} // namespace Lotte
