#include <Lotte/GFX/LteDebugDraw.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <unordered_set>

namespace Lotte {
namespace Gfx {

namespace {

constexpr std::uint32_t kBoxEdges[12][2] = {
	{ 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, // X edges
	{ 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, // Y edges
	{ 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 }, // Z edges
};

std::string settingKey(std::string_view prefix, std::string_view suffix) {
	std::string key(prefix);
	key.append(suffix);
	return key;
}

void buildOrthonormalBasis(glm::fvec3 axis, glm::fvec3& tangent, glm::fvec3& bitangent) noexcept {
	const float len = glm::length(axis);
	const glm::fvec3 n = len > 1e-6f ? axis / len : glm::fvec3(0.0f, 1.0f, 0.0f);
	const glm::fvec3 ref = std::fabs(n.y) < 0.9f
		? glm::fvec3(0.0f, 1.0f, 0.0f) : glm::fvec3(1.0f, 0.0f, 0.0f);
	tangent = glm::normalize(glm::cross(ref, n));
	bitangent = glm::normalize(glm::cross(n, tangent));
}

void emitCircle(DebugDrawBuffer& buffer, glm::fvec3 centre, glm::fvec3 uAxis, glm::fvec3 vAxis,
	float radius, std::uint32_t segments, glm::fvec4 colour, DebugDrawDepthMode mode) {
	const std::uint32_t count = std::max<std::uint32_t>(segments, 4u);
	const float step = glm::two_pi<float>() / static_cast<float>(count);
	glm::fvec3 prev = centre + uAxis * radius;
	for (std::uint32_t i = 1; i <= count; ++i) {
		const float angle = static_cast<float>(i) * step;
		const glm::fvec3 next = centre + (uAxis * std::cos(angle) + vAxis * std::sin(angle)) * radius;
		buffer.line(prev, next, colour, mode);
		prev = next;
	}
}

void emitCross(DebugDrawBuffer& buffer, glm::fvec3 centre, float halfSize,
	glm::fvec4 colour, DebugDrawDepthMode mode) {
	buffer.line(centre - glm::fvec3(halfSize, 0.0f, 0.0f),
		centre + glm::fvec3(halfSize, 0.0f, 0.0f), colour, mode);
	buffer.line(centre - glm::fvec3(0.0f, halfSize, 0.0f),
		centre + glm::fvec3(0.0f, halfSize, 0.0f), colour, mode);
	buffer.line(centre - glm::fvec3(0.0f, 0.0f, halfSize),
		centre + glm::fvec3(0.0f, 0.0f, halfSize), colour, mode);
}

struct DebugDrawLayout {
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	Kld::UniformBufferBindingLayout uniforms { 0, 80u, Kld::ShaderStage::Vertex };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

void registerDebugDrawSettings(Elv::Util::RuntimeSettings& settings, std::string_view prefix) {
	const std::uint32_t flags = Elv::Util::settingFlag(Elv::Util::SettingFlag::Archive);
	(void)settings.declare(settingKey(prefix, "enabled"), true, flags,
		"Master toggle for immediate 3D debug draw.");
	(void)settings.declare(settingKey(prefix, "depth_tested"), true, flags,
		"Toggle depth-tested debug-draw primitives.");
	(void)settings.declare(settingKey(prefix, "overlay"), true, flags,
		"Toggle overlay/x-ray debug-draw primitives.");
	(void)settings.declare(settingKey(prefix, "labels"), true, flags,
		"Toggle world-space debug-draw text labels.");
}

DebugDrawSettings readDebugDrawSettings(const Elv::Util::RuntimeSettings& settings,
	std::string_view prefix) {
	DebugDrawSettings out;
	out.enabled = settings.getBool(settingKey(prefix, "enabled"), true);
	out.depthTestedEnabled = settings.getBool(settingKey(prefix, "depth_tested"), true);
	out.overlayEnabled = settings.getBool(settingKey(prefix, "overlay"), true);
	out.labelsEnabled = settings.getBool(settingKey(prefix, "labels"), true);
	return out;
}

void DebugDrawBuffer::clear() noexcept {
	depthTested_.clear();
	overlay_.clear();
	labels_.clear();
}

void DebugDrawBuffer::line(glm::fvec3 a, glm::fvec3 b, glm::fvec4 colour, DebugDrawDepthMode mode) {
	auto& bucket = mode == DebugDrawDepthMode::Overlay ? overlay_ : depthTested_;
	bucket.push_back(DebugLineVertex { a, colour });
	bucket.push_back(DebugLineVertex { b, colour });
}

void DebugDrawBuffer::axes(const glm::mat4& transform, float length, DebugDrawDepthMode mode) {
	const glm::fvec3 origin(transform[3]);
	const glm::fvec3 xAxis = glm::fvec3(transform[0]) * length;
	const glm::fvec3 yAxis = glm::fvec3(transform[1]) * length;
	const glm::fvec3 zAxis = glm::fvec3(transform[2]) * length;
	line(origin, origin + xAxis, glm::fvec4(1.0f, 0.2f, 0.2f, 1.0f), mode);
	line(origin, origin + yAxis, glm::fvec4(0.2f, 1.0f, 0.2f, 1.0f), mode);
	line(origin, origin + zAxis, glm::fvec4(0.2f, 0.4f, 1.0f, 1.0f), mode);
}

void DebugDrawBuffer::aabb(const Elv::Util::Aabb& box, glm::fvec4 colour, DebugDrawDepthMode mode) {
	if (box.isEmpty()) return;
	const auto corners = box.corners();
	for (const auto& edge : kBoxEdges) {
		line(corners[edge[0]], corners[edge[1]], colour, mode);
	}
}

void DebugDrawBuffer::obb(const Elv::Util::Obb& box, glm::fvec4 colour, DebugDrawDepthMode mode) {
	if (box.isEmpty()) return;
	std::array<glm::fvec3, 8> corners {};
	for (int i = 0; i < 8; ++i) {
		const float sx = (i & 1) ? box.halfExtent.x : -box.halfExtent.x;
		const float sy = (i & 2) ? box.halfExtent.y : -box.halfExtent.y;
		const float sz = (i & 4) ? box.halfExtent.z : -box.halfExtent.z;
		corners[static_cast<std::size_t>(i)] =
			box.centre + box.axes[0] * sx + box.axes[1] * sy + box.axes[2] * sz;
	}
	for (const auto& edge : kBoxEdges) {
		line(corners[edge[0]], corners[edge[1]], colour, mode);
	}
}

void DebugDrawBuffer::sphere(const Elv::Util::Sphere& s, glm::fvec4 colour,
	std::uint32_t segments, DebugDrawDepthMode mode) {
	if (s.isEmpty() || s.radius <= 0.0f) return;
	emitCircle(*this, s.centre, glm::fvec3(1, 0, 0), glm::fvec3(0, 1, 0), s.radius, segments, colour, mode);
	emitCircle(*this, s.centre, glm::fvec3(1, 0, 0), glm::fvec3(0, 0, 1), s.radius, segments, colour, mode);
	emitCircle(*this, s.centre, glm::fvec3(0, 1, 0), glm::fvec3(0, 0, 1), s.radius, segments, colour, mode);
}

void DebugDrawBuffer::capsule(const Elv::Util::Capsule& c, glm::fvec4 colour,
	std::uint32_t segments, DebugDrawDepthMode mode) {
	if (c.isEmpty() || c.radius <= 0.0f) return;
	const glm::fvec3 diff = c.end - c.start;
	const float len = glm::length(diff);
	if (len <= 1e-6f) {
		sphere(Elv::Util::Sphere { c.start, c.radius }, colour, segments, mode);
		return;
	}
	const glm::fvec3 axis = diff / len;
	glm::fvec3 u {};
	glm::fvec3 v {};
	buildOrthonormalBasis(axis, u, v);
	emitCircle(*this, c.start, u, v, c.radius, segments, colour, mode);
	emitCircle(*this, c.end, u, v, c.radius, segments, colour, mode);
	line(c.start + u * c.radius, c.end + u * c.radius, colour, mode);
	line(c.start - u * c.radius, c.end - u * c.radius, colour, mode);
	line(c.start + v * c.radius, c.end + v * c.radius, colour, mode);
	line(c.start - v * c.radius, c.end - v * c.radius, colour, mode);

	const std::uint32_t arcSteps = std::max<std::uint32_t>(segments / 2u, 4u);
	const float step = glm::pi<float>() / static_cast<float>(arcSteps);
	const auto emitArc = [&](glm::fvec3 centre, glm::fvec3 capDir, glm::fvec3 radial) {
		glm::fvec3 prev = centre + radial * c.radius;
		for (std::uint32_t i = 1; i <= arcSteps; ++i) {
			const float angle = static_cast<float>(i) * step;
			const glm::fvec3 next = centre
				+ (radial * std::cos(angle) + capDir * std::sin(angle)) * c.radius;
			line(prev, next, colour, mode);
			prev = next;
		}
	};
	emitArc(c.start, -axis, u);
	emitArc(c.start, -axis, v);
	emitArc(c.end, axis, u);
	emitArc(c.end, axis, v);
}

void DebugDrawBuffer::frustum(const glm::mat4& inverseCanonicalViewProjection,
	glm::fvec4 colour, DebugDrawDepthMode mode) {
	std::array<glm::fvec3, 8> corners {};
	for (int i = 0; i < 8; ++i) {
		const float x = (i & 1) ? 1.0f : -1.0f;
		const float y = (i & 2) ? 1.0f : -1.0f;
		const float z = (i & 4) ? 1.0f : 0.0f;
		const glm::fvec4 world = inverseCanonicalViewProjection * glm::fvec4(x, y, z, 1.0f);
		if (std::fabs(world.w) <= 1e-6f) return;
		corners[static_cast<std::size_t>(i)] = glm::fvec3(world) / world.w;
	}
	for (const auto& edge : kBoxEdges) {
		line(corners[edge[0]], corners[edge[1]], colour, mode);
	}
}

void DebugDrawBuffer::cone(glm::fvec3 apex, glm::fvec3 direction, float length,
	float halfAngleRadians, glm::fvec4 colour, std::uint32_t segments, DebugDrawDepthMode mode) {
	if (length <= 0.0f) return;
	const float clampedAngle = std::clamp(halfAngleRadians, 0.01f, glm::half_pi<float>() - 0.01f);
	const float dirLen = glm::length(direction);
	const glm::fvec3 dir = dirLen > 1e-6f ? direction / dirLen : glm::fvec3(0.0f, -1.0f, 0.0f);
	glm::fvec3 u {};
	glm::fvec3 v {};
	buildOrthonormalBasis(dir, u, v);
	const float radius = std::tan(clampedAngle) * length;
	const glm::fvec3 baseCentre = apex + dir * length;
	emitCircle(*this, baseCentre, u, v, radius, segments, colour, mode);
	line(apex, baseCentre + u * radius, colour, mode);
	line(apex, baseCentre - u * radius, colour, mode);
	line(apex, baseCentre + v * radius, colour, mode);
	line(apex, baseCentre - v * radius, colour, mode);
}

void DebugDrawBuffer::ray(const Elv::Util::Ray& r, float length,
	glm::fvec4 colour, DebugDrawDepthMode mode) {
	if (length <= 0.0f) return;
	const float dirLen = glm::length(r.direction);
	const glm::fvec3 dir = dirLen > 1e-6f ? r.direction / dirLen : glm::fvec3(0.0f, 0.0f, -1.0f);
	const glm::fvec3 tip = r.origin + dir * length;
	line(r.origin, tip, colour, mode);
	glm::fvec3 u {};
	glm::fvec3 v {};
	buildOrthonormalBasis(dir, u, v);
	const float head = length * 0.1f;
	line(tip, tip - dir * head + u * (head * 0.5f), colour, mode);
	line(tip, tip - dir * head - u * (head * 0.5f), colour, mode);
	line(tip, tip - dir * head + v * (head * 0.5f), colour, mode);
	line(tip, tip - dir * head - v * (head * 0.5f), colour, mode);
}

void DebugDrawBuffer::skeleton(const Scene::SceneSkinNode& skin, glm::fvec4 boneColour,
	glm::fvec4 jointColour, float jointSize, DebugDrawDepthMode mode) {
	const auto& joints = skin.joints();
	std::unordered_set<const Scene::SceneNode*> jointSet;
	jointSet.reserve(joints.size());
	for (const auto& joint : joints) {
		if (joint != nullptr) {
			joint->refreshWorldTransform();
			jointSet.insert(joint.get());
		}
	}
	for (const auto& joint : joints) {
		if (joint == nullptr) continue;
		const glm::fvec3 pos(joint->worldMatrix()[3]);
		if (jointSize > 0.0f) {
			emitCross(*this, pos, jointSize, jointColour, mode);
		}
		const Scene::SceneNode* parent = joint->parent();
		if (parent != nullptr && jointSet.find(parent) != jointSet.end()) {
			const glm::fvec3 parentPos(parent->worldMatrix()[3]);
			line(parentPos, pos, boneColour, mode);
		}
	}
}

void DebugDrawBuffer::lightGizmo(const Material::PunctualLight& light, glm::fvec4 colour,
	DebugDrawDepthMode mode) {
	emitCross(*this, light.position, 0.15f, colour, mode);
	if (light.kind == Material::LightKind::Spot) {
		const float range = light.range > 0.0f ? light.range : 5.0f;
		cone(light.position, light.direction, range, light.outerConeRadians, colour, 16u, mode);
	} else if (light.range > 0.0f) {
		sphere(Elv::Util::Sphere { light.position, light.range }, colour, 16u, mode);
	}
}

void DebugDrawBuffer::probeGrid(const Material::IrradianceProbeGrid& grid, glm::fvec4 boundsColour,
	glm::fvec4 probeColour, float probeSize, DebugDrawDepthMode mode) {
	if (!grid.isValid()) return;
	aabb(Elv::Util::Aabb { grid.minimum(), grid.maximum() }, boundsColour, mode);
	const glm::uvec3 counts = grid.counts();
	const glm::fvec3 span = grid.maximum() - grid.minimum();
	for (std::uint32_t z = 0; z < counts.z; ++z) {
		for (std::uint32_t y = 0; y < counts.y; ++y) {
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				const float tx = counts.x > 1 ? float(x) / float(counts.x - 1u) : 0.5f;
				const float ty = counts.y > 1 ? float(y) / float(counts.y - 1u) : 0.5f;
				const float tz = counts.z > 1 ? float(z) / float(counts.z - 1u) : 0.5f;
				const glm::fvec3 p = grid.minimum() + span * glm::fvec3(tx, ty, tz);
				emitCross(*this, p, probeSize, probeColour, mode);
			}
		}
	}
}

void DebugDrawBuffer::label(glm::fvec3 worldPosition, std::string text, glm::fvec4 colour,
	float scale, DebugDrawDepthMode mode) {
	labels_.push_back(DebugTextLabel { worldPosition, std::move(text), colour, scale, mode });
}

std::vector<ProjectedDebugLabel> DebugDrawBuffer::projectLabels(const Camera& camera,
	glm::fvec2 viewportSize) const {
	const glm::mat4 vp = camera.canonicalViewProjection();
	std::vector<ProjectedDebugLabel> out;
	out.reserve(labels_.size());
	for (const DebugTextLabel& item : labels_) {
		ProjectedDebugLabel projected;
		projected.text = item.text;
		projected.colour = item.colour;
		projected.scale = item.scale;
		projected.mode = item.mode;
		const glm::fvec4 clip = vp * glm::fvec4(item.worldPosition, 1.0f);
		if (clip.w > 1e-5f) {
			const glm::fvec3 ndc = glm::fvec3(clip) / clip.w;
			projected.clipDepth = ndc.z;
			projected.screenPosition = glm::fvec2(
				(ndc.x * 0.5f + 0.5f) * viewportSize.x,
				(0.5f - ndc.y * 0.5f) * viewportSize.y);
			projected.visible = ndc.z >= 0.0f && ndc.z <= 1.0f
				&& ndc.x >= -1.0f && ndc.x <= 1.0f
				&& ndc.y >= -1.0f && ndc.y <= 1.0f;
		}
		out.push_back(std::move(projected));
	}
	return out;
}

// ---------------------------------------------------------------------------
// DebugDrawPass
// ---------------------------------------------------------------------------

DebugDrawPass::DebugDrawPass() = default;
DebugDrawPass::~DebugDrawPass() = default;
DebugDrawPass::DebugDrawPass(DebugDrawPass&&) noexcept = default;
DebugDrawPass& DebugDrawPass::operator=(DebugDrawPass&&) noexcept = default;

DebugDrawPass DebugDrawPass::create(ResourceFactory& factory) {
	DebugDrawPass pass;
	pass.factory_ = &factory;
	const EmbeddedShader& vs = embeddedShader("debug_line.vert");
	const EmbeddedShader& fs = embeddedShader("debug_line.frag");
	const VertexLayout vertexLayout = VertexLayoutBuilder {}
		.with(VertexChannel::Position, Kld::PrimitiveType::F32x3)
		.with(VertexChannel::Colour0, Kld::PrimitiveType::F32x4)
		.build();
	pass.pipeline_ = Pipeline(
		{ ShaderBinary(vs.stage, vs.wordSpan()), ShaderBinary(fs.stage, fs.wordSpan()) },
		vertexLayout.attributes(), vertexLayout.stride());

	auto layout = std::make_shared<DebugDrawLayout>();
	layout->binaries = pass.pipeline_.shaderDescriptors();
	layout->vertexInput = pass.pipeline_.vertexInput();
	layout->binding.uniformBuffers = &layout->uniforms;
	layout->binding.uniformBufferCount = 1;
	factory.retain(layout);
	pass.pipelineHandle_ = factory.createPipeline("LotteDebugDraw",
		layout->binaries.data(), static_cast<std::uint32_t>(layout->binaries.size()),
		&layout->vertexInput, &layout->binding);
	return pass;
}

void DebugDrawPass::record(const RenderTarget& target, const Camera& camera,
	const DebugDrawBuffer& buffer, const DebugDrawSettings& settings, glm::fvec3 worldOrigin) {
	if (!isValid() || factory_ == nullptr || !target.isValid()) {
		throw std::logic_error("DebugDrawPass: pass or target is invalid");
	}
	if (!settings.enabled) return;

	const auto depthSpan = settings.depthTestedEnabled
		? buffer.depthTestedVertices() : std::span<const DebugLineVertex> {};
	const auto overlaySpan = settings.overlayEnabled
		? buffer.overlayVertices() : std::span<const DebugLineVertex> {};
	const std::size_t totalVerts = depthSpan.size() + overlaySpan.size();
	if (totalVerts == 0u) return;

	vertexData_ = std::make_shared<std::vector<DebugLineVertex>>();
	vertexData_->reserve(totalVerts);
	vertexData_->insert(vertexData_->end(), depthSpan.begin(), depthSpan.end());
	vertexData_->insert(vertexData_->end(), overlaySpan.begin(), overlaySpan.end());
	vertexBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(vertexData_->size() * sizeof(DebugLineVertex)),
		Kld::BUFFER_USAGE_VERTEX, vertexData_->data(), vertexData_);

	uniformData_ = std::make_shared<Uniforms>();
	uniformData_->viewProjection = camera.viewProjection();
	uniformData_->worldOrigin = glm::fvec4(worldOrigin, 0.0f);
	uniformBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(), uniformData_);

	CommandBuffer& commands = factory_->commands();
	RenderPassOptions passOptions;
	passOptions.clearColor = false;
	passOptions.clearDepth = false;
	passOptions.storeColor = true;
	passOptions.storeDepth = true;
	RenderPassScope scope = target.beginPass(commands, passOptions);

	const ClipSpaceConventions conventions = factory_->conventions();
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = conventions.halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
		0.0f, 1.0f);

