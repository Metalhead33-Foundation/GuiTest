/**
 * @file DaggerfallScene.cpp
 * @brief Streaming 2D cell-grid scene over Daggerfall's `WOODS.WLD` Iliac Bay continent,
 *        backed by `Euph::Asset::ResourceRegistry`, `ResidencyManager`, and
 *        `Lotte::Asset::GpuAssetStreamer`.
 */
#include "DaggerfallScene.hpp"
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

constexpr float kNearPlane = 0.5f;
constexpr float kFarPlane = 1200.0f;
constexpr float kCascadeFarPlane = 450.0f;

/// @brief Starting map pixel outside Privateer's Hold in the Daggerfall region (hilly countryside,
///        elevations 2..37 across 102/121 surrounding land cells).
constexpr std::int32_t kStartMapX = 109;
constexpr std::int32_t kStartMapZ = 158;

/// @brief Reserved high Kaldi handle base for DaggerfallScene's `GpuAssetStreamer` so handles
///        never collide with the factory's low IDs or `GltfSceneView`'s 10000 range.
constexpr Kld::HandleId kDaggerfallHandleBase = 20000u;

Lotte::Gfx::VertexLayout terrainLayout()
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

std::uint64_t deviceSize(Elv::Io::Device& device)
{
	device.seek(0, Elv::Io::SeekOrigin::END);
	const long end = device.tell();
	device.seek(0, Elv::Io::SeekOrigin::SET);
	return end > 0 ? static_cast<std::uint64_t>(end) : 0u;
}

/// @brief Advances a newly created registry entry through the legal state machine to `Resident`.
void markCpuResident(Euph::Asset::ResourceRegistry& registry, Euph::Asset::AssetId id)
{
	registry.setState(id, Euph::Asset::ResidencyState::Requested);
	registry.setState(id, Euph::Asset::ResidencyState::LoadingIO);
	registry.setState(id, Euph::Asset::ResidencyState::Decoding);
	registry.setState(id, Euph::Asset::ResidencyState::Resident);
}

} // namespace

DaggerfallScene::DaggerfallScene()
	: residency_(cpuRegistry_)
	, gpuStreamer_(cpuRegistry_, kDaggerfallHandleBase)
{
}

DaggerfallScene::~DaggerfallScene()
{
	if (context_ == nullptr || context_->device() == nullptr)
		return;
	gpuStreamer_.requestDestroyAll();
	Lotte::Asset::GpuCommandBatch batch = gpuStreamer_.recordEvictions();
	if (batch.empty())
		return;
	batch.commands->getCommandBuffer().swapBuffers();
	const Kld::HalStatus status = batch.commands->submit(*context_->device());
	if (status.ok())
		gpuStreamer_.commitEvictions(batch);
}

