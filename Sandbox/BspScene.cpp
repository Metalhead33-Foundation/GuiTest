/**
 * @file BspScene.cpp
 * @brief The BSP level scene: upload once, cull per frame, rewrite one index buffer, draw the
 *        batches.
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
		std::uint16_t height)
{
	auto view = std::unique_ptr<BspScene>(new BspScene());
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

	Lotte::Gfx::RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RGBA8U;
	description.depth = true;
	description.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	description.sampleable = true;
	description.clearColor = glm::fvec4(0.05f, 0.06f, 0.08f, 1.0f);
	view->target_ = Lotte::Gfx::RenderTarget::create(*view->factory_, description);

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
	// The pass's material-surface block carries the per-slot UV transforms, and `uvFor` reads them
	// for every texture sample: zero rows collapse the base colour UV to (0, 0), which reads as a
	// flat, untextured surface. A level has no material description, so the level gets one at the
	// identity default (no transform, texture coordinate set 0).
	view->pass_.setMaterialSurface(
		Lotte::Gfx::materialSurfaceUniforms(Lotte::Material::MaterialDescription {}));

	view->buildVertexBuffer();
	view->loadTextures(io, textureRoot);

	// The camera starts where the level's player entity says, in engine space. The entity's origin
	// is at the player's feet (Quake convention), so the view is lifted to eye height; without
	// that the floor it stands on is edge-on and the lower half of the view is empty. The
	// format's `angle` is degrees counter-clockwise from +X in its own Z-up plane; the engine
	// camera's yaw is measured about +Y from -Z, which is `90 - angle` degrees.
	const glm::vec3 start = view->map_.hasStart ? view->map_.startPosition : glm::vec3(0.0f);
	view->camera_.position = toEngine(start) + glm::vec3(0.0f, kEyeHeight, 0.0f);
	view->camera_.yaw = glm::radians(90.0f - view->map_.startYawDegrees);
	view->camera_.pitch = 0.0f;
	// A level's own lightmaps are not sampled yet (`Plugins/Bsp/README.md` lists that as open).
	// The ambient term stands in for them, and it is set so a surface shows its texture at about
	// its authored brightness - the pass decodes the base colour from sRGB, so the irradiance
	// that returns it unchanged is about one. `ambient * (0.75 + 0.35 * n.y)` gives a wall 0.75
	// and a floor 1.1; the sun then lights what faces it.
	view->frame_.lightDirection = glm::normalize(glm::fvec4(-0.35f, 0.85f, 0.35f, 0.0f));
	view->frame_.lightColour = glm::fvec4(1.2f, 1.16f, 1.08f, 0.0f);
	view->frame_.ambient = glm::fvec4(1.0f, 1.02f, 1.06f, 0.0f);
	view->frame_.shadowParameters = glm::fvec4(0.0f);
	view->surface_.baseColour = glm::fvec4(1.0f);
	Sandbox::log("Bsp: %s, %u vertices (+%u tessellated) in %u drawable surfaces (%u submodels), %zu shaders, %zu textures unresolved",
			stemOf(levelPath).c_str(), unsigned(view->map_.vertices.size()),
			unsigned(view->culler_.extraVertices().size()),
			unsigned(view->culler_.drawableSurfaceCount()),
			unsigned(view->culler_.submodelCount()),
			view->shaders_.size(), view->unresolvedTextures_);
	view->ready_ = true;
	view->progress_.ready = true;
	view->progress_.fraction = 1.0f;
	view->progress_.stage = "Level ready";
	return view;
}

void BspScene::buildVertexBuffer()
{
	vertexData_.emplace(bspLayout());
	const auto pushVertex = [this](const Lotte::Bsp::BspVertex& vertex) {
		const std::uint32_t index = vertexData_->pushVertex();
		const glm::vec3 position = toEngine(vertex.position);
		const glm::vec3 normal = toEngine(vertex.normal);
		const float p[3] { position.x, position.y, position.z };
		const float n[3] { normal.x, normal.y, normal.z };
		// The format's vertex colour is a *light* value (the lightmap sampled at the vertex; the
		// reference only uses it for `nolightmap` surfaces), while the surface pass multiplies its
		// vertex colour into the *albedo*. Writing it as-is darkens and flattens every texture -
		// the map's wood reads as flat near-black - so the channel goes in white; the parsed
		// colour stays in `BspMap::vertices` for a real lightmap/vertex-light path.
		const float c[4] { 1.0f, 1.0f, 1.0f, 1.0f };
		const float uv[2] { vertex.uv.x, vertex.uv.y };
		// The format carries no tangents; a constant one keeps the surface pass's channel list.
		const float tangent[4] { 1.0f, 0.0f, 0.0f, 1.0f };
		// The format's lightmap coordinates are in its 128-texel lightmap image; the engine's
		// texel space is normalised, so they are divided once here. Nothing samples them yet -
		// `Plugins/Bsp/README.md` lists the lightmap read-out as open - but a later pass needs
		// them in the vertex.
		const float lightmap[2] { vertex.lightmapUv.x / 128.0f, vertex.lightmapUv.y / 128.0f };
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
	// The index buffer is sized for the whole level and rewritten every frame from the culler's
	// list: this is the one buffer that changes, and it is the whole per-frame output.
	const std::uint32_t maxIndices = static_cast<std::uint32_t>(culler_.indexCount());
	indexBuffer_.emplace(factory_->createBuffer(
			maxIndices * static_cast<std::uint32_t>(sizeof(std::uint32_t)), Kld::BUFFER_USAGE_INDEX));
	meshView_.vertexBuffer = vertexBuffer_->id();
	meshView_.indexBuffer = indexBuffer_->id();
	meshView_.layout = &vertexData_->vertexLayout().descriptor();
	meshView_.vertexCount = vertexData_->vertexCount();
	meshView_.indexCount = maxIndices;
	meshView_.indexType = Kld::IndexType::Uint32;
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
	// The archive stores a shader's image as a `.tga` or a `.jpg` (a few as `.png`), beside the
	// name the table spells - the name carries no extension.
	static const char* const kExtensions[] { ".tga", ".jpg", ".png" };
	static const char* const kFormats[] { "TGA", "JPEG", "PNG" };

	const auto tryLoad = [&](std::size_t index, const std::string& stem) -> bool {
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
		// A name that is empty or starts with `*` / `{` (special surface) is not a texture.
		if (name.empty() || name.front() == '*' || name.front() == '{') {
			++unresolvedTextures_;
			continue;
		}
		const std::optional<Lotte::Bsp::BspShaderInfo> shader = shaders_.resolve(name);
		if (shader && shader->isSkipped())
			continue;
		bool loaded = false;
		if (shader && !shader->diffuseMap.empty())
			loaded = tryLoad(index, shader->diffuseMap);
		if (!loaded)
			loaded = tryLoad(index, name);
		if (!loaded)
			++unresolvedTextures_;
	}
}

Elv::Util::Frustum BspScene::toLevelSpace(const Elv::Util::Frustum& worldFrustum) noexcept
{
	Elv::Util::Frustum result;
	for (std::size_t side = 0; side < worldFrustum.planes.size(); ++side) {
		const Elv::Util::Plane& plane = worldFrustum.planes[side];
		// A world-space plane `n . x + d` restricted to `x = toEngine(x')` is
		// `(R^T n) . x' + d`: the normal rotates back, the offset does not change.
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
	return pass_.isValid() && meshView_.isValid() && target_.isValid();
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
	++revision_;
}

void BspScene::update(float deltaSeconds)
{
	(void)deltaSeconds;
}

ScenePickResult BspScene::select(glm::fvec2 pixel, glm::fvec2 viewport)
{
	(void)pixel;
	(void)viewport;
	// Picking a level is a ray against the BSP tree, which the plugin does not expose yet; a
	// miss is the honest answer until it does.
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
	camera.setPerspective(camera_.fovY, aspect, 0.5f, 4096.0f);
	frame_.viewProjection = camera.viewProjection();
	frame_.cameraPosition = glm::fvec4(eye, 0.0f);

	// The culler works in the level's own Z-up space, so the frustum and the eye are rotated
	// back into it. Everything downstream of `cull` is in engine space again.
	culler_.cull(toLevelSpace(camera.frustum()), toLevelSpace(eye), drawList_);
	if (drawList_.indices.empty()) {
		triangles_ = 0u;
		drawCount_ = 0u;
		return;
	}
	// One upload per frame: the index list the culling wrote is the whole of what changes.
	indexBuffer_->update(0,
		static_cast<std::uint32_t>(drawList_.indices.size() * sizeof(std::uint32_t)),
		drawList_.indices.data());

	// A render pass is a state change, not a stack: the GUI leaves depth testing off and blending
	// on after the menu/HUD, so the 3D level pass must set opaque depth-tested state explicitly
	// every frame; otherwise batches overwrite each other in texture-index submission order.
	Lotte::CommandBuffer& commands = factory_->commands();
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

	std::size_t recorded = 0u;
	bool cleared = false;
	for (const Lotte::Bsp::BspBatch& batch : drawList_.batches) {
		Lotte::Gfx::MeshDrawRange range;
		range.indexOffset = batch.firstIndex;
		range.indexCount = batch.indexCount;
		Lotte::Gfx::RenderPassOptions options;
		// The first draw of the frame opens the pass with a clear; the rest load it.
		options.clearColor = !cleared;
		options.clearDepth = !cleared;
		cleared = true;
		Kld::HandleId baseColour = 0;
		if (batch.texture < batchTextures_.size())
			baseColour = batchTextures_[batch.texture].handle;
		pass_.record(target_, frame_, surface_, meshView_, range, Kld::HandleId { 0 }, baseColour,
			options);
		++recorded;
	}
	triangles_ = static_cast<std::uint32_t>(drawList_.indices.size() / 3u);
	drawCount_ = recorded;
	++revision_;
}

} // namespace Sandbox

