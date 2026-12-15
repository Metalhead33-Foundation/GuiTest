#include <Lotte/Procedural/LteIconGpu.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Procedural {
namespace {

using Elv::Util::clamp01;
using Elv::Util::lerp;
using Elv::Util::smoothStep;

glm::fvec3 mix3(const glm::fvec3& a, const glm::fvec3& b, float t) noexcept
{
	return a + (b - a) * t;
}

glm::fvec2 fieldAt(const std::vector<glm::fvec2>& field, std::uint32_t width,
		std::uint32_t height, int x, int y) noexcept
{
	const int cx = std::clamp(x, 0, int(width) - 1);
	const int cy = std::clamp(y, 0, int(height) - 1);
	return field[std::size_t(cy) * width + std::size_t(cx)];
}

void overPixel(glm::fvec4& destination, const glm::fvec3& colour, float amount) noexcept
{
	if (amount <= 0.0f)
		return;
	const float keep = 1.0f - amount;
	destination.x = colour.x * amount + destination.x * keep;
	destination.y = colour.y * amount + destination.y * keep;
	destination.z = colour.z * amount + destination.z * keep;
	destination.w = amount + destination.w * keep;
}

void addPixel(glm::fvec4& destination, const glm::fvec3& colour, float amount) noexcept
{
	if (amount <= 0.0f)
		return;
	destination.x += colour.x * amount;
	destination.y += colour.y * amount;
	destination.z += colour.z * amount;
	destination.w = clamp01(destination.w + amount * 0.5f);
}

void screenPixel(glm::fvec4& destination, const glm::fvec3& colour, float amount) noexcept
{
	if (amount <= 0.0f)
		return;
	const glm::fvec3 source = glm::clamp(colour * amount, glm::fvec3(0.0f), glm::fvec3(1.0f));
	destination.x = 1.0f - (1.0f - clamp01(destination.x)) * (1.0f - source.x);
	destination.y = 1.0f - (1.0f - clamp01(destination.y)) * (1.0f - source.y);
	destination.z = 1.0f - (1.0f - clamp01(destination.z)) * (1.0f - source.z);
	destination.w = clamp01(destination.w + amount * (1.0f - destination.w));
}

} // namespace

IconGpuRasterParams makeIconRasterParams(const IconLayerSpec& layer,
		const glm::fmat3& uvToPixels, float grow, std::uint32_t outputWidth,
		std::uint32_t outputHeight)
{
	IconGpuRasterParams params;
	const glm::fmat3 pixelsToUv = glm::inverse(uvToPixels);
	const float determinant = uvToPixels[0][0] * uvToPixels[1][1]
		- uvToPixels[1][0] * uvToPixels[0][1];
	const float pixelsPerTexel = std::sqrt(std::fabs(determinant)
		/ (float(layer.field.width) * float(layer.field.height)));
	const float scale = layer.field.metrics.distanceRangeX * pixelsPerTexel;
	params.row0 = glm::fvec4(pixelsToUv[0][0], pixelsToUv[1][0], pixelsToUv[2][0], 0.0f);
	params.row1 = glm::fvec4(pixelsToUv[0][1], pixelsToUv[1][1], pixelsToUv[2][1], 0.0f);
	params.parameters = glm::fvec4(float(layer.field.width), float(layer.field.height), scale,
		grow);
	params.extra = glm::fvec4(layer.field.msdfTrust, float(outputWidth), float(outputHeight),
		layer.field.metrics.distanceRangeX);
	params.flags = glm::uvec4(layer.style.invert ? 1u : 0u,
		layer.field.format == IconSdfFormat::MsdfaRgba8 ? 1u : 0u,
		layer.field.width, layer.field.height);
	params.payloadOffset = glm::uvec4(0u);
	return params;
}

