#include "SceneView.hpp"
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteKaldiContext.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace Sandbox {

namespace {

/// @brief `pi`, so the camera does not pull a shading header in for one constant.
constexpr float kPi = 3.14159265358979323846f;
/// @brief How close to straight up or down the pitch may go, in radians (89 degrees).
constexpr float kPitchLimit = 1.5533431f;
/// @brief The sky the pass clears to.
const glm::fvec4 kSkyColour { 0.42f, 0.47f, 0.55f, 1.0f };
/// @brief Cells along one edge of the reference floor.
constexpr int kFloorCells = 32;
/// @brief World units per floor cell.
constexpr float kCellSize = 64.0f;
/// @brief The two shades the checker alternates between.
const glm::fvec3 kFloorDark { 0.24f, 0.25f, 0.27f };
/// @brief See @ref kFloorDark.
const glm::fvec3 kFloorLight { 0.34f, 0.35f, 0.37f };

/// @brief The vertex layout of the floor *and* of the pipeline that draws it.
///
/// One function, deliberately: the pipeline's vertex descriptor and the mesh's must agree to the
/// byte, and building them in two places is how a mesh ends up carrying a channel the pipeline has
/// no attribute for.
Lotte::Gfx::VertexLayout sceneLayout()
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

} // namespace

glm::fvec3 SceneCamera::forward() const noexcept
{
	const float cosPitch = std::cos(pitch);
	return glm::fvec3(std::sin(yaw) * cosPitch, std::sin(pitch), -std::cos(yaw) * cosPitch);
}

glm::fvec3 SceneCamera::right() const noexcept
{
	return glm::fvec3(std::cos(yaw), 0.0f, std::sin(yaw));
}

glm::fvec3 SceneCamera::up() const noexcept
{
	return glm::cross(right(), forward());
}

void SceneCamera::move(float forwardDistance, float rightDistance, float upDistance) noexcept
{
	position += forward() * forwardDistance;
	position += right() * rightDistance;
	position += glm::fvec3(0.0f, upDistance, 0.0f);
}

void SceneCamera::look(float yawDelta, float pitchDelta) noexcept
{
	yaw = std::remainder(yaw + yawDelta, 2.0f * kPi);
	pitch = std::clamp(pitch + pitchDelta, -kPitchLimit, kPitchLimit);
}

SceneView::SceneView() = default;
SceneView::~SceneView() = default;
SceneView::SceneView(SceneView&&) noexcept = default;
SceneView& SceneView::operator=(SceneView&&) noexcept = default;

bool SceneView::isValid() const noexcept
{
	return pass_.isValid() && meshView_.isValid() && target_.isValid()
		&& (!deferredEnabled_ || (deferredPass_ && deferredPass_->isValid()
			&& deferredHdr_ && deferredHdr_->isValid()));
}

SceneView SceneView::create(Lotte::Gfx::KaldiContext& context, std::uint16_t width,
							std::uint16_t height, bool deferred)
{
	SceneView view;
	view.deferredEnabled_ = deferred;
	view.factory_ = &context.resources();

	Lotte::Gfx::RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RGBA8U;
	description.depth = true;
	description.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	description.sampleable = true;
	description.clearColor = kSkyColour;
	view.target_ = Lotte::Gfx::RenderTarget::create(*view.factory_, description);

	// The pass the engine already ships, over the channels the floor carries.
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	const Lotte::Gfx::VertexLayout layout = sceneLayout();
	const std::span<const Kld::AttributeDescriptor> attributeSpan = layout.attributes();
	const Lotte::Gfx::Pipeline pipeline(
		{ Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
		  Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attributeSpan.begin(), attributeSpan.end()),
		layout.stride());
	view.pass_ = Lotte::Gfx::ForwardPass::create(*view.factory_, pipeline);

	// A checkerboard is the cheapest thing that shows a plane receding to a horizon: no asset, no
	// texture, and every cell edge is a reference point the camera's movement can be read against.
	view.mesh_ = std::make_unique<Lotte::Gfx::MeshData>(layout);
	view.mesh_->openSubmesh();
	const float half = kCellSize * float(kFloorCells) * 0.5f;
	const float cell = kCellSize;
	for (int z = 0; z < kFloorCells; ++z) {
		for (int x = 0; x < kFloorCells; ++x) {
			const glm::fvec3 colour = ((x + z) & 1) == 0 ? kFloorLight : kFloorDark;
			const float x0 = -half + float(x) * cell;
			const float z0 = -half + float(z) * cell;
			const float corners[4][3] { { x0, 0.0f, z0 },
									   { x0 + cell, 0.0f, z0 },
									   { x0 + cell, 0.0f, z0 + cell },
									   { x0, 0.0f, z0 + cell } };
			const std::uint32_t base = static_cast<std::uint32_t>(view.mesh_->vertexCount());
			for (const auto& corner : corners) {
				const float normal[3] { 0.0f, 1.0f, 0.0f };
				const float tangent[4] { 1.0f, 0.0f, 0.0f, 1.0f };
				const float rgba[4] { colour.r, colour.g, colour.b, 1.0f };
				const float uv[2] { 0.0f, 0.0f };
				const float uv1[2] { 0.0f, 0.0f };
				const std::uint32_t index = view.mesh_->pushVertex();
				view.mesh_->setVertexChannel(index, Lotte::Gfx::VertexChannel::Position,
											 std::span<const float>(corner, 3));
				view.mesh_->setVertexChannel(index, Lotte::Gfx::VertexChannel::Normal,
											 std::span<const float>(normal, 3));
				view.mesh_->setVertexChannel(index, Lotte::Gfx::VertexChannel::Tangent,
											 std::span<const float>(tangent, 4));
				view.mesh_->setVertexChannel(index, Lotte::Gfx::VertexChannel::Colour0,
											 std::span<const float>(rgba, 4));
				view.mesh_->setVertexChannel(index, Lotte::Gfx::VertexChannel::TexCoord0,
											 std::span<const float>(uv, 2));
				view.mesh_->setVertexChannel(index, Lotte::Gfx::VertexChannel::TexCoord1,
											 std::span<const float>(uv1, 2));
			}
			view.mesh_->pushIndex(base + 0);
			view.mesh_->pushIndex(base + 1);
			view.mesh_->pushIndex(base + 2);
			view.mesh_->pushIndex(base + 0);
			view.mesh_->pushIndex(base + 2);
			view.mesh_->pushIndex(base + 3);
		}
	}
	view.mesh_->closeSubmesh();
	view.uploaded_ = Lotte::Gfx::uploadMesh(view.factory_->commands(), *view.mesh_);
	view.meshView_ = view.uploaded_.view(*view.mesh_);
	if (!view.meshView_.isValid()) {
		view.error_ = "the reference floor produced no drawable geometry";
		return view;
	}
	view.triangles_ = kFloorCells * kFloorCells * 2u;

	// A key light and a little ambient: the floor's checks read as a plane without either being
	// invented content.
	view.surface_.baseColour = glm::fvec4(1.0f);
	view.frame_.lightDirection = glm::normalize(glm::fvec4(-0.4f, 0.85f, 0.3f, 0.0f));
	view.frame_.lightColour = glm::fvec4(1.6f, 1.55f, 1.45f, 0.0f);
	view.frame_.ambient = glm::fvec4(0.30f, 0.32f, 0.36f, 0.0f);
	view.frame_.shadowParameters = glm::fvec4(0.0f);
	if (view.deferredEnabled_) {
		view.deferredPass_ = std::make_unique<Lotte::Gfx::DeferredPass>(
			Lotte::Gfx::DeferredPass::create(*view.factory_, width, height));
		Lotte::Gfx::HdrChainDescription hdrDesc;
		hdrDesc.width = width;
		hdrDesc.height = height;
		hdrDesc.outputFormat = Kld::TextureFormat::RGBA8U;
		hdrDesc.antialias = Lotte::Gfx::AntialiasMode::None;
		hdrDesc.aoEnabled = false;
		view.deferredHdr_ = std::make_unique<Lotte::Gfx::HdrChain>(
			Lotte::Gfx::HdrChain::create(*view.factory_, hdrDesc));
		view.deferredGrade_.exposure = 1.0f;
		view.deferredGrade_.toneMap = Lotte::Gfx::ToneMap::Aces;
		view.deferredGrade_.outputSrgb = true;
		view.deferredGrade_.lutEnabled = false;
	}
	return view;
}

void SceneView::resize(std::uint16_t width, std::uint16_t height)
{
	if (width == 0 || height == 0 || factory_ == nullptr)
		return;
	Lotte::Gfx::RenderTargetDescription description = target_.description();
	description.width = width;
	description.height = height;
	target_ = Lotte::Gfx::RenderTarget::create(*factory_, description);
	if (deferredEnabled_) {
		deferredPass_ = std::make_unique<Lotte::Gfx::DeferredPass>(
			Lotte::Gfx::DeferredPass::create(*factory_, width, height));
		Lotte::Gfx::HdrChainDescription hdrDesc;
		hdrDesc.width = width;
		hdrDesc.height = height;
		hdrDesc.outputFormat = Kld::TextureFormat::RGBA8U;
		hdrDesc.antialias = Lotte::Gfx::AntialiasMode::None;
		hdrDesc.aoEnabled = false;
		deferredHdr_ = std::make_unique<Lotte::Gfx::HdrChain>(
			Lotte::Gfx::HdrChain::create(*factory_, hdrDesc));
	}
	++revision_;
}

void SceneView::render()
{
	if (!isValid())
		throw std::logic_error("SceneView: the view is invalid");
	Lotte::Gfx::Camera camera(factory_->conventions());
	const glm::fvec3 eye = camera_.position;
	camera.lookAt(eye, eye + camera_.forward(), camera_.up());
	const float aspect =
		float(target_.width()) / float(target_.height() > 0 ? target_.height() : 1);
	camera.setPerspective(camera_.fovY, aspect, 0.5f, 16384.0f);
	frame_.viewProjection = camera.viewProjection();
	frame_.cameraPosition = glm::fvec4(eye, 0.0f);

	Lotte::Gfx::MeshDrawRange range;
	range.indexCount = meshView_.indexCount;
	if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()
		&& deferredHdr_ && deferredHdr_->isValid()) {
		Lotte::Gfx::DeferredDraw dd;
		dd.mesh = meshView_;
		dd.range = range;
		dd.cull = Kld::CullMode::NoCulling;
		dd.surface.baseColour = surface_.baseColour;
		dd.surface.mrEmissive = glm::fvec4(0.0f, 0.85f, 1.0f, 1.0f);
		deferredPass_->recordGeometry(std::span<const Lotte::Gfx::DeferredDraw>(&dd, 1u), camera, true);
		Lotte::Gfx::DeferredLightingSettings lSettings;
		lSettings.camera = camera;
		lSettings.sun.directional.direction = glm::vec3(frame_.lightDirection);
		lSettings.sun.directional.colour = glm::vec3(frame_.lightColour);
		lSettings.sun.ambient = glm::vec3(frame_.ambient);
		lSettings.clearColor = glm::vec3(kSkyColour);
		deferredPass_->recordLighting(lSettings);
		Lotte::CommandBuffer& commands = factory_->commands();
		Kld::OpSetRasterizerState raster {};
		raster.cullMode = Kld::CullMode::NoCulling;
		raster.frontFace = factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise);
		raster.polygonMode = Kld::PolygonMode::Fill;
		commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = raster } });
		Kld::OpSetDepthStencilState depthOff {};
		depthOff.depthTestEnabled = false;
		depthOff.depthWriteEnabled = false;
		depthOff.depthCompare = Kld::CompareOp::AlwaysPass;
		commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = depthOff } });
		Kld::OpSetBlendState blendOff {};
		blendOff.enabled = false;
		blendOff.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
		commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blendOff } });
		Lotte::Gfx::HdrSceneInputs inputs;
		inputs.colour = deferredPass_->litImageHandle();
		inputs.depth = deferredPass_->depthImageHandle();
		inputs.normal = deferredPass_->gbuffer().colorImage(1).id();
		inputs.ambient = deferredPass_->ambientImageHandle();
		deferredHdr_->resolveWithInputs(inputs, deferredGrade_, target_, 0,
			glm::inverse(camera.canonicalViewProjection()), eye);
		return;
	}

	Lotte::Gfx::RenderPassOptions options;
	options.clearColor = true;
	options.clearDepth = true;
	pass_.record(target_, frame_, surface_, meshView_, range, Kld::HandleId { 0 }, options);
}

} // namespace Sandbox
