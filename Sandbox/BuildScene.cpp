/**
 * @file BuildScene.cpp
 * @brief Build Engine `.MAP` v7 2.5D sector-portal scene: upload once, portal-cull per frame,
 *        and render through the shared skybox, IBL, cascaded-shadow and HDR post-processing
 *        pipeline.
 */
#include "BuildScene.hpp"
#include "Log.hpp"
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteImageDecode.hpp>
#include <Lotte/GFX/LteKaldiContext.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace Sandbox {

namespace {

constexpr float kNearPlane = 0.1f;
constexpr float kFarPlane = 600.0f;
constexpr float kCascadeFarPlane = 240.0f;

Lotte::Gfx::VertexLayout buildLayout()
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

std::string stemOf(const std::string& path)
{
	std::string stem = path;
	const std::size_t slash = stem.find_last_of('/');
	if (slash != std::string::npos)
		stem.erase(0, slash + 1);
	const std::size_t dot = stem.find_last_of('.');
	if (dot != std::string::npos)
		stem.erase(dot);
	return stem;
}

std::string toLowerAscii(std::string_view s)
{
	std::string out(s.size(), '\0');
	for (std::size_t i = 0; i < s.size(); ++i)
		out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
	return out;
}

} // namespace

BuildScene::BuildScene() = default;
BuildScene::~BuildScene() = default;