std::vector<glm::fvec4> packIconSdfPayload(const IconSdfView& view)
{
	std::vector<glm::fvec4> payload;
	if (!view.isValid())
		return payload;
	payload.reserve(std::size_t(view.width) * view.height);
	for (std::uint32_t y = 0; y < view.height; ++y) {
		for (std::uint32_t x = 0; x < view.width; ++x) {
			if (view.format == IconSdfFormat::MsdfaRgba8) {
				payload.emplace_back(view.channel(0, x, y), view.channel(1, x, y),
					view.channel(2, x, y), view.channel(3, x, y));
			} else {
				const float value = view.channel(0, x, y);
				payload.emplace_back(value, value, value, value);
			}
		}
	}
	return payload;
}

std::vector<glm::fvec2> rasteriseIconField(const IconSdfView& view,
		const IconGpuRasterParams& params)
{
	const std::uint32_t width = params.extra.y > 0.0f
		? static_cast<std::uint32_t>(params.extra.y) : 0u;
	const std::uint32_t height = params.extra.z > 0.0f
		? static_cast<std::uint32_t>(params.extra.z) : 0u;
	std::vector<glm::fvec2> field(std::size_t(width) * height, glm::fvec2(-1.0e4f));
	if (!view.isValid() || width == 0 || height == 0)
		return field;
	const float texelWidth = float(params.flags.z);
	const float texelHeight = float(params.flags.w);
	const float scale = params.parameters.z;
	const float grow = params.parameters.w;
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			const float px = float(x) + 0.5f;
			const float py = float(y) + 0.5f;
			const float u = params.row0.x * px + params.row0.y * py + params.row0.z;
			const float v = params.row1.x * px + params.row1.y * py + params.row1.z;
			IconSdfSample sample = view.sample(glm::fvec2(u * texelWidth, v * texelHeight));
			if (params.flags.x != 0u) {
				sample.sharp = 1.0f - sample.sharp;
				sample.smooth = 1.0f - sample.smooth;
			}
			field[std::size_t(y) * width + x] = glm::fvec2(
				(sample.sharp - 0.5f) * scale + grow,
				(sample.smooth - 0.5f) * scale + grow);
		}
	}
	return field;
}

IconGpuPaintParams makeIconPaintParams(const IconLayerStyle& style, glm::uvec4 region,
		float maxDepth, const glm::fvec4& lightDirection, float ambient,
		glm::uvec2 canvasSize)
{
	IconGpuPaintParams params;
	const glm::fvec3 light = glm::normalize(glm::length(glm::vec3(lightDirection)) > 1e-6f
		? glm::vec3(lightDirection) : glm::fvec3(0.0f, 0.0f, 1.0f));
	const glm::fvec3 half = glm::normalize(light + glm::fvec3(0.0f, 0.0f, 1.0f));
	const float rampWidth = float(region.z - region.x);
	const float rampHeight = float(region.w - region.y);
	const float radialRadius = std::max(1.0f, 0.5f * std::max(rampWidth, rampHeight));
	const float centreX = 0.5f * float(region.x + region.z);
	const float centreY = 0.5f * float(region.y + region.w);
	params.hi = glm::fvec4(style.hi, float(style.fill));
	params.lo = glm::fvec4(style.lo, float(style.blend));
	params.edge = glm::fvec4(style.edge, style.outlineWidth);
	params.rim = glm::fvec4(style.rim, style.rimWidth);
	params.shadow = glm::fvec4(style.shadowColour, style.bevelWidth);
	params.light = glm::fvec4(light, style.bevelStrength);
	params.halfVector = glm::fvec4(half, style.specular);
	params.materialTint = glm::fvec4(style.materialTint, style.gloss);
	params.innerGlow = glm::fvec4(style.innerGlowColour, style.innerGlowStrength);
	params.params0 = glm::fvec4(style.opacity, style.glossExponent, style.metalness,
		style.verticalGradient);
	params.params1 = glm::fvec4(maxDepth, centreX, centreY, radialRadius);
	params.params2 = glm::fvec4(float(region.y), rampHeight, style.innerGlowWidth, 0.0f);
	params.region = region;
	params.canvas = glm::uvec4(canvasSize, 0u, 0u);
	return params;
}

