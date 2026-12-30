/**
 * @file BspScene.cpp
 * @brief The BSP level scene: upload once, cull per frame, rewrite one index buffer, and render
 *        through the shared skybox, IBL, cascaded-shadow and HDR post-processing pipeline.
 */
#include "BspScene.hpp"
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
#include <vector>

namespace Sandbox {

namespace {

/// @brief Height of the camera above a level's floor, in level units.
///
/// The player entity's origin sits on the floor (the genre's convention); the demo lifts the
/// view to about standing eye height so the floor is a surface and not an edge-on line.
constexpr float kEyeHeight = 26.0f;

/// @brief Radius around the camera inside which the visibility matrix cannot hide a leaf.
///
/// The Sandbox's camera is free: it flies through walls, so it also enters the thin void cells
/// the format leaves inside them, whose cluster's row is not the room's - from there the matrix
/// hid the floor a few dozen units ahead. A leaf this close is kept whatever the row says.
constexpr float kPvsNearRadius = 192.0f;

/// @brief Radius around the camera used to union PVS rows of nearby non-solid leaves.
///
/// Prevents thin void cells inside walls or along trench rims from poisoning distant PVS rows
/// beyond @ref kPvsNearRadius: any adjacent room/trench leaf within this radius contributes its
/// visibility row to the frame's cluster union.
constexpr float kPvsProbeRadius = 64.0f;

/// @brief Near/far clip planes in IBSP units (~32 units per metre).
constexpr float kNearPlane = 2.0f;
constexpr float kFarPlane = 6144.0f;
constexpr float kCascadeFarPlane = 3072.0f;

/// @brief The vertex layout of a level: what the format carries and the pass reads.
///
/// The channel list is the surface pass's, in the same order: attribute locations are a
/// channel's rank among the present ones, so leaving `Tangent` out would shift colour and UV
/// onto the shader's tangent and colour inputs (`LteVertexFormat.hpp` states the rule). The
/// format has no tangents; a constant one is pushed, which is also what the reference floor does.
Lotte::Gfx::VertexLayout bspLayout()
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

/// @brief The level's Z-up point (or direction) in this engine's Y-up space: `(x, y, z) -> (x, z, -y)`.
glm::vec3 toEngine(const glm::vec3& value) noexcept
{
	return glm::vec3(value.x, value.z, -value.y);
}

/// @brief The inverse of @ref toEngine: an engine-space point back in the level's Z-up space.
glm::vec3 fromEngine(const glm::vec3& value) noexcept
{
	return glm::vec3(value.x, -value.z, value.y);
}

/// @brief The file's stem: the name without its directories or extension.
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

} // namespace

BspScene::BspScene() = default;
BspScene::~BspScene() = default;

std::unique_ptr<BspScene> BspScene::create(Lotte::Gfx::KaldiContext& context, Elv::Io::System& io,
		const std::string& levelPath, const std::string& textureRoot, std::uint16_t width,
		std::uint16_t height, bool fancyWater, bool deferred)
{
	auto view = std::unique_ptr<BspScene>(new BspScene());
	view->deferredEnabled_ = deferred;
	view->context_ = &context;
	view->factory_ = &context.resources();

	std::vector<std::byte> bytes;
	try {
		Elv::Io::uDevice file = io.openUnique(levelPath.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid()) {
			view->error_ = "BSP: " + levelPath + " is not mounted";
			return view;
		}
		bytes = file->readAllAsVector<std::byte>();
	} catch (const std::exception& exception) {
		view->error_ = std::string("BSP: cannot read ") + levelPath + ": " + exception.what();
		return view;
	}
	view->map_ = Lotte::Bsp::BspMap::parse(bytes, stemOf(levelPath));
	if (!view->map_.isValid()) {
		view->error_ = "BSP: " + view->map_.error;
		return view;
	}
	view->loadShaders(io, textureRoot);
	if (!view->culler_.build(view->map_, &view->shaders_)) {
		view->error_ = "BSP: " + view->culler_.error();
		return view;
	}
	view->culler_.setPvsNearRadius(kPvsNearRadius);
	view->culler_.setPvsProbeRadius(kPvsProbeRadius);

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
		view->error_ = "BSP: display target could not be created";
		return view;
	}