std::unique_ptr<BuildScene> BuildScene::create(Lotte::Gfx::KaldiContext& context,
		Elv::Io::System& io, const std::string& mapPath, const std::string& grpRoot,
		std::uint16_t width, std::uint16_t height, bool fancyWater, bool deferred)
{
	auto view = std::unique_ptr<BuildScene>(new BuildScene());
	view->deferredEnabled_ = deferred;
	view->context_ = &context;
	view->factory_ = &context.resources();

	std::vector<std::byte> mapBytes;
	try {
		Elv::Io::uDevice file = io.openUnique(mapPath.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid()) {
			view->error_ = "Build: " + mapPath + " is not mounted";
			return view;
		}
		mapBytes = file->readAllAsVector<std::byte>();
	} catch (const std::exception& exception) {
		view->error_ = std::string("Build: cannot read ") + mapPath + ": " + exception.what();
		return view;
	}
	view->map_ = Lotte::Build::BuildMap::parse(mapBytes, stemOf(mapPath));
	if (!view->map_.isValid()) {
		view->error_ = "Build: " + view->map_.error;
		return view;
	}

	// Load `PALETTE.DAT` and all `.ART` tile packs from the mounted `.GRP` root.
	std::string rootDir = grpRoot;
	while (!rootDir.empty() && rootDir.back() == '/')
		rootDir.pop_back();
	std::vector<std::string> files;
	if (io.isDirectory(rootDir.c_str())) {
		io.enumerate(rootDir.c_str(), false, [&files](const char* name) {
			files.emplace_back(name);
		});
		std::sort(files.begin(), files.end());
	}

	Lotte::Build::BuildPalette palette;
	bool hasPalette = false;
	for (const std::string& file : files) {
		if (toLowerAscii(file) == "palette.dat") {
			try {
				Elv::Io::uDevice dev = io.openUnique((rootDir + "/" + file).c_str(), Elv::Io::Mode::READ);
				if (dev && dev->isValid()) {
					const std::vector<std::byte> raw = dev->readAllAsVector<std::byte>();
					palette = Lotte::Build::BuildPalette::parse(raw);
					hasPalette = palette.isValid();
				}
			} catch (const std::exception&) {
			}
			break;
		}
	}

	Lotte::Build::BuildArtBank artBank;
	if (hasPalette) {
		for (const std::string& file : files) {
			const std::string lower = toLowerAscii(file);
			if (lower.size() < 4u || lower.substr(lower.size() - 4u) != ".art")
				continue;
			try {
				Elv::Io::uDevice dev = io.openUnique((rootDir + "/" + file).c_str(), Elv::Io::Mode::READ);
				if (dev && dev->isValid()) {
					const std::vector<std::byte> raw = dev->readAllAsVector<std::byte>();
					artBank.loadArt(raw, palette);
				}
			} catch (const std::exception&) {
			}
		}
	}

	if (!view->culler_.build(view->map_, hasPalette ? &artBank : nullptr)) {
		view->error_ = "Build: " + view->culler_.error();
		return view;
	}

	// Upload only the tiles referenced by this level's sectors and walls.
	std::unordered_set<std::uint32_t> usedPics;
	for (const Lotte::Build::BuildSector& sec : view->map_.sectors) {
		if (sec.floorPicnum >= 0)
			usedPics.insert(static_cast<std::uint32_t>(sec.floorPicnum));
		if (sec.ceilingPicnum >= 0)
			usedPics.insert(static_cast<std::uint32_t>(sec.ceilingPicnum));
	}
	for (const Lotte::Build::BuildWall& wall : view->map_.walls) {
		if (wall.picnum >= 0)
			usedPics.insert(static_cast<std::uint32_t>(wall.picnum));
	}
	for (const std::uint32_t pic : usedPics) {
		const Lotte::Build::BuildTile* tile = artBank.find(pic);
		if (tile == nullptr)
			continue;
		try {
			auto decoded = std::make_shared<Euph::Media::Image::DecodeTarget>(
				Euph::Media::Image::fromImageToDecodeTarget(tile->image));
			TileTexture entry;
			entry.texture.emplace(view->factory_->createTexture2D(decoded));
			entry.handle = entry.texture->id();
			view->tileTextures_.emplace(pic, std::move(entry));
		} catch (const std::exception&) {
		}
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
		view->error_ = "Build: display target could not be created";
		return view;
	}

	view->createHdrChain(width, height);
	if (!view->hdr_ || !view->hdr_->isValid()) {
		view->error_ = "Build: HDR chain could not be created";
		return view;
	}
	view->createDeferredResources(width, height);
	if (view->deferredEnabled_ && (!view->deferredPass_ || !view->deferredPass_->isValid())) {
		view->error_ = "Build: deferred pass could not be created";
		return view;
	}
	view->grade_.exposure = 1.0f;
	view->grade_.toneMap = Lotte::Gfx::ToneMap::Aces;
	view->grade_.outputSrgb = true;
	view->grade_.lutEnabled = false;
	view->grade_.grain = 0.015f;
	view->grade_.ditherDepth = tenBit ? Lotte::Gfx::DitherDepth::TenBit
									  : Lotte::Gfx::DitherDepth::EightBit;

	const Lotte::Gfx::VertexLayout layout = buildLayout();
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

	// Place camera at Build start pose (Build angle 0 = +X, 512 = +Y/South; engine yaw 0 = -Z).
	view->camera_.position = Lotte::Build::buildToEngine(
		float(view->map_.startX), float(view->map_.startY), float(view->map_.startZ));
	const float buildAngleRad = float(view->map_.startAngle) * (2.0f * 3.14159265f / 2048.0f);
	view->camera_.yaw = glm::radians(90.0f) + buildAngleRad;
	view->camera_.pitch = 0.0f;

	view->frame_.lightDirection = glm::normalize(glm::fvec4(-0.45f, 0.80f, -0.35f, 0.0f));
	view->frame_.lightColour = glm::fvec4(4.0f, 3.85f, 3.55f, 0.0f);
	view->frame_.ambient = glm::fvec4(0.05f, 0.06f, 0.08f, 0.65f);
	view->frame_.fogParameters = glm::fvec4(0.68f, 0.73f, 0.82f, 0.002f);
	view->frame_.shadowParameters = glm::fvec4(0.0f);

	view->surface_.baseColour = glm::fvec4(1.0f);
	view->surface_.surfaceParameters = glm::fvec4(0.0f, 0.82f, 1.0f, 0.0f);
	view->surface_.flags = glm::uvec4(0u, 0u, 0u, Lotte::Material::SurfaceConstants::HdrOutputFlag);

	Sandbox::log("Build: %s, %zu sectors, %zu walls, %zu portals, %zu tiles uploaded",
			stemOf(mapPath).c_str(), view->map_.sectors.size(), view->map_.walls.size(),
			view->culler_.portalCount(), view->tileTextures_.size());
	if (fancyWater) {
		FancyWaterConfig wc;
		wc.unitsPerMeter = 1.0f;
		wc.patchSize = 32.0f;
		wc.displacementScale = 0.35f;
		wc.displacementFadeDistance = 200.0f;
		wc.tessMinEdgeLength = 0.5f;
		wc.tessDistanceScale = 0.06f;
		wc.tessMaxFactor = 16.0f;
		view->fancyWater_ = FancyWaterOverlay::create(*view->factory_, width, height, wc);
		if (view->fancyWater_ && view->fancyWater_->isValid()) {
			view->waterPositions_.reserve(view->culler_.vertices().size());
			for (const Lotte::Build::BuildVertex& v : view->culler_.vertices())
				view->waterPositions_.push_back(v.position);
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

void BuildScene::createHdrChain(std::uint16_t width, std::uint16_t height)
{
	Lotte::Gfx::HdrChainDescription hdrDescription;
	hdrDescription.width = width;
	hdrDescription.height = height;
	hdrDescription.outputFormat = outputFormat_;
	hdrDescription.antialias = Lotte::Gfx::AntialiasMode::Fxaa;
	hdrDescription.aoEnabled = true;
	hdrDescription.depthHierarchyEnabled = true;
	hdrDescription.ao.radius = 180.0f;
	hdrDescription.ao.intensity = 2.0f;
	hdrDescription.ao.worldRadius = 1.5f;
	hdrDescription.ao.bias = 0.015f;
	hdrDescription.ao.sampleCount = 24;
	if (hdr_)
		hdrDescription.screenSpaceDisplacement = hdr_->screenSpaceDisplacement();
	hdr_ = std::make_unique<Lotte::Gfx::HdrChain>(
		Lotte::Gfx::HdrChain::create(*factory_, hdrDescription));
}

void BuildScene::createDeferredResources(std::uint16_t width, std::uint16_t height)
{
	deferredPass_.reset();
	if (!deferredEnabled_ || factory_ == nullptr || width == 0 || height == 0)
		return;
	deferredPass_ = std::make_unique<Lotte::Gfx::DeferredPass>(
		Lotte::Gfx::DeferredPass::create(*factory_, width, height));
}

void BuildScene::loadSkybox(Elv::Io::System& io)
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

void BuildScene::recordEnvironmentIbl()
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

void BuildScene::buildVertexBuffer()
{
	vertexData_ = std::make_shared<Lotte::Gfx::MeshData>(buildLayout());
	for (const Lotte::Build::BuildVertex& vertex : culler_.vertices()) {
		const std::uint32_t index = vertexData_->pushVertex();
		const float p[3] { vertex.position.x, vertex.position.y, vertex.position.z };
		const float n[3] { vertex.normal.x, vertex.normal.y, vertex.normal.z };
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

	Lotte::Build::BuildDrawList allDrawList;
	const bool prevPortals = culler_.portalCullingEnabled();
	culler_.setPortalCullingEnabled(false);
	culler_.cull(Elv::Util::Frustum {}, glm::vec3(0.0f), allDrawList);
	culler_.setPortalCullingEnabled(prevPortals);
	shadowIndexCount_ = static_cast<std::uint32_t>(allDrawList.indices.size());
	if (shadowIndexCount_ > 0u) {
		shadowIndexBuffer_.emplace(factory_->createBuffer(
			shadowIndexCount_ * static_cast<std::uint32_t>(sizeof(std::uint32_t)),
			Kld::BUFFER_USAGE_INDEX, allDrawList.indices.data()));
		shadowMeshView_.vertexBuffer = vertexBuffer_->id();
		shadowMeshView_.indexBuffer = shadowIndexBuffer_->id();
		shadowMeshView_.layout = &vertexData_->vertexLayout().descriptor();
		shadowMeshView_.vertexCount = vertexData_->vertexCount();
		shadowMeshView_.indexCount = shadowIndexCount_;
		shadowMeshView_.indexType = Kld::IndexType::Uint32;
	}

	// Populate SceneGraph with one leaf node per distinct picnum carrying tight static bounds.
	sceneGraph_.clearChildren();
	batchNodes_.clear();
	picnumToSlot_.clear();
	nodeToPicnum_.clear();
	nodeToSlot_.clear();
	hiZCandidateBounds_.clear();
	sunLight_ = std::make_shared<Lotte::Scene::SceneLight>(Lotte::Scene::SceneLight::Kind::Directional,
		"BuildSun");
	sceneGraph_.addChild(sunLight_);

	levelMeshResource_ = std::make_shared<Lotte::Scene::SceneMeshResource>();
	levelMeshResource_->name = "BuildLevelMesh";
	if (!allDrawList.indices.empty()) {
		vertexData_->openSubmesh();
		vertexData_->appendIndices(allDrawList.indices);
		vertexData_->closeSubmesh();
	}
	levelMeshResource_->mesh = vertexData_;

	std::vector<std::uint32_t> picnums;
	for (const Lotte::Build::BuildBatch& batch : allDrawList.batches) {
		auto [it, inserted] = picnumToSlot_.emplace(batch.picnum, static_cast<std::uint32_t>(picnums.size()));
		if (inserted) {
			picnums.push_back(batch.picnum);
			hiZCandidateBounds_.emplace_back();
		}
		const std::uint32_t slot = it->second;
		const std::uint32_t end = std::min<std::uint32_t>(
			batch.firstIndex + batch.indexCount, static_cast<std::uint32_t>(allDrawList.indices.size()));
		for (std::uint32_t i = batch.firstIndex; i < end; ++i) {
			const std::uint32_t v = allDrawList.indices[i];
			std::array<float, 3> pos {};
			if (v < vertexData_->vertexCount()
					&& vertexData_->vertexChannel(v, Lotte::Gfx::VertexChannel::Position, pos) >= 3u) {
				hiZCandidateBounds_[slot].expandToInclude(glm::vec3(pos[0], pos[1], pos[2]));
			}
		}
	}

	batchNodes_.reserve(picnums.size());
	for (std::size_t slot = 0u; slot < picnums.size(); ++slot) {
		auto material = std::make_shared<Lotte::Scene::SceneMaterial>();
		material->name = "BuildPic" + std::to_string(picnums[slot]);
		material->description = std::make_shared<Lotte::Material::MaterialDescription>();
		auto node = std::make_shared<Lotte::Scene::SceneStaticMesh>(levelMeshResource_, material,
			material->name);
		node->setLocalBoundsOverride(hiZCandidateBounds_[slot]);
		node->setRanges({});
		node->setVisible(false);
		nodeToPicnum_[node->id()] = picnums[slot];
		nodeToSlot_[node->id()] = static_cast<std::uint32_t>(slot);
		sceneGraph_.addChild(node);
		batchNodes_.push_back(std::move(node));
	}
	Lotte::Scene::updateScene(sceneGraph_, Lotte::Scene::SceneUpdateContext {});
	hiZConsumer_ = std::make_unique<Lotte::Gfx::HiZOcclusionConsumer>(
		Lotte::Gfx::HiZOcclusionConsumer::create(*factory_,
			static_cast<std::uint32_t>(std::max<std::size_t>(picnums.size(), 64u)), 64u, 2u));
	previousOcclusionPoseValid_ = false;
}

bool BuildScene::isValid() const noexcept
{
	return pass_.isValid() && meshView_.isValid() && target_.isValid() && hdr_ && hdr_->isValid()
		&& (!deferredEnabled_ || (deferredPass_ && deferredPass_->isValid()));
}

glm::uvec2 BuildScene::size() const noexcept
{
	return glm::uvec2(target_.width(), target_.height());
}

void BuildScene::resize(glm::uvec2 targetSize)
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

void BuildScene::update(float deltaSeconds)
{
	if (fancyWater_)
		fancyWater_->update(deltaSeconds);
}

ScenePickResult BuildScene::select(glm::fvec2 pixel, glm::fvec2 viewport)
{
	(void)pixel;
	(void)viewport;
	return ScenePickResult {};
}

void BuildScene::clearSelection() noexcept
{
}

void BuildScene::render()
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
			shadow.nearPlane = 0.1f;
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

	culler_.cull(camera.frustum(), eye, drawList_);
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
		std::vector<std::vector<Lotte::Gfx::MeshDrawRange>> rangesPerSlot(batchNodes_.size());
		std::vector<std::uint32_t> waterIndices;
		for (const Lotte::Build::BuildBatch& batch : drawList_.batches) {
			if (fancyWater_ && batch.water) {
				const std::size_t begin = batch.firstIndex;
				const std::size_t end = std::min<std::size_t>(
					begin + batch.indexCount, drawList_.indices.size());
				for (std::size_t idx = begin; idx < end; ++idx)
					waterIndices.push_back(drawList_.indices[idx]);
				continue;
			}
			const auto slotIt = picnumToSlot_.find(batch.picnum);
			if (slotIt != picnumToSlot_.end() && slotIt->second < rangesPerSlot.size()) {
				Lotte::Gfx::MeshDrawRange range;
				range.indexOffset = batch.firstIndex;
				range.indexCount = batch.indexCount;
				rangesPerSlot[slotIt->second].push_back(range);
			}
		}
		for (std::size_t slot = 0u; slot < batchNodes_.size(); ++slot) {
			batchNodes_[slot]->setRanges(std::move(rangesPerSlot[slot]));
			batchNodes_[slot]->setVisible(!batchNodes_[slot]->ranges().empty());
		}
		Lotte::Scene::updateScene(sceneGraph_, Lotte::Scene::SceneUpdateContext {});
		const bool applyHiZ = hiZConsumer_ && hiZConsumer_->hasVerdicts()
			&& previousOcclusionPoseValid_
			&& glm::length(eye - previousOcclusionEye_) <= 1.0f
			&& glm::dot(camera_.forward(), previousOcclusionForward_) >= 0.995f;
		Lotte::Scene::SceneCullSettings cullSettings;
		cullSettings.frustumCulling = true;
		if (applyHiZ) {
			cullSettings.nodeOcclusion = [this](const Lotte::Scene::SceneNode& node) {
				const auto it = nodeToSlot_.find(node.id());
				if (it == nodeToSlot_.end())
					return Lotte::Gfx::OcclusionVerdict::Unknown;
				return hiZConsumer_->verdict(it->second);
			};
		}
		const Lotte::Scene::SceneDrawList sceneDraws =
			Lotte::Scene::cullScene(sceneGraph_, camera, cullSettings);
		if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()) {
			std::vector<Lotte::Gfx::DeferredDraw> dDraws;
			dDraws.reserve(sceneDraws.size());
			for (const Lotte::Scene::SceneDraw& draw : sceneDraws) {
				Lotte::Gfx::DeferredDraw dd;
				dd.mesh = meshView_;
				dd.range = draw.range;
				dd.cull = Kld::CullMode::NoCulling;
				dd.surface.baseColour = surface_.baseColour;
				dd.surface.mrEmissive = glm::fvec4(0.0f, 0.82f, 1.0f, 1.0f);
				if (const auto picIt = nodeToPicnum_.find(draw.node); picIt != nodeToPicnum_.end()) {
					if (const auto texIt = tileTextures_.find(picIt->second); texIt != tileTextures_.end())
						dd.baseColourTexture = texIt->second.handle;
				}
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
		} else {
			for (const Lotte::Scene::SceneDraw& draw : sceneDraws) {
				Lotte::Gfx::MaterialTextureHandles textures;
				if (const auto picIt = nodeToPicnum_.find(draw.node); picIt != nodeToPicnum_.end()) {
					if (const auto texIt = tileTextures_.find(picIt->second); texIt != tileTextures_.end())
						textures.baseColour = texIt->second.handle;
				}
				pass_.record(hdr_->sceneTarget(), frame_, surface_, meshView_, draw.range,
					shadowAtlasHandles, textures, options);
				++recorded;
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
		}
		Lotte::Gfx::HdrSceneInputs inputs;
		inputs.colour = deferredPass_->litImageHandle();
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