glm::fvec4 paintIconPixel(const std::vector<glm::fvec2>& field, std::uint32_t width,
		std::uint32_t height, const IconGpuPaintParams& params, std::uint32_t x, std::uint32_t y)
{
	glm::fvec4 result(0.0f);
	if (x >= width || y >= height)
		return result;
	if (x < params.region.x || x >= params.region.z || y < params.region.y
		|| y >= params.region.w)
		return result;
	const glm::fvec2 current = fieldAt(field, width, height, int(x), int(y));
	const float distance = current.x;
	const float smooth = current.y;
	const float opacity = clamp01(params.params0.x);
	const float fillMode = params.hi.w;
	const float blendMode = params.lo.w;
	const float outlineWidth = params.edge.w;
	const float outlineCoverage = clamp01(distance + outlineWidth + 0.5f);
	const float fillCoverage = clamp01(distance + 0.5f);
	if (outlineCoverage > 0.0f)
		overPixel(result, glm::fvec3(params.edge), outlineCoverage * opacity);
	if (fillCoverage > 0.0f) {
		const glm::fvec3 white(1.0f);
		const glm::fvec3 black(0.0f);
		const float rampHeight = params.params2.y;
		const float ramp = rampHeight > 0.0f
			? clamp01((float(y) + 0.5f - params.params2.x) / rampHeight) : 0.5f;
		const float depth = std::max(params.params1.x, 0.0f);
		const glm::fvec2 gradient(
			(fieldAt(field, width, height, int(x) + 1, int(y)).y
			 - fieldAt(field, width, height, int(x) - 1, int(y)).y) * 0.5f,
			(fieldAt(field, width, height, int(x), int(y) + 1).y
			 - fieldAt(field, width, height, int(x), int(y) - 1).y) * 0.5f);
		const glm::fvec3 normal = glm::normalize(glm::fvec3(-gradient.x, -gradient.y, 1.0f));
		const float lit = glm::dot(normal, glm::vec3(params.light));
		glm::fvec3 colour(0.0f);
		if (fillMode < 0.5f) {
			colour = glm::fvec3(params.hi);
		} else if (fillMode < 1.5f) {
			colour = mix3(glm::fvec3(params.hi), glm::fvec3(params.lo), ramp);
		} else if (fillMode < 2.5f) {
			const float radius = std::hypot(float(x) + 0.5f - params.params1.y,
				float(y) + 0.5f - params.params1.z);
			colour = mix3(glm::fvec3(params.hi), glm::fvec3(params.lo),
				clamp01(radius / std::max(params.params1.w, 1.0f)));
		} else if (fillMode < 3.5f) {
			const float fromEdge = clamp01(smooth / std::max(params.shadow.w, 0.01f));
			const float slope = (1.0f - fromEdge) * 2.4f;
			const glm::fvec3 metal = glm::normalize(
				glm::fvec3(-gradient.x * slope, -gradient.y * slope, 1.0f));
			const float nDotL = glm::dot(metal, glm::vec3(params.light));
			const float nDotH = std::max(0.0f, glm::dot(metal, glm::vec3(params.halfVector)));
			const float specular = std::pow(nDotH, 18.0f) * params.halfVector.w;
			const float tone = clamp01(0.52f + 0.48f * nDotL - 0.12f * ramp);
			const glm::fvec3 base = tone > 0.5f
				? mix3(glm::fvec3(params.lo), glm::fvec3(params.hi), (tone - 0.5f) * 2.0f)
				: mix3(glm::fvec3(params.shadow), glm::fvec3(params.lo), tone * 2.0f);
			const float occlusion = lerp(0.68f, 1.0f,
				smoothStep(0.0f, params.shadow.w * 0.35f, std::max(smooth, 0.0f)));
			colour = base * occlusion + glm::fvec3(specular);
		} else if (fillMode < 4.5f) {
			const float core = smoothStep(0.0f, std::max(params.params1.x * 0.6f, 1.0f), depth);
			colour = mix3(glm::fvec3(params.lo), glm::fvec3(params.hi), core) * (1.0f + 0.45f * core);
		} else {
			colour = glm::fvec3(params.hi);
		}
		colour *= 1.0f + params.params0.w * (0.5f - ramp);
		const float band = 1.0f - smoothStep(0.0f, std::max(params.shadow.w, 0.01f),
			std::max(smooth, 0.0f));
		const float shade = lit * band * params.light.w;
		if (shade > 0.0f)
			colour = mix3(colour, white, clamp01(shade));
		else if (shade < 0.0f)
			colour = mix3(colour, black, clamp01(-shade) * 0.85f);
		const float metalness = params.params0.z;
		if (metalness > 0.0f)
			colour = mix3(colour, colour * (0.55f + 0.9f * clamp01(lit)), metalness);
		if (params.halfVector.w > 0.0f) {
			const float specular = std::pow(std::max(0.0f, glm::dot(normal,
				glm::vec3(params.halfVector))), params.params0.y) * params.halfVector.w
				* (0.35f + 0.65f * band);
			colour += glm::fvec3(specular);
		}
		if (params.rim.w > 0.0f) {
			float rim = 1.0f - smoothStep(params.rim.w, params.rim.w + 1.0f,
				std::max(smooth, 0.0f));
			rim *= 0.30f + 0.70f * clamp01(0.5f + 0.6f * lit);
			colour = mix3(colour, glm::fvec3(params.rim), rim * 0.9f);
		}
		if (params.params2.z > 0.0f && params.innerGlow.w > 0.0f) {
			const float inner = 1.0f - clamp01(std::max(smooth, 0.0f) / params.params2.z);
			colour += glm::fvec3(params.innerGlow) * (inner * inner * params.innerGlow.w);
		}
		if (params.materialTint.w > 0.0f) {
			const float gloss = params.materialTint.w * (1.0f - smoothStep(0.10f, 0.52f, ramp))
				* smoothStep(params.rim.w * 0.5f, params.rim.w + 2.5f, std::max(smooth, 0.0f));
			colour = mix3(colour, white, clamp01(gloss) * 0.55f);
		}
		colour = glm::max(colour, glm::fvec3(0.0f));
		const float coverage = fillCoverage * opacity;
		if (blendMode < 0.5f)
			overPixel(result, colour, coverage);
		else if (blendMode < 1.5f)
			addPixel(result, colour, coverage);
		else
			screenPixel(result, colour, coverage);
	}
	return result;
}

