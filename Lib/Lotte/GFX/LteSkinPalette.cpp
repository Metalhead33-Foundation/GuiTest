#include <Lotte/GFX/LteSkinPalette.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstring>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Hamilton product of two `xyzw` quaternions (the formula `skin_common.hlsl` carries).
glm::fvec4 quatMultiply(const glm::fvec4& left, const glm::fvec4& right) noexcept
{
	return glm::fvec4(
		left.w * right.x + left.x * right.w + left.y * right.z - left.z * right.y,
		left.w * right.y - left.x * right.z + left.y * right.w + left.z * right.x,
		left.w * right.z + left.x * right.y - left.y * right.x + left.z * right.w,
		left.w * right.w - left.x * right.x - left.y * right.y - left.z * right.z);
}

} // namespace

DualQuaternion DualQuaternion::fromMatrix(const glm::mat4& matrix)
{
	DualQuaternion result;
	const glm::mat3 basis(matrix);
	const float scaleX = glm::length(basis[0]);
	const float scaleY = glm::length(basis[1]);
	const float scaleZ = glm::length(basis[2]);
	if (scaleX < 1e-8f || scaleY < 1e-8f || scaleZ < 1e-8f)
		return result; // degenerate: identity
	// The rotation is read from the normalised basis, so scale or shear - which a dual quaternion
	// cannot carry - is dropped here rather than silently folded into the rotation.
	const glm::mat3 rotation(basis[0] / scaleX, basis[1] / scaleY, basis[2] / scaleZ);
	glm::quat quaternion = glm::quat_cast(rotation);
	if (quaternion.w < 0.0f)
		quaternion = -quaternion; // canonical sign, so two encodings of one rotation agree
	quaternion = glm::normalize(quaternion);
	result.real = glm::fvec4(quaternion.x, quaternion.y, quaternion.z, quaternion.w);
	const glm::fvec3 translation(matrix[3]);
	const glm::fvec4 pure(translation.x, translation.y, translation.z, 0.0f);
	result.dual = 0.5f * quatMultiply(pure, result.real);
	return result;
}

glm::mat4 DualQuaternion::toMatrix() const
{
	// The same steps `skin_common.hlsl` takes after blending: normalise the real part, remove the
	// component of the dual part along it, then read the translation from 2 * (dual * conj(real)).
	const float length = glm::length(real);
	if (length < 1e-8f)
		return glm::mat4(1.0f);
	const glm::fvec4 r = real / length;
	const glm::fvec4 u = dual / length;
	const glm::fvec4 d = u - r * glm::dot(r, u);
	const glm::fvec4 conjugate(-r.x, -r.y, -r.z, r.w);
	const glm::fvec4 translation = 2.0f * quatMultiply(d, conjugate);
	const glm::quat rotation(r.w, r.x, r.y, r.z);
	glm::mat4 result(glm::mat3_cast(rotation));
	result[3] = glm::fvec4(translation.x, translation.y, translation.z, 1.0f);
	return result;
}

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

std::vector<DualQuaternion> SkinPalette::dualQuaternions() const
{
	std::vector<DualQuaternion> result;
	result.reserve(matrices_.size());
	for (const glm::mat4& matrix : matrices_)
		result.push_back(DualQuaternion::fromMatrix(matrix));
	return result;
}

std::vector<std::byte> SkinPalette::payload(SkinPaletteForm form) const
{
	if (form == SkinPaletteForm::Matrix) {
		const std::span<const std::byte> view = bytes();
		return std::vector<std::byte>(view.begin(), view.end());
	}
	const std::vector<DualQuaternion> quaternions = dualQuaternions();
	std::vector<std::byte> bytes(matrices_.size() * payloadBytes(form));
	auto* cursor = bytes.data();
	for (const DualQuaternion& entry : quaternions) {
		std::memcpy(cursor, &entry.real, sizeof(glm::fvec4));
		std::memcpy(cursor + sizeof(glm::fvec4), &entry.dual, sizeof(glm::fvec4));
		cursor += 2 * sizeof(glm::fvec4);
	}
	return bytes;
}

std::vector<float> SkinPalette::texels(SkinPaletteForm form) const
{
	// Texture order is row-major over (joint, texel): texel (x, j) is column x of matrix j, or the
	// real part at x = 0 and the dual part at x = 1 for a dual quaternion.
	if (form == SkinPaletteForm::DualQuaternion) {
		const std::vector<DualQuaternion> quaternions = dualQuaternions();
		std::vector<float> image(matrices_.size() * 8u);
		std::size_t cursor = 0;
		for (const DualQuaternion& entry : quaternions) {
			for (glm::length_t component = 0; component < 4; ++component)
				image[cursor++] = entry.real[component];
			for (glm::length_t component = 0; component < 4; ++component)
				image[cursor++] = entry.dual[component];
		}
		return image;
	}
	std::vector<float> image(matrices_.size() * 16u);
	std::size_t cursor = 0;
	for (const glm::mat4& matrix : matrices_) {
		for (glm::length_t column = 0; column < 4; ++column) {
			for (glm::length_t row = 0; row < 4; ++row)
				image[cursor++] = matrix[column][row];
		}
	}
	return image;
}

UploadedSkinPalette::UploadedSkinPalette(std::uint32_t jointCount, SkinPaletteForm form)
	: cpu(jointCount)
	, form_(form)
{
}

const void* UploadedSkinPalette::payloadData()
{
	if (form_ == SkinPaletteForm::Matrix)
		return cpu.bytes().data();
	encoded_ = cpu.payload(form_);
	return encoded_.data();
}

void UploadedSkinPalette::recordCreate(CommandBuffer& commands)
{
	if (cpu.jointCount() == 0)
		return;
	buffer.emplace(KldOopDetail::createBuffer(commands, sizeBytes(), Kld::BUFFER_USAGE_STORAGE,
											  payloadData()));
}

void UploadedSkinPalette::recordUpdate(CommandBuffer& commands)
{
	(void)commands; // the buffer proxy records into the dispatcher it already owns
	if (!buffer || cpu.jointCount() == 0)
		return;
	buffer->update(0, sizeBytes(), payloadData());
}

UploadedSkinPaletteTexture::UploadedSkinPaletteTexture(std::uint32_t jointCount,
													   SkinPaletteForm form)
	: cpu(jointCount)
	, form_(form)
{
}

void UploadedSkinPaletteTexture::recordCreate(CommandBuffer& commands)
{
	if (cpu.jointCount() == 0)
		return;
	texels_ = cpu.texels(form_);
	texture.emplace(KldOopDetail::createTexture2D(commands, Kld::TextureFormat::RGBA32F, 1u,
												  false, width(), height(), texels_.data()));
}

void UploadedSkinPaletteTexture::recordUpdate(CommandBuffer& commands)
{
	(void)commands; // the texture proxy records into the dispatcher it already owns
	if (!texture || cpu.jointCount() == 0)
		return;
	texels_ = cpu.texels(form_);
	texture->update2D(Kld::TextureFormat::RGBA32F, 0u, 0u, 0u, width(), height(),
					  texels_.data());
}

} // namespace Gfx
} // namespace Lotte