	Kld::OpSetRasterizerState raster {};
	raster.cullMode = Kld::CullMode::NoCulling;
	raster.frontFace = conventions.frontFace(Kld::FrontFace::CounterClockwise);
	raster.polygonMode = Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = raster } });

	Kld::OpSetBlendState blend {};
	blend.enabled = true;
	blend.srcColor = Kld::BlendFactor::SrcAlpha;
	blend.dstColor = Kld::BlendFactor::OneMinusSrcAlpha;
	blend.colorOp = Kld::BlendOp::Add;
	blend.srcAlpha = Kld::BlendFactor::One;
	blend.dstAlpha = Kld::BlendFactor::OneMinusSrcAlpha;
	blend.alphaOp = Kld::BlendOp::Add;
	blend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blend } });

	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipelineHandle_.id() } } });
	commands.push({ Kld::Opcode::BindVertexBuffer,
		{ .opBindVertexBuffer = { 0, vertexBuffer_.id(), 0, 0, 0 } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniformBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });

	const float thickness = std::max(settings.lineThickness, 1.0f);
	if (!depthSpan.empty()) {
		Kld::OpSetDepthStencilState depth {};
		depth.depthTestEnabled = target.description().depth;
		depth.depthWriteEnabled = false;
		depth.depthCompare = Kld::CompareOp::LessOrEqual;
		depth.stencilTestEnabled = false;
		commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = depth } });
		commands.push({ Kld::Opcode::DrawLines,
			{ .opDrawLines = { 0u, static_cast<std::uint32_t>(depthSpan.size()), thickness } } });
	}
	if (!overlaySpan.empty()) {
		Kld::OpSetDepthStencilState depth {};
		depth.depthTestEnabled = false;
		depth.depthWriteEnabled = false;
		depth.depthCompare = Kld::CompareOp::AlwaysPass;
		depth.stencilTestEnabled = false;
		commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = depth } });
		commands.push({ Kld::Opcode::DrawLines,
			{ .opDrawLines = { static_cast<std::uint32_t>(depthSpan.size()),
				static_cast<std::uint32_t>(overlaySpan.size()), thickness } } });
	}
}

} // namespace Gfx
} // namespace Lotte
