#include "FancyWaterOverlay.hpp"
#include "Log.hpp"
#include <Lotte/Material/LteWater.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Sandbox {

std::unique_ptr<FancyWaterOverlay> FancyWaterOverlay::create(
	Lotte::Gfx::ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
	const FancyWaterConfig& config)
{
	auto overlay = std::make_unique<FancyWaterOverlay>();
	overlay->factory_ = &factory;
	overlay->config_ = config;
	overlay->oceanPass_ = Lotte::Gfx::OceanFftPass::create(factory, 64u, 4u);
	overlay->waterPass_ = Lotte::Gfx::WaterPass::create(factory);
	overlay->reflectionPass_ = Lotte::Gfx::ScreenSpaceReflectionPass::create(
		factory, factory.conventions());
	const float scale = std::max(config.unitsPerMeter, 1.0e-3f);
	overlay->oceanSettings_.gravity = 9.81f * scale;
	overlay->oceanSettings_.depth = 20.0f * scale;
	overlay->oceanSettings_.size = 64u;
	overlay->oceanSettings_.cascades = 4u;
	overlay->oceanSettings_.patchSize = std::max(config.patchSize, 1.0f);
	Lotte::Gfx::OceanWindSea sea;
	sea.alpha = 0.0162f;
	sea.peakFactor = 2.6f;
	sea.shortWavesFade = 0.9f;
	sea.windDirection = 0.6f;
	overlay->oceanSettings_.spectrum =
		Lotte::Gfx::oceanCascadeSpectra(overlay->oceanSettings_, sea);
	overlay->oceanSettings_.foamBias = 0.55f;
	overlay->oceanSettings_.foamThreshold = 0.05f;
	overlay->oceanSettings_.foamAdd = 0.1f;
	overlay->oceanSettings_.foamDecay = 0.0175f;
	overlay->oceanSettings_.foamDiffusion = 0.0f;
	overlay->createTargets(std::max<std::uint16_t>(width, 1u),
						   std::max<std::uint16_t>(height, 1u));
	overlay->uploadVertices_ = std::make_shared<std::vector<glm::vec3>>();
	overlay->uploadIndices_ = std::make_shared<std::vector<std::uint32_t>>();
	overlay->vertexDescriptor_.stride = static_cast<std::uint32_t>(sizeof(glm::vec3));
	overlay->vertexDescriptor_.descriptors =
		std::span<const Kld::AttributeDescriptor>(&overlay->positionAttr_, 1u);
	overlay->initialized_ = overlay->oceanPass_.isValid() && overlay->waterPass_.isValid();
	if (overlay->initialized_) {
		Sandbox::log("FancyWaterOverlay: enabled (dynamic tessellation: %s, patch=%.1f)",
			overlay->waterPass_.supportsTessellation() ? "GPU" : "fallback",
			double(overlay->oceanSettings_.patchSize));
	}
	return overlay;
}

bool FancyWaterOverlay::isValid() const noexcept
{
	return initialized_ && oceanPass_.isValid() && waterPass_.isValid();
}

void FancyWaterOverlay::createTargets(std::uint16_t width, std::uint16_t height)
{
	if (factory_ == nullptr || width == 0u || height == 0u)
		return;
	Lotte::Gfx::RenderTargetDescription reflection;
	reflection.width = width;
	reflection.height = height;
	reflection.colorFormat = Kld::TextureFormat::RGBA16F;
	reflection.depth = false;
	reflection.sampleable = true;
	reflectionTarget_.emplace(Lotte::Gfx::RenderTarget::create(*factory_, reflection));

	Lotte::Gfx::RenderTargetDescription surface;
	surface.width = width;
	surface.height = height;
	surface.colorFormat = Kld::TextureFormat::RGBA16F;
	surface.depth = true;
	surface.sampleable = true;
	surface.storage = false;
	reflectionSurface_.emplace(Lotte::Gfx::RenderTarget::create(*factory_, surface));
}

void FancyWaterOverlay::resize(std::uint16_t width, std::uint16_t height)
{
	if (width == 0u || height == 0u)
		return;
	createTargets(width, height);
}

void FancyWaterOverlay::update(float deltaSeconds)
{
	if (!isValid())
		return;
	const float dt = std::clamp(deltaSeconds, 0.0f, 0.1f);
	time_ += dt;
	oceanDirty_ = true;
}

void FancyWaterOverlay::ensureBuffers(std::size_t vertexCount, std::size_t indexCount)
{
	if (factory_ == nullptr)
		return;
	if (vertexCount > vertexCapacity_) {
		vertexCapacity_ = std::max(vertexCount, std::max<std::size_t>(vertexCapacity_ * 2u, 256u));
		vertexBuffer_ = factory_->createBuffer(
			static_cast<std::uint32_t>(vertexCapacity_ * sizeof(glm::vec3)),
			Kld::BUFFER_USAGE_VERTEX);
	}
	if (indexCount > indexCapacity_) {
		indexCapacity_ = std::max(indexCount, std::max<std::size_t>(indexCapacity_ * 2u, 512u));
		indexBuffer_ = factory_->createBuffer(
			static_cast<std::uint32_t>(indexCapacity_ * sizeof(std::uint32_t)),
			Kld::BUFFER_USAGE_INDEX);
	}
}