	view->createHdrChain(width, height);
	if (!view->hdr_ || !view->hdr_->isValid()) {
		view->error_ = "BSP: HDR chain could not be created";
		return view;
	}
	view->createDeferredResources(width, height);
	if (view->deferredEnabled_ && (!view->deferredPass_ || !view->deferredPass_->isValid())) {
		view->error_ = "BSP: deferred pass could not be created";
		return view;
	}
	view->grade_.exposure = 1.0f;
	view->grade_.toneMap = Lotte::Gfx::ToneMap::Aces;
	view->grade_.outputSrgb = true;
	view->grade_.lutEnabled = false;
	view->grade_.grain = 0.015f;
	view->grade_.ditherDepth = tenBit ? Lotte::Gfx::DitherDepth::TenBit
									  : Lotte::Gfx::DitherDepth::EightBit;

	const Lotte::Gfx::VertexLayout layout = bspLayout();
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

	view->loadTextures(io, textureRoot);
	view->buildVertexBuffer();

	// The camera starts where the level's player entity says, in engine space. The entity's origin
	// is at the player's feet (Quake convention), so the view is lifted to eye height; without
	// that the floor it stands on is edge-on and the lower half of the view is empty. The
	// format's `angle` is degrees counter-clockwise from +X in its own Z-up plane; the engine
	// camera's yaw is measured about +Y from -Z, which is `90 - angle` degrees.
	const glm::vec3 start = view->map_.hasStart ? view->map_.startPosition : glm::vec3(0.0f);
	view->camera_.position = toEngine(start) + glm::vec3(0.0f, kEyeHeight, 0.0f);
	view->camera_.yaw = glm::radians(90.0f - view->map_.startYawDegrees);
	view->camera_.pitch = 0.0f;

	// Daylight PBR sun + sky IBL + subtle distance fog matching the cloudy skybox horizon.
	view->frame_.lightDirection = glm::normalize(glm::fvec4(-0.45f, 0.80f, -0.35f, 0.0f));
	view->frame_.lightColour = glm::fvec4(4.0f, 3.85f, 3.55f, 0.0f);
	view->frame_.ambient = glm::fvec4(0.05f, 0.06f, 0.08f, 0.65f);
	view->frame_.fogParameters = glm::fvec4(0.68f, 0.73f, 0.82f, 0.00018f);
	view->frame_.shadowParameters = glm::fvec4(0.0f);

	// Matte dielectric PBR defaults (metallic 0, perceptual roughness 0.85) writing linear HDR
	// radiance into `HdrChain::sceneTarget()` for SSAO, bloom and ACES tonemapping.
	view->surface_.baseColour = glm::fvec4(1.0f);
	view->surface_.surfaceParameters = glm::fvec4(0.0f, 0.85f, 1.0f, 0.0f);
	view->surface_.flags = glm::uvec4(0u, 0u, 0u, Lotte::Material::SurfaceConstants::HdrOutputFlag);