namespace {

struct RasterLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
		Kld::StorageBufferBindingLayout { 0, 16, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 96, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 8, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

struct PaintLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
		Kld::StorageBufferBindingLayout { 0, 8, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 224, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 16, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

IconComputePass::IconComputePass() = default;
IconComputePass::~IconComputePass() = default;
IconComputePass::IconComputePass(IconComputePass&&) noexcept = default;
IconComputePass& IconComputePass::operator=(IconComputePass&&) noexcept = default;

IconComputePass IconComputePass::create(Lotte::Gfx::ResourceFactory& factory,
		std::uint32_t width, std::uint32_t height, std::uint32_t maxPayloadTexels)
{
	if (width == 0 || height == 0 || maxPayloadTexels == 0)
		throw std::invalid_argument("IconComputePass: invalid extent or payload capacity");
	IconComputePass pass;
	pass.factory_ = &factory;
	pass.width_ = width;
	pass.height_ = height;
	pass.maxPayloadTexels_ = maxPayloadTexels;
	pass.fieldBytes_ = width * height * static_cast<std::uint32_t>(sizeof(glm::fvec2));
	pass.paintBytes_ = width * height * static_cast<std::uint32_t>(sizeof(glm::fvec4));

	auto rasterLayout = std::make_shared<RasterLayout>();
	const Lotte::Gfx::EmbeddedShader& rasterShader =
		Lotte::Gfx::embeddedShader("icon_sdf_raster.comp");
	rasterLayout->shader = rasterShader.descriptor();
	rasterLayout->storage[0].size = maxPayloadTexels
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	rasterLayout->storage[2].size = pass.fieldBytes_;
	rasterLayout->binding.storageBuffers = rasterLayout->storage.data();
	rasterLayout->binding.storageBufferCount =
		static_cast<std::uint32_t>(rasterLayout->storage.size());
	factory.retain(rasterLayout);
	pass.rasterPipeline_ = factory.createComputePipeline("LotteIconRaster",
		&rasterLayout->shader, &rasterLayout->binding);

	auto paintLayout = std::make_shared<PaintLayout>();
	const Lotte::Gfx::EmbeddedShader& paintShader =
		Lotte::Gfx::embeddedShader("icon_paint.comp");
	paintLayout->shader = paintShader.descriptor();
	paintLayout->storage[0].size = pass.fieldBytes_;
	paintLayout->storage[2].size = pass.paintBytes_;
	paintLayout->binding.storageBuffers = paintLayout->storage.data();
	paintLayout->binding.storageBufferCount =
		static_cast<std::uint32_t>(paintLayout->storage.size());
	factory.retain(paintLayout);
	pass.paintPipeline_ = factory.createComputePipeline("LotteIconPaint",
		&paintLayout->shader, &paintLayout->binding);

	pass.payload_ = factory.createBuffer(rasterLayout->storage[0].size,
		Kld::BUFFER_USAGE_STORAGE);
	pass.field_ = factory.createBuffer(pass.fieldBytes_, Kld::BUFFER_USAGE_STORAGE);
	pass.paint_ = factory.createBuffer(pass.paintBytes_, Kld::BUFFER_USAGE_STORAGE);
	pass.rasterData_ = std::make_shared<IconGpuRasterParams>();
	pass.rasterSettings_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(IconGpuRasterParams)), Kld::BUFFER_USAGE_STORAGE,
		pass.rasterData_.get(), pass.rasterData_);
	pass.paintData_ = std::make_shared<IconGpuPaintParams>();
	pass.paintSettings_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(IconGpuPaintParams)), Kld::BUFFER_USAGE_STORAGE,
		pass.paintData_.get(), pass.paintData_);
	return pass;
}