std::unique_ptr<DaggerfallScene> DaggerfallScene::create(Lotte::Gfx::KaldiContext& context,
		Elv::Io::System& io, const std::string& arena2Root,
		std::uint16_t width, std::uint16_t height, bool fancyWater, bool deferred)
{
	auto view = std::unique_ptr<DaggerfallScene>(new DaggerfallScene());
	view->deferredEnabled_ = deferred;
	view->context_ = &context;
	view->factory_ = &context.resources();
	view->layout_ = terrainLayout();

	// Configure explicit CPU & GPU streaming budgets on the engine's asset runtime.
	view->residency_.setBudget(Euph::Asset::BudgetKind::CpuBytes, 64ull << 20);
	view->gpuStreamer_.setBudget(128ull << 20);

	const std::string woodsPath = arena2Root + "WOODS.WLD";
	try {
		view->woodsDevice_ = io.openUnique(woodsPath.c_str(), Elv::Io::Mode::READ);
		if (!view->woodsDevice_ || !view->woodsDevice_->isValid()) {
			view->error_ = "Daggerfall: " + woodsPath + " is not mounted";
			return view;
		}
		const std::uint64_t size = deviceSize(*view->woodsDevice_);
		if (!view->woods_.open(*view->woodsDevice_, size)) {
			view->error_ = "Daggerfall: " + view->woods_.error();
			return view;
		}
	} catch (const std::exception& exception) {
		view->error_ = std::string("Daggerfall: cannot open WOODS.WLD: ") + exception.what();
		return view;
	}

	Lotte::Daggerfall::DaggerfallGridConfig gridCfg;
	gridCfg.cellSize = 64.0f;
	gridCfg.subdivisions = 16u;
	gridCfg.loadRadius = 5;
	gridCfg.evictRadius = 7;
	view->grid_.configure(view->woods_, gridCfg);

	const std::vector<std::uint32_t>& indices = view->grid_.sharedIndices();
	view->sharedIndexCount_ = static_cast<std::uint32_t>(indices.size());
	view->sharedIndexBuffer_.emplace(view->factory_->createBuffer(
		view->sharedIndexCount_ * static_cast<std::uint32_t>(sizeof(std::uint32_t)),
		Kld::BUFFER_USAGE_INDEX, indices.data()));

	// Decode PAL.PAL + TEXTURE.302 records 0..3 (water, dirt, grass, stone) and stream them
	// through EuphAssetRuntime + GpuAssetStreamer.
	try {
		Elv::Io::uDevice palDev = io.openUnique((arena2Root + "PAL.PAL").c_str(), Elv::Io::Mode::READ);
		Elv::Io::uDevice texDev = io.openUnique((arena2Root + "TEXTURE.302").c_str(), Elv::Io::Mode::READ);
		if (palDev && palDev->isValid() && texDev && texDev->isValid()) {
			const auto palBytes = palDev->readAllAsVector<std::byte>();
			const auto texBytes = texDev->readAllAsVector<std::byte>();
			const Lotte::Daggerfall::DaggerfallPalette pal =
				Lotte::Daggerfall::DaggerfallPalette::parse(palBytes);
			if (pal.isValid()) {
				for (std::uint16_t rec = 0u; rec < 4u; ++rec) {
					const Lotte::Daggerfall::DaggerfallTextureImage tile =
						Lotte::Daggerfall::DaggerfallTextureImage::decodeRecord(texBytes, rec, pal);
					if (!tile.isValid())
						continue;
					auto decoded = std::make_shared<Euph::Media::Image::DecodeTarget>(
						Euph::Media::Image::fromImageToDecodeTarget(tile.image));
					const Euph::Asset::AssetId texId = view->nextAssetId_++;
					view->cpuRegistry_.create(Euph::Asset::ResourceKind::Image, texId);
					view->cpuRegistry_.setPayload(texId, Lotte::Asset::makeDecodeTargetPayload(decoded));
					markCpuResident(view->cpuRegistry_, texId);
					view->gpuStreamer_.requestTexture(texId,
						Lotte::Asset::TextureUploadOptions { 6, true },
						Euph::Asset::StreamPriority { 10 });
					view->gpuStreamer_.pin(texId);
					view->terrainTextureAssetIds_[rec] = texId;
				}
			}
		}
	} catch (const std::exception&) {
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
		view->error_ = "Daggerfall: display target could not be created";
		return view;
	}

	view->createHdrChain(width, height);
	if (!view->hdr_ || !view->hdr_->isValid()) {
		view->error_ = "Daggerfall: HDR chain could not be created";
		return view;
	}
	view->createDeferredResources(width, height);
	if (view->deferredEnabled_ && (!view->deferredPass_ || !view->deferredPass_->isValid())) {
		view->error_ = "Daggerfall: deferred pass could not be created";
		return view;
	}
	view->grade_.exposure = 1.0f;
	view->grade_.toneMap = Lotte::Gfx::ToneMap::Aces;
	view->grade_.outputSrgb = true;
	view->grade_.lutEnabled = false;
	view->grade_.grain = 0.012f;
	view->grade_.ditherDepth = tenBit ? Lotte::Gfx::DitherDepth::TenBit
									  : Lotte::Gfx::DitherDepth::EightBit;

	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	const std::span<const Kld::AttributeDescriptor> attributes = view->layout_.attributes();
	const Lotte::Gfx::Pipeline pipeline(
		{ Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
			Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
		view->layout_.stride());
	view->pass_ = Lotte::Gfx::ForwardPass::create(*view->factory_, pipeline);
	view->pass_.setMaterialSurface(
		Lotte::Gfx::materialSurfaceUniforms(Lotte::Material::MaterialDescription {}));

	const Lotte::Gfx::EmbeddedShader& shadowVertex = Lotte::Gfx::embeddedShader("shadow.vert");
	const Lotte::Gfx::EmbeddedShader& shadowFragment = Lotte::Gfx::embeddedShader("shadow.frag");
	const Lotte::Gfx::Pipeline shadowPipeline(
		{ Lotte::Gfx::ShaderBinary(shadowVertex.stage, shadowVertex.wordSpan()),
			Lotte::Gfx::ShaderBinary(shadowFragment.stage, shadowFragment.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
		view->layout_.stride());
	view->shadowPass_ = Lotte::Gfx::ShadowPass::create(*view->factory_, shadowPipeline);
	view->cascadeShadowAtlas_ = Lotte::Gfx::CascadeShadowAtlas::create(*view->factory_,
		Lotte::Gfx::shadowTierSettings(Lotte::Gfx::ShadowQualityTier::Medium).resolution, 3);

	view->skybox_ = Lotte::Gfx::SkyboxPass::create(*view->factory_, view->factory_->conventions());
	view->loadSkybox(io);

	const float startGround = float(view->woods_.macroHeightAt(kStartMapX, kStartMapZ))
		* gridCfg.macroHeightScale;
	view->camera_.position = glm::vec3(
		(float(kStartMapX) + 0.5f) * gridCfg.cellSize,
		startGround + 28.0f,
		(float(kStartMapZ) + 0.5f) * gridCfg.cellSize);
	view->camera_.yaw = glm::radians(35.0f);
	view->camera_.pitch = glm::radians(-12.0f);

	// Initialize SceneGraph with sun light, terrain materials and a lightweight shared mesh stub.
	view->sceneGraph_.clearChildren();
	view->sunLight_ = std::make_shared<Lotte::Scene::SceneLight>(
		Lotte::Scene::SceneLight::Kind::Directional, "DaggerfallSun");
	view->sceneGraph_.addChild(view->sunLight_);
	{
		auto stubMesh = std::make_shared<Lotte::Gfx::MeshData>(view->layout_);
		const std::uint32_t v0 = stubMesh->pushVertex();
		const std::uint32_t v1 = stubMesh->pushVertex();
		const std::uint32_t v2 = stubMesh->pushVertex();
		const float p0[3] { 0.0f, 0.0f, 0.0f };
		stubMesh->setVertexChannel(v0, Lotte::Gfx::VertexChannel::Position, std::span<const float>(p0, 3));
		stubMesh->setVertexChannel(v1, Lotte::Gfx::VertexChannel::Position, std::span<const float>(p0, 3));
		stubMesh->setVertexChannel(v2, Lotte::Gfx::VertexChannel::Position, std::span<const float>(p0, 3));
		stubMesh->openSubmesh();
		stubMesh->pushIndex(v0);
		stubMesh->pushIndex(v1);
		stubMesh->pushIndex(v2);
		stubMesh->closeSubmesh();
		view->cellMeshResource_ = std::make_shared<Lotte::Scene::SceneMeshResource>();
		view->cellMeshResource_->name = "DaggerfallCellStub";
		view->cellMeshResource_->mesh = std::move(stubMesh);
	}
	static const char* const kTerrainNames[4] { "Water", "Dirt", "Grass", "Stone" };
	for (std::size_t i = 0u; i < 4u; ++i) {
		view->terrainMaterials_[i] = std::make_shared<Lotte::Scene::SceneMaterial>();
		view->terrainMaterials_[i]->name = kTerrainNames[i];
		view->terrainMaterials_[i]->description = std::make_shared<Lotte::Material::MaterialDescription>();
	}
	view->hiZConsumer_ = std::make_unique<Lotte::Gfx::HiZOcclusionConsumer>(
		Lotte::Gfx::HiZOcclusionConsumer::create(*view->factory_, 512u, 64u, 2u));

	// Stream initial cell neighborhood around Privateer's Hold via EuphAssetRuntime + GpuAssetStreamer.
	view->syncStreaming(view->camera_.position);

	view->frame_.lightDirection = glm::normalize(glm::fvec4(-0.45f, 0.72f, -0.45f, 0.0f));
	view->frame_.lightColour = glm::fvec4(4.0f, 3.85f, 3.55f, 0.0f);
	view->frame_.ambient = glm::fvec4(0.05f, 0.06f, 0.08f, 0.65f);
	view->frame_.fogParameters = glm::fvec4(0.68f, 0.73f, 0.82f, 0.0018f);
	view->frame_.shadowParameters = glm::fvec4(0.0f);

	view->surface_.baseColour = glm::fvec4(1.0f);
	view->surface_.surfaceParameters = glm::fvec4(0.0f, 0.88f, 1.0f, 0.0f);
	view->surface_.flags = glm::uvec4(0u, 0u, 0u, Lotte::Material::SurfaceConstants::HdrOutputFlag);

	Sandbox::log("Daggerfall: Privateer's Hold (%d, %d), %zu cells streamed (GPU %llu / %llu bytes)",
			kStartMapX, kStartMapZ, view->streamedCells_.size(),
			static_cast<unsigned long long>(view->gpuStreamer_.currentUsage()),
			static_cast<unsigned long long>(view->gpuStreamer_.budget()));
	if (fancyWater) {
		FancyWaterConfig wc;
		wc.unitsPerMeter = 1.0f;
		wc.patchSize = 96.0f;
		wc.displacementScale = 0.55f;
		wc.displacementFadeDistance = 400.0f;
		wc.tessMinEdgeLength = 1.0f;
		wc.tessDistanceScale = 0.05f;
		wc.tessMaxFactor = 16.0f;
		view->fancyWater_ = FancyWaterOverlay::create(*view->factory_, width, height, wc);
		if (view->fancyWater_ && !view->fancyWater_->isValid())
			view->fancyWater_.reset();
	}
	view->ready_ = true;
	view->progress_.ready = true;
	view->progress_.fraction = 1.0f;
	view->progress_.stage = "Privateer's Hold ready";
	return view;
}

void DaggerfallScene::createHdrChain(std::uint16_t width, std::uint16_t height)
{
	Lotte::Gfx::HdrChainDescription hdrDescription;
	hdrDescription.width = width;
	hdrDescription.height = height;
	hdrDescription.outputFormat = outputFormat_;
	hdrDescription.antialias = Lotte::Gfx::AntialiasMode::Fxaa;
	hdrDescription.aoEnabled = true;
	hdrDescription.depthHierarchyEnabled = true;
	hdrDescription.ao.radius = 180.0f;
	hdrDescription.ao.intensity = 1.8f;
	hdrDescription.ao.worldRadius = 4.0f;
	hdrDescription.ao.bias = 0.04f;
	hdrDescription.ao.sampleCount = 24;
	if (hdr_)
		hdrDescription.screenSpaceDisplacement = hdr_->screenSpaceDisplacement();
	hdr_ = std::make_unique<Lotte::Gfx::HdrChain>(
		Lotte::Gfx::HdrChain::create(*factory_, hdrDescription));
}

void DaggerfallScene::createDeferredResources(std::uint16_t width, std::uint16_t height)
{
	deferredPass_.reset();
	if (!deferredEnabled_ || factory_ == nullptr || width == 0 || height == 0)
		return;
	deferredPass_ = std::make_unique<Lotte::Gfx::DeferredPass>(
		Lotte::Gfx::DeferredPass::create(*factory_, width, height));
}

void DaggerfallScene::loadSkybox(Elv::Io::System& io)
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

void DaggerfallScene::recordEnvironmentIbl()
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

void DaggerfallScene::queueCellUpload(const Lotte::Daggerfall::DaggerfallCell& cell)
{
	Lotte::Gfx::MeshData meshData(layout_);
	for (const Lotte::Daggerfall::DaggerfallVertex& v : cell.vertices) {
		const std::uint32_t idx = meshData.pushVertex();
		const float p[3] { v.position.x, v.position.y, v.position.z };
		const float n[3] { v.normal.x, v.normal.y, v.normal.z };
		const float t[4] { 1.0f, 0.0f, 0.0f, 1.0f };
		const float c[4] { v.colour.r, v.colour.g, v.colour.b, v.colour.a };
		const float uv[2] { v.uv.x, v.uv.y };
		const float uv1[2] { 0.0f, 0.0f };
		meshData.setVertexChannel(idx, Lotte::Gfx::VertexChannel::Position, std::span<const float>(p, 3));
		meshData.setVertexChannel(idx, Lotte::Gfx::VertexChannel::Normal, std::span<const float>(n, 3));
		meshData.setVertexChannel(idx, Lotte::Gfx::VertexChannel::Tangent, std::span<const float>(t, 4));
		meshData.setVertexChannel(idx, Lotte::Gfx::VertexChannel::Colour0, std::span<const float>(c, 4));
		meshData.setVertexChannel(idx, Lotte::Gfx::VertexChannel::TexCoord0, std::span<const float>(uv, 2));
		meshData.setVertexChannel(idx, Lotte::Gfx::VertexChannel::TexCoord1, std::span<const float>(uv1, 2));
	}

	const std::span<const Lotte::Gfx::MeshByte> span = meshData.vertexBytes();
	std::vector<std::byte> payloadBytes(span.size());
	if (!span.empty())
		std::memcpy(payloadBytes.data(), span.data(), span.size());

	const Euph::Asset::AssetId id = nextAssetId_++;
	cpuRegistry_.create(Euph::Asset::ResourceKind::Blob, id);
	cpuRegistry_.setPayload(id, Euph::Asset::makeBytePayload(std::move(payloadBytes)));
	markCpuResident(cpuRegistry_, id);
	gpuStreamer_.requestBuffer(id,
		Lotte::Asset::BufferUploadOptions { Kld::BUFFER_USAGE_VERTEX },
		Euph::Asset::StreamPriority { 5 });
	std::size_t tileIndex = 2u;
	const float avgY = 0.5f * (cell.bounds.minimum.y + cell.bounds.maximum.y);
	if (cell.bounds.maximum.y <= 1.0f)
		tileIndex = 0u;
	else if (avgY <= 4.0f)
		tileIndex = 1u;
	else if (avgY >= 22.0f)
		tileIndex = 3u;
	auto node = std::make_shared<Lotte::Scene::SceneStaticMesh>(cellMeshResource_,
		terrainMaterials_[tileIndex], "DfCell");
	node->setLocalBoundsOverride(cell.bounds);
	Lotte::Gfx::MeshDrawRange cellRange;
	cellRange.indexOffset = 0u;
	cellRange.indexCount = sharedIndexCount_;
	node->setRanges({ cellRange });
	sceneGraph_.addChild(node);
	nodeToCell_[node->id()] = cell.coord;
	hiZBoundsDirty_ = true;
	streamedCells_.emplace(cell.coord, StreamedCell { id, meshData.vertexCount(), std::move(node) });
}

void DaggerfallScene::flushGpuStreamer()
{
	if (context_ == nullptr || context_->device() == nullptr)
		return;

	if (gpuStreamer_.pendingDestroys() > 0u) {
		Lotte::Asset::GpuCommandBatch evictBatch = gpuStreamer_.recordEvictions();
		if (!evictBatch.empty()) {
			evictBatch.commands->getCommandBuffer().swapBuffers();
			const Kld::HalStatus status = evictBatch.commands->submit(*context_->device());
			if (status.ok())
				gpuStreamer_.commitEvictions(evictBatch);
			else
				gpuStreamer_.failEvictions(evictBatch, "cell eviction submission failed");
		}
	}

	if (gpuStreamer_.pendingUploads() > 0u) {
		Lotte::Asset::GpuCommandBatch uploadBatch = gpuStreamer_.recordUploads(32ull << 20);
		if (!uploadBatch.empty()) {
			uploadBatch.commands->getCommandBuffer().swapBuffers();
			const Kld::HalStatus status = uploadBatch.commands->submit(*context_->device());
			if (status.ok()) {
				gpuStreamer_.commitUploads(uploadBatch);
				gpuStreamer_.commitEvictions(uploadBatch);
				for (const auto& up : uploadBatch.uploads) {
					gpuStreamer_.touch(up.assetId, frameIndex_);
					residency_.makeEvictable(up.assetId);
				}
			} else {
				const char* msg = status.message != nullptr ? status.message : "cell upload submission failed";
				Sandbox::log("Daggerfall: GPU upload batch rejected: %s", msg);
				gpuStreamer_.failUploads(uploadBatch, Lotte::Asset::GpuFailureReason::BackendRejected, msg);
			}
		}
	}

	residency_.evictUntilWithinBudget();
}

void DaggerfallScene::syncStreaming(const glm::vec3& eye)
{
	if (!woodsDevice_ || !woodsDevice_->isValid())
		return;
	const Lotte::Daggerfall::DaggerfallStreamDelta delta = grid_.update(*woodsDevice_, eye);
	for (const Lotte::Daggerfall::DaggerfallCellCoord& coord : delta.evicted) {
		if (const auto it = streamedCells_.find(coord); it != streamedCells_.end()) {
			const Euph::Asset::AssetId id = it->second.assetId;
			if (it->second.node) {
				nodeToCell_.erase(it->second.node->id());
				sceneGraph_.removeChild(it->second.node.get());
			}
			hiZBoundsDirty_ = true;
			gpuStreamer_.requestEvict(id);
			cpuRegistry_.destroy(id);
			streamedCells_.erase(it);
		}
	}
	for (const Lotte::Daggerfall::DaggerfallCellCoord& coord : delta.loaded) {
		if (const Lotte::Daggerfall::DaggerfallCell* cell = grid_.findCell(coord))
			queueCellUpload(*cell);
	}
	flushGpuStreamer();
}

bool DaggerfallScene::isValid() const noexcept
{
	return pass_.isValid() && sharedIndexBuffer_.has_value() && target_.isValid() && hdr_ && hdr_->isValid()
		&& (!deferredEnabled_ || (deferredPass_ && deferredPass_->isValid()));
}

glm::uvec2 DaggerfallScene::size() const noexcept
{
	return glm::uvec2(target_.width(), target_.height());
}

void DaggerfallScene::resize(glm::uvec2 targetSize)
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

void DaggerfallScene::update(float deltaSeconds)
{
	if (fancyWater_)
		fancyWater_->update(deltaSeconds);
	syncStreaming(camera_.position);
}

ScenePickResult DaggerfallScene::select(glm::fvec2 pixel, glm::fvec2 viewport)
{
	(void)pixel;
	(void)viewport;
	return ScenePickResult {};
}

void DaggerfallScene::clearSelection() noexcept
{
}

void DaggerfallScene::render()
{
	if (!isValid())
		return;

	++frameIndex_;
	const glm::fvec3 eye = camera_.position;

	Lotte::Gfx::Camera camera(factory_->conventions());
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

	grid_.cull(camera.frustum(), visibleCells_);

	const auto meshViewFor = [&](const StreamedCell& entry) -> std::optional<Lotte::Gfx::MeshView> {
		const std::optional<Kld::HandleId> vb = gpuStreamer_.handle(entry.assetId);
		if (!vb || *vb == 0)
			return std::nullopt;
		gpuStreamer_.touch(entry.assetId, frameIndex_);
		Lotte::Gfx::MeshView view;
		view.vertexBuffer = *vb;
		view.indexBuffer = sharedIndexBuffer_->id();
		view.layout = &layout_.descriptor();
		view.vertexCount = entry.vertexCount;
		view.indexCount = sharedIndexCount_;
		view.indexType = Kld::IndexType::Uint32;
		return view;
	};

	Lotte::CommandBuffer& commands = factory_->commands();
	const bool drawShadows = shadowPass_.isValid() && cascadeShadowAtlas_.isValid() && !streamedCells_.empty();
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
		cascadeSettings.radiusQuantum = 0.25f;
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
			shadow.nearPlane = 0.5f;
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
		commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = shadowRaster } });
		Kld::OpSetDepthStencilState shadowDepth {};
		shadowDepth.depthTestEnabled = true;
		shadowDepth.depthWriteEnabled = true;
		shadowDepth.depthCompare = Kld::CompareOp::LessOrEqual;
		shadowDepth.stencilTestEnabled = false;
		commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = shadowDepth } });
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
				Lotte::Gfx::RenderPassScope clearPass = cascadeAtlas->beginPass(commands, clearShadow);
				(void)clearPass;
			}
			Lotte::Gfx::MeshDrawRange cellRange;
			cellRange.indexOffset = 0u;
			cellRange.indexCount = sharedIndexCount_;
			Lotte::Gfx::RenderPassOptions shadowOptions;
			shadowOptions.clearColor = false;
			shadowOptions.clearDepth = false;
			for (std::size_t cascade = 0; cascade < shadowMaps_.size()
					&& cascade < cascadeShadowAtlas_.cascadeCount(); ++cascade) {
				const Lotte::Gfx::PixelRect tile =
					cascadeShadowAtlas_.tile(static_cast<std::uint32_t>(cascade));
				const Elv::Util::Frustum lightFrustum = Elv::Util::Frustum::fromViewProjection(
					shadowMaps_[cascade].lightViewProjection(), Elv::Util::ClipDepthRange::ZeroToOne);
				for (const auto& [coord, entry] : streamedCells_) {
					const Lotte::Daggerfall::DaggerfallCell* cell = grid_.findCell(coord);
					if (cell != nullptr && lightFrustum.isValid() &&
						lightFrustum.classify(cell->bounds) == Elv::Util::Visibility::Outside)
						continue;
					const std::optional<Lotte::Gfx::MeshView> mv = meshViewFor(entry);
					if (!mv)
						continue;
					shadowPass_.record(*cascadeAtlas, tile, shadowMaps_[cascade].lightViewProjection(),
						*mv, cellRange, shadowOptions);
				}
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
	commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = clearDepthState } });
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

	std::size_t recorded = 0u;
	if (!visibleCells_.empty()) {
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
		commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = depthState } });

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

		std::array<Kld::HandleId, 4> tileHandles { 0, 0, 0, 0 };
		for (std::size_t i = 0; i < tileHandles.size(); ++i) {
			if (terrainTextureAssetIds_[i] != 0u) {
				if (const std::optional<Kld::HandleId> tex = gpuStreamer_.handle(terrainTextureAssetIds_[i]))
					tileHandles[i] = *tex;
			}
		}
		if (hiZBoundsDirty_) {
			hiZCandidateBounds_.clear();
			nodeToCandidate_.clear();
			for (const auto& [coord, entry] : streamedCells_) {
				if (!entry.node)
					continue;
				nodeToCandidate_[entry.node->id()] = static_cast<std::uint32_t>(hiZCandidateBounds_.size());
				hiZCandidateBounds_.push_back(entry.node->localBounds());
			}
			if (hiZConsumer_)
				hiZConsumer_->clearVerdicts();
			previousOcclusionPoseValid_ = false;
			hiZBoundsDirty_ = false;
		}
		Lotte::Scene::updateScene(sceneGraph_, Lotte::Scene::SceneUpdateContext {});
		const bool applyHiZ = hiZConsumer_ && hiZConsumer_->hasVerdicts()
			&& previousOcclusionPoseValid_
			&& glm::length(eye - previousOcclusionEye_) <= 4.0f
			&& glm::dot(camera_.forward(), previousOcclusionForward_) >= 0.995f;
		Lotte::Scene::SceneCullSettings cullSettings;
		cullSettings.frustumCulling = true;
		if (applyHiZ) {
			cullSettings.nodeOcclusion = [this](const Lotte::Scene::SceneNode& node) {
				const auto it = nodeToCandidate_.find(node.id());
				if (it == nodeToCandidate_.end())
					return Lotte::Gfx::OcclusionVerdict::Unknown;
				return hiZConsumer_->verdict(it->second);
			};
		}
		const Lotte::Scene::SceneDrawList sceneDraws =
			Lotte::Scene::cullScene(sceneGraph_, camera, cullSettings);
		Lotte::Gfx::RenderPassOptions options;
		options.clearColor = false;
		options.clearDepth = false;
		std::vector<glm::vec3> waterPositions;
		std::vector<std::uint32_t> waterIndices;
		std::vector<Lotte::Gfx::DeferredDraw> dDraws;
		if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid())
			dDraws.reserve(sceneDraws.size());
		for (const Lotte::Scene::SceneDraw& draw : sceneDraws) {
			const auto cellIt = nodeToCell_.find(draw.node);
			if (cellIt == nodeToCell_.end())
				continue;
			const Lotte::Daggerfall::DaggerfallCellCoord coord = cellIt->second;
			const auto it = streamedCells_.find(coord);
			if (it == streamedCells_.end())
				continue;
			const std::optional<Lotte::Gfx::MeshView> mv = meshViewFor(it->second);
			if (!mv)
				continue;
			std::size_t tileIndex = 2u; // temperate grass default
			const Lotte::Daggerfall::DaggerfallCell* cell = grid_.findCell(coord);
			if (cell != nullptr) {
				const float avgY = 0.5f * (cell->bounds.minimum.y + cell->bounds.maximum.y);
				if (cell->bounds.maximum.y <= 1.0f)
					tileIndex = 0u; // water
				else if (avgY <= 4.0f)
					tileIndex = 1u; // dirt / coast
				else if (avgY >= 22.0f)
					tileIndex = 3u; // stone / highlands
			}
			if (fancyWater_ && tileIndex == 0u && cell != nullptr) {
				const std::uint32_t base = static_cast<std::uint32_t>(waterPositions.size());
				for (const Lotte::Daggerfall::DaggerfallVertex& v : cell->vertices)
					waterPositions.push_back(v.position);
				for (const std::uint32_t idx : grid_.sharedIndices())
					waterIndices.push_back(base + idx);
				continue;
			}
			const Kld::HandleId tex = tileHandles[tileIndex] != 0 ? tileHandles[tileIndex] : tileHandles[2];
			if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()) {
				Lotte::Gfx::DeferredDraw dd;
				dd.mesh = *mv;
				dd.range = draw.range;
				dd.cull = Kld::CullMode::NoCulling;
				dd.surface.baseColour = surface_.baseColour;
				dd.surface.mrEmissive = glm::fvec4(0.0f, 0.9f, 1.0f, 1.0f);
				dd.baseColourTexture = tex;
				dDraws.push_back(dd);
			} else {
				Lotte::Gfx::MaterialTextureHandles textures;
				textures.baseColour = tex;
				pass_.record(hdr_->sceneTarget(), frame_, surface_, *mv, draw.range,
					shadowAtlasHandles, textures, options);
			}
			++recorded;
		}
		if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()) {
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
		} else if (fancyWater_ && waterIndices.size() >= 3u) {
			fancyWater_->record(*hdr_, frame_, canonicalViewProjection,
				waterPositions, waterIndices, skyCube_.id(),
				shadowAtlasHandles[0], shadowAtlasHandles[1], shadowAtlasHandles[2]);
			++recorded;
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
		if (visibleCells_.empty()) {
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

	triangles_ = static_cast<std::uint32_t>(recorded * (sharedIndexCount_ / 3u));
	drawCount_ = recorded;
	++revision_;
}

} // namespace Sandbox