	Sandbox::log("Bsp: %s, %u vertices (+%u tessellated) in %u drawable surfaces (%u submodels), %zu shaders, %zu textures unresolved",
			stemOf(levelPath).c_str(), unsigned(view->map_.vertices.size()),
			unsigned(view->culler_.extraVertices().size()),
			unsigned(view->culler_.drawableSurfaceCount()),
			unsigned(view->culler_.submodelCount()),
			view->shaders_.size(), view->unresolvedTextures_);
	view->textureIsWater_.assign(view->map_.textures.size(), false);
	for (std::size_t i = 0u; i < view->map_.textures.size(); ++i) {
		const Lotte::Bsp::BspTexture& tex = view->map_.textures[i];
		const std::optional<Lotte::Bsp::BspShaderInfo> info = view->shaders_.resolve(tex.name);
		std::string lower = tex.name;
		for (char& ch : lower) {
			if (ch >= 'A' && ch <= 'Z')
				ch = static_cast<char>(ch - 'A' + 'a');
		}
		const bool nameIsWater = lower.find("water") != std::string::npos;
		view->textureIsWater_[i] =
			(tex.contentsFlags & Lotte::Bsp::BspTexture::kContentsWater) != 0u
			|| (info.has_value() && (info->water || (info->translucent && nameIsWater)));
	}
	if (fancyWater) {
		FancyWaterConfig wc;
		wc.unitsPerMeter = 32.0f;
		wc.patchSize = 2048.0f;
		wc.displacementScale = 0.35f;
		wc.displacementFadeDistance = 4000.0f;
		wc.tessMinEdgeLength = 16.0f;
		wc.tessDistanceScale = 0.06f;
		wc.tessMaxFactor = 16.0f;
		view->fancyWater_ = FancyWaterOverlay::create(*view->factory_, width, height, wc);
		if (view->fancyWater_ && view->fancyWater_->isValid()) {
			view->waterPositions_.reserve(
				view->map_.vertices.size() + view->culler_.extraVertices().size());
			for (const Lotte::Bsp::BspVertex& v : view->map_.vertices)
				view->waterPositions_.push_back(toEngine(v.position));
			for (const Lotte::Bsp::BspVertex& v : view->culler_.extraVertices())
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

void BspScene::createHdrChain(std::uint16_t width, std::uint16_t height)
{
	Lotte::Gfx::HdrChainDescription hdrDescription;
	hdrDescription.width = width;
	hdrDescription.height = height;
	hdrDescription.outputFormat = outputFormat_;
	hdrDescription.antialias = Lotte::Gfx::AntialiasMode::Fxaa;
	hdrDescription.aoEnabled = true;
	hdrDescription.depthHierarchyEnabled = true;
	// IBSP levels are ~32 units per metre, so SSAO contact radius and bias scale accordingly.
	hdrDescription.ao.radius = 180.0f;
	hdrDescription.ao.intensity = 2.0f;
	hdrDescription.ao.worldRadius = 40.0f;
	hdrDescription.ao.bias = 0.4f;
	hdrDescription.ao.sampleCount = 24;
	if (hdr_)
		hdrDescription.screenSpaceDisplacement = hdr_->screenSpaceDisplacement();
	hdr_ = std::make_unique<Lotte::Gfx::HdrChain>(
		Lotte::Gfx::HdrChain::create(*factory_, hdrDescription));
}

void BspScene::createDeferredResources(std::uint16_t width, std::uint16_t height)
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
		const Lotte::Gfx::VertexLayout layout = bspLayout();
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

void BspScene::loadSkybox(Elv::Io::System& io)
{
	if (!skybox_.isValid() || factory_ == nullptr)
		return;
	const std::string path = "/skybox/cloudy/Cubemap_Sky_21-512x512.png";
	std::vector<std::byte> encoded;
	try {
		Elv::Io::uDevice file = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid()) {
			Sandbox::log("Bsp skybox: %s is not mounted; using the clear colour", path.c_str());
			return;
		}
		encoded = file->readAllAsVector<std::byte>();
	} catch (const std::exception& error) {
		Sandbox::log("Bsp skybox: cannot read %s: %s", path.c_str(), error.what());
		return;
	}
	Lotte::Gfx::Rgba8Image image;
	try {
		image = Lotte::Gfx::decodeImagePayload(encoded, "png");
	} catch (const std::exception& error) {
		Sandbox::log("Bsp skybox: cannot decode %s: %s", path.c_str(), error.what());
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
	Sandbox::log("Bsp skybox: loaded %s (%ux%u faces, %u mip level(s))", path.c_str(),
		faceSize, faceSize, mipLevels);
	recordEnvironmentIbl();
}

void BspScene::recordEnvironmentIbl()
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

void BspScene::buildVertexBuffer()
{
	vertexData_ = std::make_shared<Lotte::Gfx::MeshData>(bspLayout());
	const auto pushVertex = [this](const Lotte::Bsp::BspVertex& vertex) {
		const std::uint32_t index = vertexData_->pushVertex();
		const glm::vec3 position = toEngine(vertex.position);
		const glm::vec3 normal = toEngine(vertex.normal);
		const float p[3] { position.x, position.y, position.z };
		const float n[3] { normal.x, normal.y, normal.z };
		const float c[4] { 1.0f, 1.0f, 1.0f, 1.0f };
		const float uv[2] { vertex.uv.x, vertex.uv.y };
		const float tangent[4] { 1.0f, 0.0f, 0.0f, 1.0f };
		// IBSP lightmap UVs are already normalised to [0, 1].
		const float lightmap[2] { vertex.lightmapUv.x, vertex.lightmapUv.y };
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
			std::span<const float>(lightmap, 2));
	};
	for (const Lotte::Bsp::BspVertex& vertex : map_.vertices)
		pushVertex(vertex);
	for (const Lotte::Bsp::BspVertex& vertex : culler_.extraVertices())
		pushVertex(vertex);

	const std::span<const Lotte::Gfx::MeshByte> bytes = vertexData_->vertexBytes();
	vertexBuffer_.emplace(factory_->createBuffer(static_cast<std::uint32_t>(bytes.size()),
			Kld::BUFFER_USAGE_VERTEX, bytes.data()));
	// Dynamic index buffer rewritten every frame from the culler's visible batches.
	const std::uint32_t maxIndices = static_cast<std::uint32_t>(culler_.indexCount());
	indexBuffer_.emplace(factory_->createBuffer(
			maxIndices * static_cast<std::uint32_t>(sizeof(std::uint32_t)), Kld::BUFFER_USAGE_INDEX));
	meshView_.vertexBuffer = vertexBuffer_->id();
	meshView_.indexBuffer = indexBuffer_->id();
	meshView_.layout = &vertexData_->vertexLayout().descriptor();
	meshView_.vertexCount = vertexData_->vertexCount();
	meshView_.indexCount = maxIndices;
	meshView_.indexType = Kld::IndexType::Uint32;

	// Static shadow index buffer containing every opaque, non-decal drawable surface so roofs
	// and walls outside the camera's PVS/frustum cast directional shadows without decal quads.
	Lotte::Bsp::BspDrawList allDrawList;
	const bool prevPvs = culler_.pvsEnabled();
	culler_.setPvsEnabled(false);
	culler_.cull(Elv::Util::Frustum {}, glm::vec3(0.0f), allDrawList);
	culler_.setPvsEnabled(prevPvs);
	std::vector<std::uint32_t> shadowIndices;
	shadowIndices.reserve(allDrawList.indices.size());
	for (const Lotte::Bsp::BspBatch& batch : allDrawList.batches) {
		if (batch.texture < batchTextures_.size()) {
			const BatchTexture& bt = batchTextures_[batch.texture];
			if (bt.polygonOffset || bt.blendMode != Lotte::Bsp::BspBlendMode::Opaque)
				continue;
		}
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

	// Populate SceneGraph with one leaf node per texture batch carrying tight static bounds.
	sceneGraph_.clearChildren();
	batchNodes_.clear();
	nodeToBatchSlot_.clear();
	hiZCandidateBounds_.clear();
	sunLight_ = std::make_shared<Lotte::Scene::SceneLight>(Lotte::Scene::SceneLight::Kind::Directional,
		"BspSun");
	sceneGraph_.addChild(sunLight_);

	levelMeshResource_ = std::make_shared<Lotte::Scene::SceneMeshResource>();
	levelMeshResource_->name = "BspLevelMesh";
	if (!allDrawList.indices.empty()) {
		vertexData_->openSubmesh();
		vertexData_->appendIndices(allDrawList.indices);
		vertexData_->closeSubmesh();
	}
	levelMeshResource_->mesh = vertexData_;

	const std::size_t slotCount = map_.textures.size() + 1u;
	std::vector<Elv::Util::Aabb> batchBounds(slotCount);
	const auto expandFromBatch = [&](const Lotte::Bsp::BspBatch& batch) {
		const std::size_t slot = batch.texture < map_.textures.size()
			? batch.texture : map_.textures.size();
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
	};
	for (const Lotte::Bsp::BspBatch& batch : allDrawList.batches)
		expandFromBatch(batch);

	batchNodes_.reserve(slotCount);
	hiZCandidateBounds_.reserve(slotCount);
	for (std::size_t slot = 0u; slot < slotCount; ++slot) {
		auto material = std::make_shared<Lotte::Scene::SceneMaterial>();
		material->name = slot < map_.textures.size() ? map_.textures[slot].name : "BspFallback";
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

void BspScene::loadShaders(Elv::Io::System& io, const std::string& textureRoot)
{
	shaders_.clear();
	const std::string scriptsDir = textureRoot + "scripts";
	if (!io.isDirectory(scriptsDir.c_str()))
		return;
	std::vector<std::string> files;
	io.enumerate(scriptsDir.c_str(), false, [&files](const char* name) {
		files.emplace_back(name);
	});
	std::sort(files.begin(), files.end());
	for (const std::string& file : files) {
		if (file.size() < 7u)
			continue;
		std::string suffix = file.substr(file.size() - 7u);
		for (char& ch : suffix)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		if (suffix != ".shader")
			continue;
		const std::string path = scriptsDir + "/" + file;
		Elv::Io::uDevice device = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!device || !device->isValid())
			continue;
		try {
			const std::vector<std::byte> raw = device->readAllAsVector<std::byte>();
			if (!raw.empty()) {
				shaders_.parse(std::string_view(
					reinterpret_cast<const char*>(raw.data()), raw.size()));
			}
		} catch (const std::exception&) {
		}
	}
}

void BspScene::loadTextures(Elv::Io::System& io, const std::string& textureRoot)
{
	batchTextures_.resize(map_.textures.size());
	unresolvedTextures_ = 0u;
	static const char* const kExtensions[] { ".tga", ".jpg", ".png" };
	static const char* const kFormats[] { "TGA", "JPEG", "PNG" };

	const auto tryLoad = [&](std::size_t index, const std::string& stem,
			bool& hasRealAlphaMask, bool& hasPartialAlpha) -> bool {
		if (stem.empty())
			return false;
		const auto attempt = [&](const std::string& candidate) -> bool {
			for (std::size_t codec = 0; codec < 3u; ++codec) {
				const std::string path = textureRoot + candidate + kExtensions[codec];
				Elv::Io::uDevice file = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
				if (!file || !file->isValid())
					continue;
				try {
					const std::vector<std::byte> encoded = file->readAllAsVector<std::byte>();
					const Lotte::Gfx::Rgba8Image image =
						Lotte::Gfx::decodeImagePayload(encoded, kFormats[codec]);
					bool hasTransparent = false;
					bool hasOpaque = false;
					bool partial = false;
					for (const Euph::Media::Image::PixelRGBA_U8& p : image.getPixels()) {
						if (p.a < 250u)
							hasTransparent = true;
						if (p.a > 128u)
							hasOpaque = true;
						if (p.a > 10u && p.a < 245u)
							partial = true;
						if (hasTransparent && hasOpaque && partial)
							break;
					}
					hasRealAlphaMask = hasTransparent && hasOpaque;
					hasPartialAlpha = partial;
					auto decoded = std::make_shared<Euph::Media::Image::DecodeTarget>(
						Euph::Media::Image::fromImageToDecodeTarget(image));
					batchTextures_[index].texture.emplace(factory_->createTexture2D(decoded));
					batchTextures_[index].handle = batchTextures_[index].texture->id();
					return true;
				} catch (const std::exception&) {
				}
			}
			return false;
		};
		if (attempt(stem))
			return true;
		std::string lower = stem;
		for (char& ch : lower)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		return lower != stem && attempt(lower);
	};

	for (std::size_t index = 0; index < map_.textures.size(); ++index) {
		const std::string& name = map_.textures[index].name;
		if (name.empty() || name.front() == '*' || name.front() == '{') {
			++unresolvedTextures_;
			continue;
		}
		const std::optional<Lotte::Bsp::BspShaderInfo> shader = shaders_.resolve(name);
		if (shader && shader->isSkipped())
			continue;
		BatchTexture& bt = batchTextures_[index];
		if (shader) {
			bt.blendMode = shader->blendMode;
			bt.alphaFunc = shader->alphaFunc;
			bt.polygonOffset = shader->usesPolygonOffset();
			bt.depthWrite = shader->hasExplicitDepthWrite
				? shader->depthWrite
				: (bt.blendMode == Lotte::Bsp::BspBlendMode::Opaque);
		}
		bool hasRealAlphaMask = false;
		bool hasPartialAlpha = false;
		bool loaded = false;
		if (shader && !shader->diffuseMap.empty())
			loaded = tryLoad(index, shader->diffuseMap, hasRealAlphaMask, hasPartialAlpha);
		if (!loaded)
			loaded = tryLoad(index, name, hasRealAlphaMask, hasPartialAlpha);
		if (!loaded) {
			++unresolvedTextures_;
		} else if (hasRealAlphaMask && bt.blendMode == Lotte::Bsp::BspBlendMode::Opaque &&
				   bt.alphaFunc == Lotte::Bsp::BspAlphaFunc::None) {
			// Apply alpha heuristic only for textures without an explicit `.shader` entry or
			// shaders tagged as decals/translucent without specifying `blendFunc`/`alphaFunc`.
			if (!shader || shader->usesPolygonOffset() || shader->translucent) {
				if (hasPartialAlpha) {
					bt.blendMode = Lotte::Bsp::BspBlendMode::Alpha;
					bt.depthWrite = false;
				} else {
					bt.alphaFunc = Lotte::Bsp::BspAlphaFunc::Ge128;
				}
			}
		}
	}
}

Elv::Util::Frustum BspScene::toLevelSpace(const Elv::Util::Frustum& worldFrustum) noexcept
{
	Elv::Util::Frustum result;
	for (std::size_t side = 0; side < worldFrustum.planes.size(); ++side) {
		const Elv::Util::Plane& plane = worldFrustum.planes[side];
		result.planes[side] = Elv::Util::Plane { fromEngine(plane.normal), plane.offset };
	}
	return result;
}

glm::vec3 BspScene::toLevelSpace(const glm::vec3& point) noexcept
{
	return fromEngine(point);
}

bool BspScene::isValid() const noexcept
{
	return pass_.isValid() && meshView_.isValid() && target_.isValid() && hdr_ && hdr_->isValid()
		&& (!deferredEnabled_ || (deferredPass_ && deferredPass_->isValid()));
}

glm::uvec2 BspScene::size() const noexcept
{
	return glm::uvec2(target_.width(), target_.height());
}

void BspScene::resize(glm::uvec2 targetSize)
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

void BspScene::update(float deltaSeconds)
{
	if (fancyWater_)
		fancyWater_->update(deltaSeconds);
}

ScenePickResult BspScene::select(glm::fvec2 pixel, glm::fvec2 viewport)
{
	(void)pixel;
	(void)viewport;
	return ScenePickResult {};
}

void BspScene::clearSelection() noexcept
{
}

void BspScene::render()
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

	// Bind skybox cubemap & GPU-prefiltered IBL (same path as `GltfSceneView`).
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

	// Three camera-following directional shadow cascades across the level.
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
		cascadeSettings.radiusQuantum = 1.0f;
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
			shadow.nearPlane = 1.0f;
			shadow.farPlane = shadow.radius * 4.0f;
			// Scale normal bias for IBSP units (~32 units/m) so trench slopes stay acne-free.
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

	// Clear the linear HDR scene target (with depth write enabled) then draw the skybox cubemap.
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

	// Cull the BSP level in its own Z-up space and upload the visible index list.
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
		// Sync active BSP batches into SceneGraph and cull via SceneCullVisitor + live Hi-Z.
		std::vector<std::vector<Lotte::Gfx::MeshDrawRange>> rangesPerSlot(batchNodes_.size());
		std::vector<std::uint32_t> waterIndices;
		for (const Lotte::Bsp::BspBatch& batch : drawList_.batches) {
			const std::size_t slot = batch.texture < map_.textures.size()
				? batch.texture : map_.textures.size();
			if (fancyWater_ && batch.texture < textureIsWater_.size()
				&& textureIsWater_[batch.texture]) {
				const std::size_t begin = batch.firstIndex;
				const std::size_t end = std::min<std::size_t>(
					begin + batch.indexCount, drawList_.indices.size());
				for (std::size_t idx = begin; idx < end; ++idx)
					waterIndices.push_back(drawList_.indices[idx]);
				continue;
			}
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
			&& glm::length(eye - previousOcclusionEye_) <= 32.0f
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
		const auto applyAlphaTest = [](Lotte::Material::SurfaceConstants& s,
				Lotte::Bsp::BspAlphaFunc af) noexcept {
			if (af == Lotte::Bsp::BspAlphaFunc::Ge128) {
				s.flags.y = Lotte::Material::SurfaceConstants::AlphaTestFlag;
				s.surfaceParameters.w = 0.5f;
			} else if (af == Lotte::Bsp::BspAlphaFunc::Gt0) {
				s.flags.y = Lotte::Material::SurfaceConstants::AlphaTestFlag;
				s.surfaceParameters.w = 0.01f;
			} else {
				s.flags.y = 0u;
				s.surfaceParameters.w = 0.0f;
			}
		};
		const auto configureBlend = [](Kld::OpSetBlendState& state,
				Lotte::Bsp::BspBlendMode mode) noexcept {
			state.enabled = mode != Lotte::Bsp::BspBlendMode::Opaque;
			state.colorOp = Kld::BlendOp::Add;
			state.alphaOp = Kld::BlendOp::Add;
			switch (mode) {
			case Lotte::Bsp::BspBlendMode::Alpha:
				state.srcColor = Kld::BlendFactor::SrcAlpha;
				state.dstColor = Kld::BlendFactor::OneMinusSrcAlpha;
				state.srcAlpha = Kld::BlendFactor::One;
				state.dstAlpha = Kld::BlendFactor::OneMinusSrcAlpha;
				break;
			case Lotte::Bsp::BspBlendMode::Additive:
				state.srcColor = Kld::BlendFactor::One;
				state.dstColor = Kld::BlendFactor::One;
				state.srcAlpha = Kld::BlendFactor::Zero;
				state.dstAlpha = Kld::BlendFactor::One;
				break;
			case Lotte::Bsp::BspBlendMode::AdditiveAlpha:
				state.srcColor = Kld::BlendFactor::SrcAlpha;
				state.dstColor = Kld::BlendFactor::One;
				state.srcAlpha = Kld::BlendFactor::Zero;
				state.dstAlpha = Kld::BlendFactor::One;
				break;
			case Lotte::Bsp::BspBlendMode::Multiply:
				state.srcColor = Kld::BlendFactor::DstColor;
				state.dstColor = Kld::BlendFactor::Zero;
				state.srcAlpha = Kld::BlendFactor::Zero;
				state.dstAlpha = Kld::BlendFactor::One;
				break;
			case Lotte::Bsp::BspBlendMode::InverseMultiply:
				state.srcColor = Kld::BlendFactor::Zero;
				state.dstColor = Kld::BlendFactor::OneMinusSrcColor;
				state.srcAlpha = Kld::BlendFactor::Zero;
				state.dstAlpha = Kld::BlendFactor::One;
				break;
			case Lotte::Bsp::BspBlendMode::Opaque:
			default:
				state.srcColor = Kld::BlendFactor::One;
				state.dstColor = Kld::BlendFactor::Zero;
				state.srcAlpha = Kld::BlendFactor::One;
				state.dstAlpha = Kld::BlendFactor::Zero;
				break;
			}
		};

		struct PendingDraw {
			std::size_t slot = 0u;
			Lotte::Gfx::MeshDrawRange range;
		};
		std::vector<PendingDraw> opaqueDraws;
		std::vector<PendingDraw> opaqueDecalDraws;
		std::vector<PendingDraw> blendedDraws;
		for (const Lotte::Scene::SceneDraw& draw : sceneDraws) {
			const auto it = nodeToBatchSlot_.find(draw.node);
			if (it == nodeToBatchSlot_.end())
				continue;
			const std::size_t slot = it->second;
			const BatchTexture* mat = slot < batchTextures_.size() ? &batchTextures_[slot] : nullptr;
			if (mat != nullptr && mat->blendMode != Lotte::Bsp::BspBlendMode::Opaque)
				blendedDraws.push_back(PendingDraw { slot, draw.range });
			else if (mat != nullptr && mat->polygonOffset)
				opaqueDecalDraws.push_back(PendingDraw { slot, draw.range });
			else
				opaqueDraws.push_back(PendingDraw { slot, draw.range });
		}

		const auto emitDraw = [&](const PendingDraw& item) {
			Lotte::Gfx::MaterialTextureHandles textures;
			Lotte::Material::SurfaceConstants drawSurface = surface_;
			if (item.slot < batchTextures_.size()) {
				const BatchTexture& mat = batchTextures_[item.slot];
				textures.baseColour = mat.handle;
				applyAlphaTest(drawSurface, mat.alphaFunc);
				// Multiplicative decals must output raw linear albedo in [0, 1] rather than
				// HDR-lit radiance (~4.0), so grime/scorch overlays darken walls accurately.
				if (mat.blendMode == Lotte::Bsp::BspBlendMode::Multiply ||
					mat.blendMode == Lotte::Bsp::BspBlendMode::InverseMultiply) {
					drawSurface.flags.x = Lotte::Material::SurfaceConstants::UnlitFlag;
				}
			}
			pass_.record(hdr_->sceneTarget(), frame_, drawSurface, meshView_, item.range,
				shadowAtlasHandles, textures, options);
			++recorded;
		};

		if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()) {
			std::vector<Lotte::Gfx::DeferredDraw> dDraws;
			dDraws.reserve(opaqueDraws.size() + opaqueDecalDraws.size());
			const auto pushOpaque = [&](const PendingDraw& item) {
				Lotte::Gfx::DeferredDraw dd;
				dd.mesh = meshView_;
				dd.range = item.range;
				dd.cull = Kld::CullMode::NoCulling;
				dd.surface.baseColour = surface_.baseColour;
				dd.surface.mrEmissive = glm::fvec4(0.0f, 0.85f, 1.0f, 1.0f);
				std::uint32_t dFlags = 0u;
				if (item.slot < batchTextures_.size()) {
					const BatchTexture& mat = batchTextures_[item.slot];
					dd.baseColourTexture = mat.handle;
					if (mat.alphaFunc == Lotte::Bsp::BspAlphaFunc::Ge128) {
						dFlags |= 2u;
						dd.surface.alphaCutoff.x = 0.5f;
					} else if (mat.alphaFunc == Lotte::Bsp::BspAlphaFunc::Gt0) {
						dFlags |= 2u;
						dd.surface.alphaCutoff.x = 0.01f;
					}
				}
				dd.surface.emissiveFlags = glm::fvec4(0.0f, 0.0f, 0.0f, float(dFlags));
				dDraws.push_back(dd);
				++recorded;
			};
			for (const PendingDraw& item : opaqueDraws) pushOpaque(item);
			for (const PendingDraw& item : opaqueDecalDraws) pushOpaque(item);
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
				&& !blendedDraws.empty()) {
				std::vector<Lotte::Gfx::WboitEmitDraw> emits;
				emits.reserve(blendedDraws.size());
				for (const PendingDraw& item : blendedDraws) {
					Lotte::Gfx::WboitEmitDraw emit;
					emit.mesh = meshView_;
					emit.range = item.range;
					emit.surface = surface_;
					emit.cull = Kld::CullMode::NoCulling;
					if (item.slot < batchTextures_.size()) {
						emit.baseColourTexture = batchTextures_[item.slot].handle;
						applyAlphaTest(emit.surface, batchTextures_[item.slot].alphaFunc);
					}
					emits.push_back(emit);
					++recorded;
				}
				deferredWboit_->recordEmit(frame_, emits);
				deferredWboit_->record(deferredPass_->litImageHandle());
				deferredLitImage_ = deferredWboit_->resultImage();
			}
		} else {
			// Bucket 1: opaque and alpha-tested world geometry.
			for (const PendingDraw& item : opaqueDraws)
				emitDraw(item);

			// Bucket 2: opaque / alpha-tested `polygonOffset` decals pulled toward the camera.
			if (!opaqueDecalDraws.empty()) {
				rasterState.depthBiasEnabled = true;
				rasterState.depthBiasConstantFactor = -2.0f;
				rasterState.depthBiasSlopeFactor = -1.5f;
				rasterState.depthBiasClamp = 0.0f;
				commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = rasterState } });
				for (const PendingDraw& item : opaqueDecalDraws)
					emitDraw(item);
			}

