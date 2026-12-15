#include <Lotte/GFX/LteOcean.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

constexpr float kOceanTwoPi = 6.283185307179586f;

float hash01(std::uint32_t x, std::uint32_t y) noexcept
{
	const float value = std::sin(float(x) * 12.9898f + float(y) * 78.233f) * 43758.5453f;
	return value - std::floor(value);
}

} // namespace

glm::fvec2 OceanSpectrum::at(std::uint32_t u, std::uint32_t v) const noexcept
{
	if (size == 0 || u >= size || v >= size || coefficients.size() < std::size_t(size) * size)
		return glm::fvec2(0.0f);
	return coefficients[std::size_t(v) * size + u];
}

OceanSpectrum buildOceanSpectrum(const OceanSettings& settings)
{
	OceanSpectrum result;
	if (settings.size == 0)
		return result;
	result.size = settings.size;
	result.coefficients.assign(std::size_t(settings.size) * settings.size, glm::fvec2(0.0f));
	const int half = static_cast<int>(settings.size) / 2;
	const float patch = std::max(settings.patchSize, 1e-4f);
	const glm::fvec2 wind = glm::length(settings.windDirection) > 1e-6f
		? glm::normalize(settings.windDirection) : glm::fvec2(1.0f, 0.0f);
	const float gravity = std::max(settings.gravity, 1e-4f);
	for (std::uint32_t v = 0; v < settings.size; ++v) {
		for (std::uint32_t u = 0; u < settings.size; ++u) {
			const float kx = float(static_cast<int>(u) - half) * kOceanTwoPi / patch;
			const float ky = float(static_cast<int>(v) - half) * kOceanTwoPi / patch;
			const float kLength = std::sqrt(kx * kx + ky * ky);
			if (kLength <= 1e-6f) {
				result.coefficients[std::size_t(v) * settings.size + u] = glm::fvec2(0.0f);
				continue;
			}
			const float windAlign = (kx * wind.x + ky * wind.y) / kLength;
			const float directional = std::max(0.0f, windAlign * windAlign);
			const float amplitude = settings.amplitude
				* std::exp(-0.5f * kLength * kLength * 0.02f)
				* std::pow(std::max(directional, 1e-4f), 0.5f) / float(settings.size);
			const float phase = hash01(u, v) * kOceanTwoPi;
			const float omega = std::sqrt(gravity * kLength) * (1.0f + 0.1f * settings.windSpeed);
			const float angle = omega * settings.time + phase;
			result.coefficients[std::size_t(v) * settings.size + u] =
				glm::fvec2(std::cos(angle) * amplitude, std::sin(angle) * amplitude);
		}
	}
	return result;
}

std::vector<float> inverseDftHeights(const OceanSpectrum& spectrum)
{
	if (spectrum.size == 0 || spectrum.coefficients.size() < std::size_t(spectrum.size) * spectrum.size)
		return {};
	const std::uint32_t n = spectrum.size;
	std::vector<float> heights(std::size_t(n) * n, 0.0f);
	for (std::uint32_t y = 0; y < n; ++y) {
		for (std::uint32_t x = 0; x < n; ++x) {
			float height = 0.0f;
			for (std::uint32_t v = 0; v < n; ++v) {
				for (std::uint32_t u = 0; u < n; ++u) {
					const float angle = kOceanTwoPi
						* (float(u) * float(x) + float(v) * float(y)) / float(n);
					const glm::fvec2 coefficient = spectrum.at(u, v);
					height += coefficient.x * std::cos(angle) - coefficient.y * std::sin(angle);
				}
			}
			heights[std::size_t(y) * n + x] = height;
		}
	}
	return heights;
}

glm::fvec2 forwardDft(const std::vector<float>& heights, std::uint32_t size,
		std::uint32_t u, std::uint32_t v)
{
	if (size == 0 || heights.size() < std::size_t(size) * size || u >= size || v >= size)
		return glm::fvec2(0.0f);
	float real = 0.0f;
	float imaginary = 0.0f;
	for (std::uint32_t y = 0; y < size; ++y) {
		for (std::uint32_t x = 0; x < size; ++x) {
			const float angle = kOceanTwoPi
				* (float(u) * float(x) + float(v) * float(y)) / float(size);
			const float height = heights[std::size_t(y) * size + x];
			real += height * std::cos(angle);
			imaginary -= height * std::sin(angle);
		}
	}
	const float inverse = 1.0f / float(size * size);
	return glm::fvec2(real * inverse, imaginary * inverse);
}

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
		Kld::StorageBufferBindingLayout { 0, 8, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 16, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 4, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

OceanComputePass::OceanComputePass() = default;
OceanComputePass::~OceanComputePass() = default;
OceanComputePass::OceanComputePass(OceanComputePass&&) noexcept = default;
OceanComputePass& OceanComputePass::operator=(OceanComputePass&&) noexcept = default;

OceanComputePass OceanComputePass::create(ResourceFactory& factory, std::uint32_t size)
{
	if (size == 0)
		throw std::invalid_argument("OceanComputePass: size must be non-zero");
	OceanComputePass pass;
	pass.factory_ = &factory;
	pass.size_ = size;
	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& compute = embeddedShader("ocean.comp");
	layout->shader = compute.descriptor();
	layout->storage[0].size = size * size * static_cast<std::uint32_t>(sizeof(glm::fvec2));
	layout->storage[1].size = 16u;
	layout->storage[2].size = size * size * static_cast<std::uint32_t>(sizeof(float));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteOcean", &layout->shader,
		&layout->binding);
	pass.spectrum_ = factory.createBuffer(layout->storage[0].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(layout->storage[1].size, Kld::BUFFER_USAGE_STORAGE);
	pass.heights_ = factory.createBuffer(layout->storage[2].size, Kld::BUFFER_USAGE_STORAGE);
	pass.spectrumData_.assign(std::size_t(size) * size, glm::fvec2(0.0f));
	pass.heightData_.assign(std::size_t(size) * size, 0.0f);
	return pass;
}

void OceanComputePass::record(CommandBuffer& commands, const OceanSpectrum& spectrum)
{
	if (!isValid())
		return;
	if (spectrum.size != size_)
		throw std::invalid_argument("OceanComputePass: spectrum size does not match the pass");
	spectrumData_ = spectrum.coefficients;
	const std::uint32_t spectrumBytes = size_ * size_
		* static_cast<std::uint32_t>(sizeof(glm::fvec2));
	const std::uint32_t heightBytes = size_ * size_
		* static_cast<std::uint32_t>(sizeof(float));
	const std::array<std::uint32_t, 4> parameters { size_, 0u, 0u, 0u };
	spectrum_.update(0, spectrumBytes, spectrumData_.data());
	settings_.update(0, 16u, parameters.data());
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, spectrum_.id(), 0, spectrumBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, settings_.id(), 0, 16u,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2, heights_.id(), 0, heightBytes,
			Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groups = (size_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groups, groups, 1u } } });
}

} // namespace Gfx
} // namespace Lotte