void IconComputePass::recordRasterise(CommandBuffer& commands, const IconSdfView& view,
		const IconGpuRasterParams& params)
{
	if (!isValid())
		return;
	payloadData_ = packIconSdfPayload(view);
	if (payloadData_.size() > maxPayloadTexels_)
		throw std::invalid_argument("IconComputePass: payload exceeds the declared capacity");
	const std::uint32_t payloadBytes = static_cast<std::uint32_t>(
		payloadData_.size() * sizeof(glm::fvec4));
	payload_.update(0, payloadBytes, payloadData_.data());
	*rasterData_ = params;
	rasterSettings_.update(0, static_cast<std::uint32_t>(sizeof(IconGpuRasterParams)),
		rasterData_.get());
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { rasterPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, payload_.id(), 0, payloadBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, rasterSettings_.id(), 0,
			static_cast<std::uint32_t>(sizeof(IconGpuRasterParams)),
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2, field_.id(), 0, fieldBytes_,
			Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groupsX = (width_ + 7u) / 8u;
	const std::uint32_t groupsY = (height_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groupsX, groupsY, 1u } } });
}

void IconComputePass::recordPaint(CommandBuffer& commands, const IconGpuPaintParams& params)
{
	if (!isValid())
		return;
	*paintData_ = params;
	paintSettings_.update(0, static_cast<std::uint32_t>(sizeof(IconGpuPaintParams)),
		paintData_.get());
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { paintPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, field_.id(), 0, fieldBytes_,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, paintSettings_.id(), 0,
			static_cast<std::uint32_t>(sizeof(IconGpuPaintParams)),
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2, paint_.id(), 0, paintBytes_,
			Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groupsX = (width_ + 7u) / 8u;
	const std::uint32_t groupsY = (height_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groupsX, groupsY, 1u } } });
}

} // namespace Procedural
} // namespace Lotte