			// Bucket 3: blended decals and translucent surfaces with negative depth bias.
			if (!blendedDraws.empty()) {
				bool lastDepthWrite = depthState.depthWriteEnabled;
				bool lastBiasStrong = rasterState.depthBiasEnabled &&
					rasterState.depthBiasConstantFactor <= -1.5f;
				bool lastBiasWeak = rasterState.depthBiasEnabled && !lastBiasStrong;
				Lotte::Bsp::BspBlendMode lastBlend = Lotte::Bsp::BspBlendMode::Opaque;
				for (const PendingDraw& item : blendedDraws) {
					const BatchTexture& mat = batchTextures_[item.slot];
					if (mat.depthWrite != lastDepthWrite) {
						depthState.depthWriteEnabled = mat.depthWrite;
						commands.push({ Kld::Opcode::SetDepthStencilState,
							{ .opSetDepthStencilState = depthState } });
						lastDepthWrite = mat.depthWrite;
					}
					const bool wantStrong = mat.polygonOffset;
					if ((wantStrong && !lastBiasStrong) || (!wantStrong && !lastBiasWeak)) {
						rasterState.depthBiasEnabled = true;
						rasterState.depthBiasConstantFactor = wantStrong ? -2.0f : -1.0f;
						rasterState.depthBiasSlopeFactor = wantStrong ? -1.5f : -1.0f;
						rasterState.depthBiasClamp = 0.0f;
						commands.push({ Kld::Opcode::SetRasterizerState,
							{ .opSetRasterizerState = rasterState } });
						lastBiasStrong = wantStrong;
						lastBiasWeak = !wantStrong;
					}
					if (mat.blendMode != lastBlend) {
						configureBlend(blendState, mat.blendMode);
						commands.push({ Kld::Opcode::SetBlendState,
							{ .opSetBlendState = blendState } });
						lastBlend = mat.blendMode;
					}
					emitDraw(item);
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

	// Reset fixed-function state before the fullscreen HDR post-processing resolve (SSAO -> bloom
	// -> ACES tonemap -> FXAA -> dither into the presented display target).
	Kld::OpSetRasterizerState postRaster {};
	postRaster.cullMode = Kld::CullMode::NoCulling;
	postRaster.frontFace = factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise);
	postRaster.polygonMode = Kld::PolygonMode::Fill;
	postRaster.depthBiasEnabled = false;
	postRaster.depthBiasConstantFactor = 0.0f;
	postRaster.depthBiasSlopeFactor = 0.0f;
	postRaster.depthBiasClamp = 0.0f;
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