void FancyWaterOverlay::record(Lotte::Gfx::HdrChain& hdr, const Lotte::Gfx::FrameUniforms& frame,
	const glm::mat4& canonicalViewProjection, std::span<const glm::vec3> positions,
	std::span<const std::uint32_t> indices, Kld::HandleId skyCube,
	Kld::HandleId shadow0, Kld::HandleId shadow1, Kld::HandleId shadow2)
{
	if (!isValid() || positions.empty() || indices.size() < 3u)
		return;
	const std::size_t triIndexCount = (indices.size() / 3u) * 3u;
	if (triIndexCount < 3u)
		return;

	if (oceanDirty_) {
		const float period = std::max(oceanSettings_.repeatTime, 1.0f);
		const float phase = std::fmod(time_, period);
		oceanSettings_.time = phase;
		oceanSettings_.frameTime = phase;
		oceanPass_.record(factory_->commands(), oceanSettings_);
		oceanDirty_ = false;
	}

	ensureBuffers(positions.size(), triIndexCount);
	uploadVertices_->assign(positions.begin(), positions.end());
	uploadIndices_->assign(indices.begin(), indices.begin() + static_cast<std::ptrdiff_t>(triIndexCount));
	vertexBuffer_.update(0u,
		static_cast<std::uint32_t>(uploadVertices_->size() * sizeof(glm::vec3)),
		uploadVertices_->data());
	indexBuffer_.update(0u,
		static_cast<std::uint32_t>(uploadIndices_->size() * sizeof(std::uint32_t)),
		uploadIndices_->data());

	Lotte::Gfx::MeshView view;
	view.vertexBuffer = vertexBuffer_.id();
	view.indexBuffer = indexBuffer_.id();
	view.layout = &vertexDescriptor_;
	view.vertexCount = static_cast<std::uint32_t>(positions.size());
	view.indexCount = static_cast<std::uint32_t>(triIndexCount);
	view.indexType = Kld::IndexType::Uint32;

	Lotte::Gfx::MeshDrawRange range;
	range.indexOffset = 0u;
	range.indexCount = static_cast<std::uint32_t>(triIndexCount);
	range.vertexOffset = 0u;
	range.instanceCount = 1u;

	Lotte::Gfx::WaterDrawOptions waterOptions;
	waterOptions.cascades = oceanSettings_.cascades;
	waterOptions.patchSize = oceanSettings_.patchSize;
	waterOptions.environmentCube = skyCube;
	waterOptions.foamTexture = oceanPass_.foamTexture();
	waterOptions.shadowMap = shadow0;
	waterOptions.shadowMap1 = shadow1;
	waterOptions.shadowMap2 = shadow2;
	waterOptions.dynamicTessellation = true;
	waterOptions.doubleSided = true;
	waterOptions.tessMinEdgeLength = config_.tessMinEdgeLength;
	waterOptions.tessDistanceScale = config_.tessDistanceScale;
	waterOptions.tessMaxFactor = config_.tessMaxFactor;
	{
		const glm::fvec3 sun(std::max(frame.lightColour.x, 1.0e-3f),
			std::max(frame.lightColour.y, 1.0e-3f), std::max(frame.lightColour.z, 1.0e-3f));
		Lotte::Material::WaterSettings reference {};
		reference.displacementScale = config_.displacementScale;
		reference.displacementFadeDistance = config_.displacementFadeDistance;
		reference.scatterColour = reference.scatterColour / sun;
		reference.bubbleColour = reference.bubbleColour / sun;
		waterOptions.settings = reference;
	}
	const float texel0 = oceanSettings_.patchSize / float(oceanSettings_.size);
	waterOptions.vertexLodBias = std::log2(std::max(config_.tessMinEdgeLength / texel0, 1.0e-3f));

	const bool traceReflection = reflectionPass_.isValid() && reflectionTarget_.has_value()
		&& reflectionSurface_.has_value();
	if (traceReflection) {
		Lotte::Gfx::WaterDrawOptions surfaceOptions = waterOptions;
		surfaceOptions.pass = Lotte::Gfx::RenderPassOptions { true, true };
		waterPass_.recordSurface(*reflectionSurface_, frame, oceanPass_.displacementTexture(),
			oceanPass_.slopeTexture(), view, range, surfaceOptions);
		Lotte::Gfx::ReflectionSettings reflectionSettings;
		reflectionSettings.maxSteps = 24u;
		reflectionSettings.stepLength = 0.35f;
		reflectionSettings.hitTolerance = 0.02f;
		reflectionSettings.thickness = 0.1f;
		reflectionSettings.maxDistance = config_.displacementFadeDistance * 0.5f;
		hdr.recordDepthHierarchy(hdr.sceneTarget().depthImage().id());
		reflectionPass_.record(hdr.sceneTarget().colorImage().id(),
			hdr.sceneTarget().depthImage().id(), hdr.sceneTarget().colorImage(1).id(),
			glm::inverse(canonicalViewProjection), glm::vec3(frame.cameraPosition),
			reflectionSettings, reflectionTarget_->width(), reflectionTarget_->height(),
			reflectionTarget_->colorImage().id(), reflectionSurface_->colorImage().id(),
			reflectionSurface_->depthImage().id(),
			hdr.depthHierarchyNearestImage(), hdr.depthHierarchyLevels());
		waterOptions.reflectionTexture = reflectionTarget_->colorImage().id();
		waterOptions.reflectionStrength = 0.7f;
	}

	waterPass_.record(hdr.sceneTarget(), frame, oceanPass_.displacementTexture(),
		oceanPass_.slopeTexture(), view, range, waterOptions);
}

} // namespace Sandbox
