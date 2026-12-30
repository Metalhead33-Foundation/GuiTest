/**
 * @file JklScene.cpp
 * @brief Sith-engine `.jkl` 3D sector-portal scene: upload once, portal-cull per frame, and
 *        render through the shared skybox, IBL, cascaded-shadow and HDR post-processing pipeline.
 */
#include "JklScene.hpp"
#include "Log.hpp"
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteImageDecode.hpp>
#include <Lotte/GFX/LteKaldiContext.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace Sandbox {

namespace {

/// @brief Standing eye lift above `walkplayer` origin in Sith units (~1.5 m).
constexpr float kEyeHeight = 0.14f;
/// @brief Near/far clip planes in Sith units (~10 m per unit).
constexpr float kNearPlane = 0.04f;
constexpr float kFarPlane = 300.0f;
constexpr float kCascadeFarPlane = 120.0f;

Lotte::Gfx::VertexLayout jklLayout()
{
	return Lotte::Gfx::VertexLayoutBuilder {}
		.with(Lotte::Gfx::VertexChannel::Position)
		.with(Lotte::Gfx::VertexChannel::Normal)
		.with(Lotte::Gfx::VertexChannel::Tangent)
		.with(Lotte::Gfx::VertexChannel::Colour0)
		.with(Lotte::Gfx::VertexChannel::TexCoord0)
		.with(Lotte::Gfx::VertexChannel::TexCoord1)
		.build();
}

glm::vec3 toEngine(const glm::vec3& value) noexcept
{
	return glm::vec3(value.x, value.z, -value.y);
}

glm::vec3 fromEngine(const glm::vec3& value) noexcept
{
	return glm::vec3(value.x, -value.z, value.y);
}

std::string stemOf(const std::string& path)
{
	std::string stem = path;
	const std::size_t slash = stem.find_last_of("/\\");
	if (slash != std::string::npos)
		stem.erase(0, slash + 1);
	const std::size_t dot = stem.find_last_of('.');
	if (dot != std::string::npos)
		stem.erase(dot);
	return stem;
}

/// @brief Opened GOB archive handle + parsed directory for resource lookups during load.
struct MountedGob {
	Elv::Io::uDevice device;
	Lotte::Jkl::GobArchive archive;
};

std::uint64_t deviceSize(Elv::Io::Device& device)
{
	device.seek(0, Elv::Io::SeekOrigin::END);
	const long end = device.tell();
	device.seek(0, Elv::Io::SeekOrigin::SET);
	return end > 0 ? static_cast<std::uint64_t>(end) : 0u;
}

std::vector<std::byte> readFromGobs(std::vector<MountedGob>& gobs, std::string_view path)
{
	for (MountedGob& gob : gobs) {
		if (const Lotte::Jkl::GobEntry* entry = gob.archive.find(path))
			return Lotte::Jkl::GobArchive::readEntry(*gob.device, *entry);
	}
	return {};
}

} // namespace

JklScene::JklScene() = default;
JklScene::~JklScene() = default;

std::unique_ptr<JklScene> JklScene::create(Lotte::Gfx::KaldiContext& context, Elv::Io::System& io,
		const std::string& levelArchive, const std::string& levelEntry,
		const std::vector<std::string>& resourceArchives,
		std::uint16_t width, std::uint16_t height, bool fancyWater, bool deferred)
{
	auto view = std::unique_ptr<JklScene>(new JklScene());
	view->deferredEnabled_ = deferred;
	view->context_ = &context;
	view->factory_ = &context.resources();

	// Open the level archive and every resource archive.
	std::vector<MountedGob> gobs;
	const auto mountGob = [&](const std::string& archivePath) -> bool {
		try {
			Elv::Io::uDevice dev = io.openUnique(archivePath.c_str(), Elv::Io::Mode::READ);
			if (!dev || !dev->isValid())
				return false;
			MountedGob mounted;
			const std::uint64_t size = deviceSize(*dev);
			if (!mounted.archive.parseDirectory(*dev, size))
				return false;
			mounted.device = std::move(dev);
			gobs.push_back(std::move(mounted));
			return true;
		} catch (const std::exception&) {
			return false;
		}
	};

	if (!mountGob(levelArchive)) {
		view->error_ = "JKL: cannot open archive " + levelArchive;
		return view;
	}
	for (const std::string& extra : resourceArchives) {
		if (extra != levelArchive)
			mountGob(extra);
	}

	const std::vector<std::byte> jklBytes = readFromGobs(gobs, levelEntry);
	if (jklBytes.empty()) {
		view->error_ = "JKL: entry " + levelEntry + " not found in " + levelArchive;
		return view;
	}
	view->map_ = Lotte::Jkl::JklMap::parse(
		std::string_view(reinterpret_cast<const char*>(jklBytes.data()), jklBytes.size()),
		stemOf(levelEntry));
	if (!view->map_.isValid()) {
		view->error_ = "JKL: " + view->map_.error;
		return view;
	}

	// Decode the level's primary colourmap (`.cmp`) for 8-bit indexed `.mat` textures.
	Lotte::Jkl::JklColormap primaryColormap;
	bool hasColormap = false;
	for (const std::string& cmpName : view->map_.colormaps) {
		const std::vector<std::byte> cmpBytes = readFromGobs(gobs, cmpName);
		if (cmpBytes.empty())
			continue;
		Lotte::Jkl::JklColormap parsed = Lotte::Jkl::JklColormap::parse(cmpBytes);
		if (parsed.isValid()) {
			primaryColormap = std::move(parsed);
			hasColormap = true;
			break;
		}
	}

	// Decode `.mat` textures and collect `(width, height)` for `.jkl` texel-UV normalization.
	view->batchTextures_.resize(view->map_.materials.size());
	std::vector<glm::uvec2> materialSizes(view->map_.materials.size(), glm::uvec2(64u, 64u));
	view->unresolvedTextures_ = 0u;
	for (std::size_t i = 0; i < view->map_.materials.size(); ++i) {
		const std::string& matName = view->map_.materials[i].name;
		if (matName.empty()) {
			++view->unresolvedTextures_;
			continue;
		}
		const std::vector<std::byte> matBytes = readFromGobs(gobs, matName);
		if (matBytes.empty()) {
			++view->unresolvedTextures_;
			continue;
		}
		const Lotte::Jkl::JklMaterialImage decodedMat = Lotte::Jkl::JklMaterialImage::decode(
			matBytes, hasColormap ? &primaryColormap : nullptr);
		if (!decodedMat.isValid()) {
			++view->unresolvedTextures_;
			continue;
		}
		materialSizes[i] = glm::uvec2(decodedMat.width, decodedMat.height);
		view->batchTextures_[i].hasTransparency = decodedMat.hasTransparency;
		try {
			auto target = std::make_shared<Euph::Media::Image::DecodeTarget>(
				Euph::Media::Image::fromImageToDecodeTarget(decodedMat.image));
			view->batchTextures_[i].texture.emplace(view->factory_->createTexture2D(target));
			view->batchTextures_[i].handle = view->batchTextures_[i].texture->id();
		} catch (const std::exception&) {
			++view->unresolvedTextures_;
		}
	}

	if (!view->culler_.build(view->map_, materialSizes)) {
		view->error_ = "JKL: " + view->culler_.error();
		return view;
	}

	const bool tenBit = context.device() != nullptr
		&& context.device()->capabilities().presentationFormat == Kld::TextureFormat::RGB10A2U
		&& context.device()->capabilities().supportsTenBitStorageImage;
	view->outputFormat_ = tenBit ? Kld::TextureFormat::RGB10A2U : Kld::TextureFormat::RGBA8U;

	Lotte::Gfx::RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = view->outputFormat_;
	description.depth = false;
	description.sampleable = true;
	description.clearColor = glm::fvec4(0.02f, 0.025f, 0.035f, 1.0f);
	view->target_ = Lotte::Gfx::RenderTarget::create(*view->factory_, description);
	if (!view->target_.isValid()) {
		view->error_ = "JKL: display target could not be created";
		return view;
	}

	view->createHdrChain(width, height);
	if (!view->hdr_ || !view->hdr_->isValid()) {
		view->error_ = "JKL: HDR chain could not be created";
		return view;
	}
	view->createDeferredResources(width, height);
	if (view->deferredEnabled_ && (!view->deferredPass_ || !view->deferredPass_->isValid())) {
		view->error_ = "JKL: deferred pass could not be created";
		return view;
	}
	view->grade_.exposure = 1.0f;
	view->grade_.toneMap = Lotte::Gfx::ToneMap::Aces;
	view->grade_.outputSrgb = true;
	view->grade_.lutEnabled = false;
	view->grade_.grain = 0.015f;
	view->grade_.ditherDepth = tenBit ? Lotte::Gfx::DitherDepth::TenBit
									  : Lotte::Gfx::DitherDepth::EightBit;

	const Lotte::Gfx::VertexLayout layout = jklLayout();
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	const std::span<const Kld::AttributeDescriptor> attributes = layout.attributes();
	const Lotte::Gfx::Pipeline pipeline(
		{ Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
			Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
		layout.stride());
	view->pass_ = Lotte::Gfx::ForwardPass::create(*view->factory_, pipeline);
	view->pass_.setMaterialSurface(
		Lotte::Gfx::materialSurfaceUniforms(Lotte::Material::MaterialDescription {}));

	const Lotte::Gfx::EmbeddedShader& shadowVertex = Lotte::Gfx::embeddedShader("shadow.vert");
	const Lotte::Gfx::EmbeddedShader& shadowFragment = Lotte::Gfx::embeddedShader("shadow.frag");
	const Lotte::Gfx::Pipeline shadowPipeline(
		{ Lotte::Gfx::ShaderBinary(shadowVertex.stage, shadowVertex.wordSpan()),
			Lotte::Gfx::ShaderBinary(shadowFragment.stage, shadowFragment.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
		layout.stride());
	view->shadowPass_ = Lotte::Gfx::ShadowPass::create(*view->factory_, shadowPipeline);
	view->cascadeShadowAtlas_ = Lotte::Gfx::CascadeShadowAtlas::create(*view->factory_,
		Lotte::Gfx::shadowTierSettings(Lotte::Gfx::ShadowQualityTier::Medium).resolution, 3);

	view->skybox_ = Lotte::Gfx::SkyboxPass::create(*view->factory_, view->factory_->conventions());
	view->loadSkybox(io);
	view->buildVertexBuffer();

	const glm::vec3 start = view->map_.hasStart
		? view->map_.startPosition
		: (!view->map_.sectors.empty() ? view->map_.sectors[0].center : glm::vec3(0.0f));
	view->camera_.position = toEngine(start) + glm::vec3(0.0f, kEyeHeight, 0.0f);
	view->camera_.yaw = glm::radians(90.0f - view->map_.startYawDegrees);
	view->camera_.pitch = 0.0f;

	view->frame_.lightDirection = glm::normalize(glm::fvec4(-0.45f, 0.80f, -0.35f, 0.0f));
	view->frame_.lightColour = glm::fvec4(4.0f, 3.85f, 3.55f, 0.0f);
	view->frame_.ambient = glm::fvec4(0.05f, 0.06f, 0.08f, 0.65f);
	view->frame_.fogParameters = glm::fvec4(0.68f, 0.73f, 0.82f, 0.004f);
	view->frame_.shadowParameters = glm::fvec4(0.0f);

	view->surface_.baseColour = glm::fvec4(1.0f);
	view->surface_.surfaceParameters = glm::fvec4(0.0f, 0.82f, 1.0f, 0.0f);
	view->surface_.flags = glm::uvec4(0u, 0u, 0u, Lotte::Material::SurfaceConstants::HdrOutputFlag);

	Sandbox::log("Jkl: %s, %zu sectors, %zu portals, %zu drawable surfaces, %zu/%zu materials loaded",
			stemOf(levelEntry).c_str(), view->map_.sectors.size(), view->culler_.portalCount(),
			view->culler_.drawableSurfaceCount(),
			view->map_.materials.size() - view->unresolvedTextures_,
			view->map_.materials.size());
	if (fancyWater) {
		FancyWaterConfig wc;
		wc.unitsPerMeter = 0.1f;
		wc.patchSize = 10.0f;
		wc.displacementScale = 0.35f;
		wc.displacementFadeDistance = 60.0f;
		wc.tessMinEdgeLength = 0.12f;
		wc.tessDistanceScale = 0.05f;
		wc.tessMaxFactor = 16.0f;
		view->fancyWater_ = FancyWaterOverlay::create(*view->factory_, width, height, wc);
		if (view->fancyWater_ && view->fancyWater_->isValid()) {
			view->waterPositions_.reserve(view->culler_.vertices().size());
			for (const Lotte::Jkl::JklVertex& v : view->culler_.vertices())
				view->waterPositions_.push_back(toEngine(v.position));
		} else {
			view->fancyWater_.reset();
		}
	}
	view->ready_ = true;
	view->progress_.ready = true;
	view->progress_.fraction = 1.0f;
	view->progress_.stage = "Level ready";
	return view;
}

void JklScene::createHdrChain(std::uint16_t width, std::uint16_t height)
{
	Lotte::Gfx::HdrChainDescription hdrDescription;
	hdrDescription.width = width;
	hdrDescription.height = height;
	hdrDescription.outputFormat = outputFormat_;
	hdrDescription.antialias = Lotte::Gfx::AntialiasMode::Fxaa;
	hdrDescription.aoEnabled = true;
	hdrDescription.depthHierarchyEnabled = true;
	// Sith units are ~10 m per unit, so contact AO radius is ~0.25 units (~2.5 m).
	hdrDescription.ao.radius = 180.0f;
	hdrDescription.ao.intensity = 2.0f;
	hdrDescription.ao.worldRadius = 0.25f;
	hdrDescription.ao.bias = 0.004f;
	hdrDescription.ao.sampleCount = 24;
	if (hdr_)
		hdrDescription.screenSpaceDisplacement = hdr_->screenSpaceDisplacement();
	hdr_ = std::make_unique<Lotte::Gfx::HdrChain>(
		Lotte::Gfx::HdrChain::create(*factory_, hdrDescription));
}

void JklScene::createDeferredResources(std::uint16_t width, std::uint16_t height)
{
	deferredPass_.reset();
	deferredWboit_.reset();
	deferredLitImage_ = 0u;
	if (!deferredEnabled_ || factory_ == nullptr || width == 0 || height == 0)
		return;
	deferredPass_ = std::make_unique<Lotte::Gfx::DeferredPass>(
		Lotte::Gfx::DeferredPass::create(*factory_, width, height));
	if (!deferredPass_->isValid())
		return;
	deferredWboit_ = std::make_unique<Lotte::Gfx::WboitPass>(
		Lotte::Gfx::WboitPass::create(*factory_, width, height,
			factory_->conventions(), 1u, deferredPass_->depthImageHandle()));
	if (deferredWboit_->isValid()) {
		const Lotte::Gfx::VertexLayout layout = jklLayout();
		const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
		const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("wboit_accumulate.frag");
		const std::span<const Kld::AttributeDescriptor> attributes = layout.attributes();
		deferredWboit_->setEmitPipeline(Lotte::Gfx::Pipeline(
			{ Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride()));
	}
}

void JklScene::loadSkybox(Elv::Io::System& io)
{
	if (!skybox_.isValid() || factory_ == nullptr)
		return;
	const std::string path = "/skybox/cloudy/Cubemap_Sky_21-512x512.png";
	std::vector<std::byte> encoded;
	try {
		Elv::Io::uDevice file = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid())
			return;
		encoded = file->readAllAsVector<std::byte>();
	} catch (const std::exception&) {
		return;
	}
	Lotte::Gfx::Rgba8Image image;
	try {
		image = Lotte::Gfx::decodeImagePayload(encoded, "png");
	} catch (const std::exception&) {
		return;
	}
	const Euph::Media::Image::ImageDimensions dimensions = image.getDimensions();
	if (dimensions.width < 4u || dimensions.height < 3u)
		return;
	const std::uint32_t faceSize = std::min(dimensions.width / 4u, dimensions.height / 3u);
	if (faceSize == 0 || dimensions.width != faceSize * 4u || dimensions.height != faceSize * 3u)
		return;

	const std::span<const Euph::Media::Image::PixelRGBA_U8> source = image.getPixels();
	const std::size_t rowBytes = std::size_t(faceSize) * 4u;
	auto copyFace = [&](std::size_t slot, std::uint32_t column, std::uint32_t row) {
		std::vector<std::uint8_t>& destination = skyFaceData_[slot];
		destination.resize(rowBytes * faceSize);
		for (std::uint32_t y = 0; y < faceSize; ++y) {
			for (std::uint32_t x = 0; x < faceSize; ++x) {
				const std::size_t sourceIndex = std::size_t(row * faceSize + y) * dimensions.width
					+ (column * faceSize + x);
				const Euph::Media::Image::PixelRGBA_U8& pixel = source[sourceIndex];
				const std::size_t destinationIndex = std::size_t(y) * rowBytes + std::size_t(x) * 4u;
				destination[destinationIndex + 0] = pixel.r;
				destination[destinationIndex + 1] = pixel.g;
				destination[destinationIndex + 2] = pixel.b;
				destination[destinationIndex + 3] = pixel.a;
			}
		}
	};
	struct FaceSpec {
		Kld::TextureCubeFace target;
		std::uint32_t column;
		std::uint32_t row;
	};
	const std::array<FaceSpec, 6> faces { {
		{ Kld::TextureCubeFace::PositiveX, 2u, 1u },
		{ Kld::TextureCubeFace::NegativeX, 0u, 1u },
		{ Kld::TextureCubeFace::PositiveY, 1u, 0u },
		{ Kld::TextureCubeFace::NegativeY, 1u, 2u },
		{ Kld::TextureCubeFace::PositiveZ, 1u, 1u },
		{ Kld::TextureCubeFace::NegativeZ, 3u, 1u },
	} };
	for (std::size_t index = 0; index < faces.size(); ++index)
		copyFace(index, faces[index].column, faces[index].row);

	std::uint8_t mipLevels = 1;
	for (std::uint32_t extent = faceSize; extent > 1u; extent /= 2u)
		++mipLevels;

	Lotte::CommandBuffer& commands = factory_->commands();
	skyCube_ = Lotte::KldOopDetail::createTextureCube(commands, Kld::TextureFormat::RGBA8U,
		mipLevels, false, static_cast<std::uint16_t>(faceSize));
	for (std::size_t index = 0; index < faces.size(); ++index) {
		skyCube_.updateCubeFace(faces[index].target, Kld::TextureFormat::RGBA8U, 0,
			0, 0, static_cast<std::uint16_t>(faceSize), static_cast<std::uint16_t>(faceSize),
			skyFaceData_[index].data());
	}
	skyCube_.generateMipmaps();
	recordEnvironmentIbl();
}

void JklScene::recordEnvironmentIbl()
{
	if (skyCube_.id() == 0 || factory_ == nullptr)
		return;
	Lotte::Gfx::IblPrefilterSettings settings;
	settings.irradianceSamples = 32u;
	settings.prefilterSamples = 32u;
	settings.brdfSamples = 64u;
	Lotte::Gfx::IblPrefilterPass pass = Lotte::Gfx::IblPrefilterPass::create(*factory_, settings);
	if (!pass.isValid()) {
		environmentIbl_ = false;
		return;
	}
	pass.record(skyCube_.id());
	environmentMips_ = pass.prefilteredMipCount();
	environmentIbl_ = true;
	iblPrefilter_.emplace(std::move(pass));
}

void JklScene::buildVertexBuffer()
{
	vertexData_ = std::make_shared<Lotte::Gfx::MeshData>(jklLayout());
	for (const Lotte::Jkl::JklVertex& vertex : culler_.vertices()) {
		const std::uint32_t index = vertexData_->pushVertex();
		const glm::vec3 position = toEngine(vertex.position);
		const glm::vec3 normal = toEngine(vertex.normal);
		const float p[3] { position.x, position.y, position.z };
		const float n[3] { normal.x, normal.y, normal.z };
		const float c[4] { 1.0f, 1.0f, 1.0f, 1.0f };
		const float uv[2] { vertex.uv.x, vertex.uv.y };
		const float tangent[4] { 1.0f, 0.0f, 0.0f, 1.0f };
		const float uv1[2] { 0.0f, 0.0f };
		vertexData_->setVertexChannel(index, Lotte::Gfx::VertexChannel::Position,
			std::span<const float>(p, 3));
		vertexData_->setVertexChannel(index, Lotte::Gfx::VertexChannel::Normal,
			std::span<const float>(n, 3));
		vertexData_->setVertexChannel(index, Lotte::Gfx::VertexChannel::Tangent,
			std::span<const float>(tangent, 4));
		vertexData_->setVertexChannel(index, Lotte::Gfx::VertexChannel::Colour0,
			std::span<const float>(c, 4));
		vertexData_->setVertexChannel(index, Lotte::Gfx::VertexChannel::TexCoord0,
			std::span<const float>(uv, 2));
		vertexData_->setVertexChannel(index, Lotte::Gfx::VertexChannel::TexCoord1,
			std::span<const float>(uv1, 2));
	}

	const std::span<const Lotte::Gfx::MeshByte> bytes = vertexData_->vertexBytes();
	vertexBuffer_.emplace(factory_->createBuffer(static_cast<std::uint32_t>(bytes.size()),
			Kld::BUFFER_USAGE_VERTEX, bytes.data()));
	const std::uint32_t maxIndices = static_cast<std::uint32_t>(culler_.indexCount());
	indexBuffer_.emplace(factory_->createBuffer(
			maxIndices * static_cast<std::uint32_t>(sizeof(std::uint32_t)), Kld::BUFFER_USAGE_INDEX));
	meshView_.vertexBuffer = vertexBuffer_->id();
	meshView_.indexBuffer = indexBuffer_->id();
	meshView_.layout = &vertexData_->vertexLayout().descriptor();
	meshView_.vertexCount = vertexData_->vertexCount();
	meshView_.indexCount = maxIndices;
	meshView_.indexType = Kld::IndexType::Uint32;

	// Static full-level shadow index buffer for the 3-cascade directional shadow pass.
	// Exclude translucent surfaces (water, glass) so they do not cast opaque shadow slabs.
	Lotte::Jkl::JklDrawList allDrawList;
	const bool prevPortals = culler_.portalCullingEnabled();
	culler_.setPortalCullingEnabled(false);
	culler_.cull(Elv::Util::Frustum {}, glm::vec3(0.0f), allDrawList);
	culler_.setPortalCullingEnabled(prevPortals);
	std::vector<std::uint32_t> shadowIndices;
	shadowIndices.reserve(allDrawList.indices.size());
	for (const Lotte::Jkl::JklBatch& batch : allDrawList.batches) {
		if (batch.translucent)
			continue;
		const std::uint32_t end = std::min<std::uint32_t>(
			batch.firstIndex + batch.indexCount, static_cast<std::uint32_t>(allDrawList.indices.size()));
		shadowIndices.insert(shadowIndices.end(),
			allDrawList.indices.begin() + batch.firstIndex,
			allDrawList.indices.begin() + end);
	}
	shadowIndexCount_ = static_cast<std::uint32_t>(shadowIndices.size());
	if (shadowIndexCount_ > 0u) {
		shadowIndexBuffer_.emplace(factory_->createBuffer(
			shadowIndexCount_ * static_cast<std::uint32_t>(sizeof(std::uint32_t)),
			Kld::BUFFER_USAGE_INDEX, shadowIndices.data()));
		shadowMeshView_.vertexBuffer = vertexBuffer_->id();
		shadowMeshView_.indexBuffer = shadowIndexBuffer_->id();
		shadowMeshView_.layout = &vertexData_->vertexLayout().descriptor();
		shadowMeshView_.vertexCount = vertexData_->vertexCount();
		shadowMeshView_.indexCount = shadowIndexCount_;
		shadowMeshView_.indexType = Kld::IndexType::Uint32;
	}

	// Populate SceneGraph with two leaf nodes per material slot: opaque [0..N) and translucent [N..2N).
	sceneGraph_.clearChildren();
	batchNodes_.clear();
	nodeToBatchSlot_.clear();
	hiZCandidateBounds_.clear();
	sunLight_ = std::make_shared<Lotte::Scene::SceneLight>(Lotte::Scene::SceneLight::Kind::Directional,
		"JklSun");
	sceneGraph_.addChild(sunLight_);

	levelMeshResource_ = std::make_shared<Lotte::Scene::SceneMeshResource>();
	levelMeshResource_->name = "JklLevelMesh";
	if (!allDrawList.indices.empty()) {
		vertexData_->openSubmesh();
		vertexData_->appendIndices(allDrawList.indices);
		vertexData_->closeSubmesh();
	}
	levelMeshResource_->mesh = vertexData_;

	const std::size_t materialSlotCount = map_.materials.size() + 1u;
	const std::size_t slotCount = materialSlotCount * 2u;
	std::vector<Elv::Util::Aabb> batchBounds(slotCount);
	for (const Lotte::Jkl::JklBatch& batch : allDrawList.batches) {
		const std::size_t matSlot = (batch.material >= 0
			&& static_cast<std::size_t>(batch.material) < map_.materials.size())
			? static_cast<std::size_t>(batch.material) : map_.materials.size();
		const std::size_t slot = matSlot + (batch.translucent ? materialSlotCount : 0u);
		const std::uint32_t end = std::min<std::uint32_t>(
			batch.firstIndex + batch.indexCount, static_cast<std::uint32_t>(allDrawList.indices.size()));
		for (std::uint32_t i = batch.firstIndex; i < end; ++i) {
			const std::uint32_t v = allDrawList.indices[i];
			std::array<float, 3> pos {};
			if (v < vertexData_->vertexCount()
					&& vertexData_->vertexChannel(v, Lotte::Gfx::VertexChannel::Position, pos) >= 3u) {
				batchBounds[slot].expandToInclude(glm::vec3(pos[0], pos[1], pos[2]));
			}
		}
	}
	batchNodes_.reserve(slotCount);
	hiZCandidateBounds_.reserve(slotCount);
	for (std::size_t slot = 0u; slot < slotCount; ++slot) {
		const std::size_t matSlot = slot % materialSlotCount;
		auto material = std::make_shared<Lotte::Scene::SceneMaterial>();
		material->name = matSlot < map_.materials.size()
			? map_.materials[matSlot].name : "JklFallback";
		material->description = std::make_shared<Lotte::Material::MaterialDescription>();
		auto node = std::make_shared<Lotte::Scene::SceneStaticMesh>(levelMeshResource_, material,
			material->name);
		node->setLocalBoundsOverride(batchBounds[slot]);
		node->setRanges({});
		node->setVisible(false);
		nodeToBatchSlot_[node->id()] = static_cast<std::uint32_t>(slot);
		sceneGraph_.addChild(node);
		batchNodes_.push_back(std::move(node));
		hiZCandidateBounds_.push_back(batchBounds[slot]);
	}
	Lotte::Scene::updateScene(sceneGraph_, Lotte::Scene::SceneUpdateContext {});
	hiZConsumer_ = std::make_unique<Lotte::Gfx::HiZOcclusionConsumer>(
		Lotte::Gfx::HiZOcclusionConsumer::create(*factory_,
			static_cast<std::uint32_t>(std::max<std::size_t>(slotCount, 64u)), 64u, 2u));
	previousOcclusionPoseValid_ = false;
}

Elv::Util::Frustum JklScene::toLevelSpace(const Elv::Util::Frustum& worldFrustum) noexcept
{
	Elv::Util::Frustum result;
	for (std::size_t side = 0; side < worldFrustum.planes.size(); ++side) {
		const Elv::Util::Plane& plane = worldFrustum.planes[side];
		result.planes[side] = Elv::Util::Plane { fromEngine(plane.normal), plane.offset };
	}
	return result;
}

glm::vec3 JklScene::toLevelSpace(const glm::vec3& point) noexcept
{
	return fromEngine(point);
}

bool JklScene::isValid() const noexcept
{
	return pass_.isValid() && meshView_.isValid() && target_.isValid() && hdr_ && hdr_->isValid()
		&& (!deferredEnabled_ || (deferredPass_ && deferredPass_->isValid()));
}

glm::uvec2 JklScene::size() const noexcept
{
	return glm::uvec2(target_.width(), target_.height());
}

void JklScene::resize(glm::uvec2 targetSize)
{
	if (targetSize.x == 0 || targetSize.y == 0 || factory_ == nullptr)
		return;
	Lotte::Gfx::RenderTargetDescription description = target_.description();
	description.width = static_cast<std::uint16_t>(targetSize.x);
	description.height = static_cast<std::uint16_t>(targetSize.y);
	target_ = Lotte::Gfx::RenderTarget::create(*factory_, description);
	createHdrChain(static_cast<std::uint16_t>(targetSize.x),
		static_cast<std::uint16_t>(targetSize.y));
	createDeferredResources(static_cast<std::uint16_t>(targetSize.x),
		static_cast<std::uint16_t>(targetSize.y));
	if (fancyWater_)
		fancyWater_->resize(static_cast<std::uint16_t>(targetSize.x),
			static_cast<std::uint16_t>(targetSize.y));
	if (hiZConsumer_)
		hiZConsumer_->clearVerdicts();
	previousOcclusionPoseValid_ = false;
	++revision_;
}

void JklScene::update(float deltaSeconds)
{
	if (fancyWater_)
		fancyWater_->update(deltaSeconds);
}

ScenePickResult JklScene::select(glm::fvec2 pixel, glm::fvec2 viewport)
{
	(void)pixel;
	(void)viewport;
	return ScenePickResult {};
}

void JklScene::clearSelection() noexcept
{
}

void JklScene::render()
{
	if (!isValid())
		return;

	Lotte::Gfx::Camera camera(factory_->conventions());
	const glm::fvec3 eye = camera_.position;
	camera.lookAt(eye, eye + camera_.forward(), camera_.up());
	const float aspect = float(target_.width()) / float(target_.height() > 0 ? target_.height() : 1);
	camera.setPerspective(camera_.fovY, aspect, kNearPlane, kFarPlane);
	const glm::mat4 canonicalViewProjection = camera.canonicalViewProjection();
	frame_.viewProjection = camera.viewProjection();
	frame_.cameraPosition = glm::fvec4(eye, 0.0f);
	grade_.grainFrame = animFrame_++;

	if (skyCube_.id() != 0) {
		pass_.setEnvironmentTexture(skyCube_.id());
		if (environmentIbl_ && iblPrefilter_) {
			pass_.setEnvironmentIbl(iblPrefilter_->irradianceTexture(),
				iblPrefilter_->prefilteredTexture(), iblPrefilter_->brdfLutTexture());
			frame_.environmentParameters = glm::fvec4(2.0f, environmentIntensity_, 0.0f,
				float(environmentMips_ - 1u));
		} else {
			frame_.environmentParameters = glm::fvec4(1.0f, environmentIntensity_, 6.0f, 9.0f);
		}
	} else {
		pass_.setEnvironmentTexture(0);
		pass_.setEnvironmentIbl(0, 0, 0);
		frame_.environmentParameters = glm::fvec4(0.0f, 1.0f, 6.0f, 9.0f);
	}

	Lotte::CommandBuffer& commands = factory_->commands();
	const bool drawShadows = shadowPass_.isValid() && cascadeShadowAtlas_.isValid()
		&& shadowMeshView_.isValid() && shadowIndexCount_ > 0u;
	frame_.shadowCascadeSplits = glm::fvec4(1.0e9f, 1.0e9f, 1.0f, 0.0f);
	if (drawShadows) {
		Lotte::Gfx::CascadeView cascadeView;
		cascadeView.view = camera.viewMatrix();
		cascadeView.fovYRadians = camera_.fovY;
		cascadeView.aspect = aspect;
		cascadeView.nearPlane = kNearPlane;
		cascadeView.farPlane = kCascadeFarPlane;
		Lotte::Gfx::CascadeSettings cascadeSettings;
		cascadeSettings.count = 3;
		cascadeSettings.resolution = cascadeShadowAtlas_.tileSize();
		cascadeSettings.radiusQuantum = 0.05f;
		const std::vector<Lotte::Gfx::Cascade> cascades =
			Lotte::Gfx::computeCascades(cascadeView, glm::vec3(frame_.lightDirection),
				cascadeSettings);
		for (std::size_t index = 0; index < shadowMaps_.size() && index < cascades.size(); ++index) {
			const Lotte::Gfx::Cascade& cascade = cascades[index];
			Lotte::Gfx::DirectionalShadowMapDescription shadow;
			Lotte::Gfx::applyShadowTier(shadow, Lotte::Gfx::ShadowQualityTier::Medium);
			shadow.resolution = cascadeSettings.resolution;
			shadow.lightDirection = glm::vec3(frame_.lightDirection);
			shadow.centre = cascade.lightSpaceOrigin;
			shadow.radius = 0.5f * cascade.texelWorldSize * float(cascadeSettings.resolution);
			shadow.distance = shadow.radius * 2.0f;
			shadow.nearPlane = 0.05f;
			shadow.farPlane = shadow.radius * 4.0f;
			shadow.normalBias = std::max(shadow.normalBias, cascade.texelWorldSize * 1.5f);
			shadowMaps_[index].configure(shadow);
			shadowMaps_[index].applyTo(frame_, static_cast<std::uint32_t>(index));
			if (index < 2)
				frame_.shadowCascadeSplits[index] = cascade.farDistance;
		}
		frame_.shadowCascadeSplits.z = float(cascades.size());
		frame_.shadowCascadeSplits.w = cascades.size() > 1 ? 0.1f : 0.0f;
		cascadeShadowAtlas_.applyTo(frame_);

		Kld::OpSetRasterizerState shadowRaster {};
		shadowRaster.cullMode = Kld::CullMode::NoCulling;
		shadowRaster.frontFace = factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise);
		shadowRaster.polygonMode = Kld::PolygonMode::Fill;
		commands.push({ Kld::Opcode::SetRasterizerState,
			{ .opSetRasterizerState = shadowRaster } });
		Kld::OpSetDepthStencilState shadowDepth {};
		shadowDepth.depthTestEnabled = true;
		shadowDepth.depthWriteEnabled = true;
		shadowDepth.depthCompare = Kld::CompareOp::LessOrEqual;
		shadowDepth.stencilTestEnabled = false;
		commands.push({ Kld::Opcode::SetDepthStencilState,
			{ .opSetDepthStencilState = shadowDepth } });
		Kld::OpSetBlendState shadowBlend {};
		shadowBlend.enabled = false;
		shadowBlend.srcColor = Kld::BlendFactor::One;
		shadowBlend.dstColor = Kld::BlendFactor::Zero;
		shadowBlend.colorOp = Kld::BlendOp::Add;
		shadowBlend.srcAlpha = Kld::BlendFactor::One;
		shadowBlend.dstAlpha = Kld::BlendFactor::Zero;
		shadowBlend.alphaOp = Kld::BlendOp::Add;
		shadowBlend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
		commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = shadowBlend } });

		const Lotte::Gfx::RenderTarget* cascadeAtlas = cascadeShadowAtlas_.target();
		if (cascadeAtlas != nullptr) {
			Lotte::Gfx::RenderPassOptions clearShadow;
			clearShadow.clearColor = true;
			clearShadow.clearDepth = true;
			{
				Lotte::Gfx::RenderPassScope clearPass =
					cascadeAtlas->beginPass(commands, clearShadow);
				(void)clearPass;
			}
			Lotte::Gfx::MeshDrawRange fullRange;
			fullRange.indexOffset = 0u;
			fullRange.indexCount = shadowIndexCount_;
			Lotte::Gfx::RenderPassOptions shadowOptions;
			shadowOptions.clearColor = false;
			shadowOptions.clearDepth = false;
			for (std::size_t cascade = 0; cascade < shadowMaps_.size()
					&& cascade < cascadeShadowAtlas_.cascadeCount(); ++cascade) {
				const Lotte::Gfx::PixelRect tile =
					cascadeShadowAtlas_.tile(static_cast<std::uint32_t>(cascade));
				shadowPass_.record(*cascadeAtlas, tile, shadowMaps_[cascade].lightViewProjection(),
					shadowMeshView_, fullRange, shadowOptions);
			}
		}
	} else {
		frame_.shadowParameters = glm::fvec4(0.0f);
	}

	Kld::OpSetDepthStencilState clearDepthState {};
	clearDepthState.depthTestEnabled = true;
	clearDepthState.depthWriteEnabled = true;
	clearDepthState.depthCompare = Kld::CompareOp::AlwaysPass;
	clearDepthState.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = clearDepthState } });
	{
		Lotte::Gfx::RenderPassOptions clearOptions;
		clearOptions.clearColor = true;
		clearOptions.clearDepth = true;
		Lotte::Gfx::RenderPassScope clearPass = hdr_->sceneTarget().beginPass(commands, clearOptions);
		(void)clearPass;
	}
	if (!deferredEnabled_ && skybox_.isValid() && skyCube_.id() != 0) {
		skybox_.prepare(glm::inverse(canonicalViewProjection));
		skybox_.record(hdr_->sceneTarget(), skyCube_.id());
	}

	culler_.cull(toLevelSpace(camera.frustum()), toLevelSpace(eye), drawList_);
	std::size_t recorded = 0u;
	if (!drawList_.indices.empty()) {
		indexBuffer_->update(0,
			static_cast<std::uint32_t>(drawList_.indices.size() * sizeof(std::uint32_t)),
			drawList_.indices.data());

		Kld::OpSetDepthStencilState depthState {};
		depthState.depthTestEnabled = true;
		depthState.depthWriteEnabled = true;
		depthState.depthCompare = Kld::CompareOp::LessOrEqual;
		depthState.stencilTestEnabled = false;
		depthState.front.failOp = Kld::StencilOp::Keep;
		depthState.front.passOp = Kld::StencilOp::Keep;
		depthState.front.depthFailOp = Kld::StencilOp::Keep;
		depthState.front.compareOp = Kld::CompareOp::AlwaysPass;
		depthState.front.compareMask = 0xFFu;
		depthState.front.writeMask = 0xFFu;
		depthState.back = depthState.front;
		commands.push({ Kld::Opcode::SetDepthStencilState,
			{ .opSetDepthStencilState = depthState } });

		Kld::OpSetBlendState blendState {};
		blendState.enabled = false;
		blendState.srcColor = Kld::BlendFactor::One;
		blendState.dstColor = Kld::BlendFactor::Zero;
		blendState.colorOp = Kld::BlendOp::Add;
		blendState.srcAlpha = Kld::BlendFactor::One;
		blendState.dstAlpha = Kld::BlendFactor::Zero;
		blendState.alphaOp = Kld::BlendOp::Add;
		blendState.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
		blendState.alphaToCoverage = false;
		blendState.logicalOpEnabled = false;
		commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blendState } });

		Kld::OpSetRasterizerState rasterState {};
		rasterState.cullMode = Kld::CullMode::NoCulling;
		rasterState.frontFace = factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise);
		rasterState.polygonMode = Kld::PolygonMode::Fill;
		commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = rasterState } });

		std::array<Kld::HandleId, 3> shadowAtlasHandles {};
		if (drawShadows)
			shadowAtlasHandles.fill(cascadeShadowAtlas_.depthImage());

		Lotte::Gfx::RenderPassOptions options;
		options.clearColor = false;
		options.clearDepth = false;
		const std::size_t materialSlotCount = map_.materials.size() + 1u;
		std::vector<std::vector<Lotte::Gfx::MeshDrawRange>> rangesPerSlot(batchNodes_.size());
		std::vector<std::uint32_t> waterIndices;
		for (const Lotte::Jkl::JklBatch& batch : drawList_.batches) {
			if (fancyWater_ && batch.water) {
				const std::size_t begin = batch.firstIndex;
				const std::size_t end = std::min<std::size_t>(
					begin + batch.indexCount, drawList_.indices.size());
				for (std::size_t idx = begin; idx < end; ++idx)
					waterIndices.push_back(drawList_.indices[idx]);
				continue;
			}
			const std::size_t matSlot = (batch.material >= 0
				&& static_cast<std::size_t>(batch.material) < map_.materials.size())
				? static_cast<std::size_t>(batch.material) : map_.materials.size();
			const std::size_t slot = matSlot + (batch.translucent ? materialSlotCount : 0u);
			if (slot < rangesPerSlot.size()) {
				Lotte::Gfx::MeshDrawRange range;
				range.indexOffset = batch.firstIndex;
				range.indexCount = batch.indexCount;
				rangesPerSlot[slot].push_back(range);
			}
		}
		for (std::size_t slot = 0u; slot < batchNodes_.size(); ++slot) {
			batchNodes_[slot]->setRanges(std::move(rangesPerSlot[slot]));
			batchNodes_[slot]->setVisible(!batchNodes_[slot]->ranges().empty());
		}
		Lotte::Scene::updateScene(sceneGraph_, Lotte::Scene::SceneUpdateContext {});
		const bool applyHiZ = hiZConsumer_ && hiZConsumer_->hasVerdicts()
			&& previousOcclusionPoseValid_
			&& glm::length(eye - previousOcclusionEye_) <= 0.5f
			&& glm::dot(camera_.forward(), previousOcclusionForward_) >= 0.995f;
		Lotte::Scene::SceneCullSettings cullSettings;
		cullSettings.frustumCulling = true;
		if (applyHiZ) {
			cullSettings.nodeOcclusion = [this](const Lotte::Scene::SceneNode& node) {
				const auto it = nodeToBatchSlot_.find(node.id());
				if (it == nodeToBatchSlot_.end())
					return Lotte::Gfx::OcclusionVerdict::Unknown;
				return hiZConsumer_->verdict(it->second);
			};
		}
		const Lotte::Scene::SceneDrawList sceneDraws =
			Lotte::Scene::cullScene(sceneGraph_, camera, cullSettings);
		std::vector<std::pair<std::size_t, Lotte::Gfx::MeshDrawRange>> opaqueDraws;
		std::vector<std::pair<std::size_t, Lotte::Gfx::MeshDrawRange>> translucentDraws;
		for (const Lotte::Scene::SceneDraw& draw : sceneDraws) {
			const auto it = nodeToBatchSlot_.find(draw.node);
			if (it == nodeToBatchSlot_.end())
				continue;
			const std::size_t slot = it->second;
			const std::size_t matSlot = slot % materialSlotCount;
			if (slot < materialSlotCount)
				opaqueDraws.emplace_back(matSlot, draw.range);
			else
				translucentDraws.emplace_back(matSlot, draw.range);
		}
		if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()) {
			std::vector<Lotte::Gfx::DeferredDraw> dDraws;
			dDraws.reserve(opaqueDraws.size());
			for (const auto& [matSlot, range] : opaqueDraws) {
				Lotte::Gfx::DeferredDraw dd;
				dd.mesh = meshView_;
				dd.range = range;
				dd.cull = Kld::CullMode::NoCulling;
				dd.surface.baseColour = surface_.baseColour;
				dd.surface.mrEmissive = glm::fvec4(0.0f, 0.82f, 1.0f, 1.0f);
				std::uint32_t dFlags = 0u;
				if (matSlot < batchTextures_.size()) {
					dd.baseColourTexture = batchTextures_[matSlot].handle;
					if (batchTextures_[matSlot].hasTransparency) {
						dFlags |= 2u;
						dd.surface.alphaCutoff.x = 0.5f;
					}
				}
				dd.surface.emissiveFlags = glm::fvec4(0.0f, 0.0f, 0.0f, float(dFlags));
				dDraws.push_back(dd);
				++recorded;
			}
			deferredPass_->recordGeometry(dDraws, camera, true);
			Lotte::Gfx::DeferredLightingSettings lSettings;
			lSettings.camera = camera;
			lSettings.sun.directional.direction = glm::vec3(frame_.lightDirection);
			lSettings.sun.directional.colour = glm::vec3(frame_.lightColour);
			lSettings.sun.ambient = glm::vec3(frame_.ambient);
			lSettings.shadows = Lotte::Gfx::DeferredShadowInputs::fromFrame(
				frame_,
				cascadeShadowAtlas_.isValid() ? cascadeShadowAtlas_.depthImage() : Kld::HandleId { 0 });
			lSettings.environment = Lotte::Gfx::DeferredEnvironmentInputs::fromFrame(
				frame_,
				skyCube_.id(),
				(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->irradianceTexture() : Kld::HandleId { 0 },
				(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->prefilteredTexture() : Kld::HandleId { 0 },
				(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->brdfLutTexture() : Kld::HandleId { 0 },
				skybox_.isValid() && skyCube_.id() != 0);
			lSettings.clearColor = glm::vec3(0.12f, 0.16f, 0.24f);
			deferredPass_->recordLighting(lSettings);
			deferredLitImage_ = deferredPass_->litImageHandle();
			if (deferredWboit_ && deferredWboit_->isValid() && deferredWboit_->hasEmit()
				&& !translucentDraws.empty()) {
				std::vector<Lotte::Gfx::WboitEmitDraw> emits;
				emits.reserve(translucentDraws.size());
				for (const auto& [matSlot, range] : translucentDraws) {
					Lotte::Gfx::WboitEmitDraw emit;
					emit.mesh = meshView_;
					emit.range = range;
					emit.surface = surface_;
					emit.surface.baseColour.a = 0.6f;
					emit.cull = Kld::CullMode::NoCulling;
					if (matSlot < batchTextures_.size()) {
						emit.baseColourTexture = batchTextures_[matSlot].handle;
						if (batchTextures_[matSlot].hasTransparency) {
							emit.surface.flags.y = Lotte::Material::SurfaceConstants::AlphaTestFlag;
							emit.surface.surfaceParameters.w = 0.05f;
						}
					}
					emits.push_back(emit);
					++recorded;
				}
				deferredWboit_->recordEmit(frame_, emits);
				deferredWboit_->record(deferredPass_->litImageHandle());
				deferredLitImage_ = deferredWboit_->resultImage();
			}
		} else {
			// Pass 1: opaque geometry and color-keyed alpha cutouts.
			for (const auto& [matSlot, range] : opaqueDraws) {
				Lotte::Gfx::MaterialTextureHandles textures;
				Lotte::Material::SurfaceConstants drawSurface = surface_;
				if (matSlot < batchTextures_.size()) {
					textures.baseColour = batchTextures_[matSlot].handle;
					if (batchTextures_[matSlot].hasTransparency) {
						drawSurface.flags.y = Lotte::Material::SurfaceConstants::AlphaTestFlag;
						drawSurface.surfaceParameters.w = 0.5f;
					}
				}
				pass_.record(hdr_->sceneTarget(), frame_, drawSurface, meshView_, range,
					shadowAtlasHandles, textures, options);
				++recorded;
			}
			// Pass 2: translucent surfaces (water, glass, barriers) without depth writes.
			if (!translucentDraws.empty()) {
				depthState.depthWriteEnabled = false;
				commands.push({ Kld::Opcode::SetDepthStencilState,
					{ .opSetDepthStencilState = depthState } });
				blendState.enabled = true;
				blendState.srcColor = Kld::BlendFactor::SrcAlpha;
				blendState.dstColor = Kld::BlendFactor::OneMinusSrcAlpha;
				blendState.colorOp = Kld::BlendOp::Add;
				blendState.srcAlpha = Kld::BlendFactor::One;
				blendState.dstAlpha = Kld::BlendFactor::OneMinusSrcAlpha;
				blendState.alphaOp = Kld::BlendOp::Add;
				commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blendState } });
				for (const auto& [matSlot, range] : translucentDraws) {
					Lotte::Gfx::MaterialTextureHandles textures;
					Lotte::Material::SurfaceConstants drawSurface = surface_;
					drawSurface.baseColour.a = 0.6f;
					if (matSlot < batchTextures_.size()) {
						textures.baseColour = batchTextures_[matSlot].handle;
						if (batchTextures_[matSlot].hasTransparency) {
							drawSurface.flags.y = Lotte::Material::SurfaceConstants::AlphaTestFlag;
							drawSurface.surfaceParameters.w = 0.05f;
						}
					}
					pass_.record(hdr_->sceneTarget(), frame_, drawSurface, meshView_, range,
						shadowAtlasHandles, textures, options);
					++recorded;
				}
			}
			if (fancyWater_ && waterIndices.size() >= 3u) {
				fancyWater_->record(*hdr_, frame_, canonicalViewProjection,
					waterPositions_, waterIndices, skyCube_.id(),
					shadowAtlasHandles[0], shadowAtlasHandles[1], shadowAtlasHandles[2]);
				++recorded;
			}
		}
	}
	if (hiZConsumer_ && hiZConsumer_->isValid() && !hiZCandidateBounds_.empty()
			&& hdr_->depthHierarchyFarthestImage() != 0u) {
		hdr_->recordDepthHierarchy(hdr_->sceneTarget().depthImage().id());
		hiZConsumer_->recordHierarchy(commands, canonicalViewProjection,
			hdr_->depthHierarchyFarthestImage(), hdr_->sceneTarget().width(),
			hdr_->sceneTarget().height(), hdr_->depthHierarchyLevels(),
			hiZCandidateBounds_, Lotte::Gfx::DepthPolarity::ZeroIsNear,
			Elv::Util::ClipDepthRange::ZeroToOne, !factory_->conventions().yDown());
	}
	previousOcclusionEye_ = eye;
	previousOcclusionForward_ = camera_.forward();
	previousOcclusionPoseValid_ = true;

	Kld::OpSetRasterizerState postRaster {};
	postRaster.cullMode = Kld::CullMode::NoCulling;
	postRaster.frontFace = factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise);
	postRaster.polygonMode = Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = postRaster } });
	Kld::OpSetDepthStencilState depthOff {};
	depthOff.depthTestEnabled = false;
	depthOff.depthWriteEnabled = false;
	depthOff.depthCompare = Kld::CompareOp::AlwaysPass;
	depthOff.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = depthOff } });
	Kld::OpSetBlendState opaquePost {};
	opaquePost.enabled = false;
	opaquePost.srcColor = Kld::BlendFactor::One;
	opaquePost.dstColor = Kld::BlendFactor::Zero;
	opaquePost.colorOp = Kld::BlendOp::Add;
	opaquePost.srcAlpha = Kld::BlendFactor::One;
	opaquePost.dstAlpha = Kld::BlendFactor::Zero;
	opaquePost.alphaOp = Kld::BlendOp::Add;
	opaquePost.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	opaquePost.alphaToCoverage = false;
	opaquePost.logicalOpEnabled = false;
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = opaquePost } });

	if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()) {
		if (drawList_.indices.empty()) {
			deferredPass_->recordGeometry({}, camera, true);
			Lotte::Gfx::DeferredLightingSettings lSettings;
			lSettings.camera = camera;
			lSettings.environment = Lotte::Gfx::DeferredEnvironmentInputs::fromFrame(
				frame_,
				skyCube_.id(),
				(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->irradianceTexture() : Kld::HandleId { 0 },
				(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->prefilteredTexture() : Kld::HandleId { 0 },
				(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->brdfLutTexture() : Kld::HandleId { 0 },
				skybox_.isValid() && skyCube_.id() != 0);
			lSettings.clearColor = glm::vec3(0.12f, 0.16f, 0.24f);
			deferredPass_->recordLighting(lSettings);
			deferredLitImage_ = deferredPass_->litImageHandle();
		}
		Lotte::Gfx::HdrSceneInputs inputs;
		inputs.colour = deferredLitImage_ != 0u ? deferredLitImage_ : deferredPass_->litImageHandle();
		inputs.depth = deferredPass_->depthImageHandle();
		inputs.normal = deferredPass_->gbuffer().colorImage(1).id();
		inputs.ambient = deferredPass_->ambientImageHandle();
		hdr_->resolveWithInputs(inputs, grade_, target_, 0, glm::inverse(canonicalViewProjection),
			glm::vec3(frame_.cameraPosition), previousCanonicalViewProjection_, 0, 0.0f);
	} else {
		hdr_->resolve(grade_, target_, 0, glm::inverse(canonicalViewProjection),
			glm::vec3(frame_.cameraPosition), previousCanonicalViewProjection_, 0, 0.0f);
	}
	previousCanonicalViewProjection_ = canonicalViewProjection;

	triangles_ = static_cast<std::uint32_t>(drawList_.indices.size() / 3u);
	drawCount_ = recorded;
	++revision_;
}

} // namespace Sandbox
