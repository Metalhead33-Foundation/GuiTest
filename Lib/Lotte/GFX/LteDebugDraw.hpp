#ifndef LTEDEBUGDRAW_HPP
#define LTEDEBUGDRAW_HPP
/**
 * @file LteDebugDraw.hpp
 * @brief Batch-recorded immediate 3D debug primitives, world-space labels, and `RuntimeSettings` toggles.
 *
 * Records wireframe lines into two independent depth buckets — @ref Lotte::Gfx::DebugDrawDepthMode::DepthTested
 * and @ref Lotte::Gfx::DebugDrawDepthMode::Overlay — plus projected world-space text labels that a caller hands
 * to `Text::TextRenderer` or a GUI overlay.
 *
 * @section lte_debug_draw_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Bounding volumes & rays | `Elv::Util::Aabb`, `Obb`, `Sphere`, `Capsule`, `Ray` | Duplicate geometry structs |
 * | Toggle cvars | `Elv::Util::RuntimeSettings` | A private debug flag singleton |
 * | Line draw command | `Kld::Opcode::DrawLines` | Emulated line quads |
 * | Camera projection | `Gfx::Camera` (`canonicalViewProjection`, `viewProjection`) | Manual matrix math |
 * | Render pass bracket | `Gfx::RenderTarget`, `RenderPassScope` | Raw pass commands |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <Lotte/Scene/LteSceneSkin.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gfx {

/// @brief Depth-testing mode for a debug-draw primitive or label.
enum class DebugDrawDepthMode : std::uint8_t {
	DepthTested, ///< Tested against the scene depth buffer (`LessOrEqual`, depth write off).
	Overlay,     ///< X-ray mode drawn over scene geometry (depth test and write off).
};

/// @brief One vertex in a debug-draw line list (`POSITION` F32x3 + `COLOR0` F32x4).
struct DebugLineVertex {
	glm::fvec3 position { 0.0f }; ///< World-space endpoint position.
	glm::fvec4 colour { 1.0f };   ///< Linear RGBA colour.
};
static_assert(sizeof(DebugLineVertex) == 28, "DebugLineVertex must stay tightly packed (28 B)");

/// @brief World-space 3D text label queued alongside wireframe primitives.
struct DebugTextLabel {
	glm::fvec3 worldPosition { 0.0f };                 ///< World-space anchor point.
	std::string text;                                  ///< UTF-8 label caption.
	glm::fvec4 colour { 1.0f };                        ///< Linear RGBA tint.
	float scale = 1.0f;                                ///< Caller-interpreted scale factor.
	DebugDrawDepthMode mode = DebugDrawDepthMode::Overlay; ///< Requested depth mode.
};

/// @brief Screen-projected debug text label returned by @ref DebugDrawBuffer::projectLabels.
struct ProjectedDebugLabel {
	glm::fvec2 screenPosition { 0.0f };                ///< Top-left pixel coordinate.
	float clipDepth = 0.0f;                            ///< Canonical `[0, 1]` clip depth.
	std::string text;                                  ///< UTF-8 label caption.
	glm::fvec4 colour { 1.0f };                        ///< Linear RGBA tint.
	float scale = 1.0f;                                ///< Scale factor copied from input.
	DebugDrawDepthMode mode = DebugDrawDepthMode::Overlay; ///< Requested depth mode.
	bool visible = false;                              ///< True when in front of the camera and inside view bounds.
};

/// @brief Runtime toggles controlling which debug-draw buckets render.
struct DebugDrawSettings {
	bool enabled = true;            ///< Master switch for all debug-draw rendering.
	bool depthTestedEnabled = true; ///< Draw depth-tested wireframe primitives.
	bool overlayEnabled = true;     ///< Draw overlay / x-ray wireframe primitives.
	bool labelsEnabled = true;      ///< Expose/project queued world-space labels.
	float lineThickness = 1.0f;     ///< Thickness passed to `Kld::Opcode::DrawLines`.
};

/**
 * @brief Registers debug-draw toggle settings (`enabled`, `depth_tested`, `overlay`, `labels`)
 *        under @p prefix in @p settings.
 * @param settings Target runtime settings registry.
 * @param prefix Setting name prefix (default `"debug.draw."`).
 */
MH_LOTTE_API void registerDebugDrawSettings(Elv::Util::RuntimeSettings& settings,
	std::string_view prefix = "debug.draw.");

/**
 * @brief Reads current debug-draw toggle flags from @p settings.
 * @param settings Source runtime settings registry.
 * @param prefix Setting name prefix matching @ref registerDebugDrawSettings.
 * @return Settings populated from the registry (defaults when unset).
 */
[[nodiscard]] MH_LOTTE_API DebugDrawSettings readDebugDrawSettings(
	const Elv::Util::RuntimeSettings& settings, std::string_view prefix = "debug.draw.");

/**
 * @class DebugDrawBuffer
 * @brief CPU accumulator of immediate-mode 3D debug lines and world-space labels.
 */
class MH_LOTTE_API DebugDrawBuffer {
public:
	/** @brief Removes all queued lines and labels. */
	void clear() noexcept;

	/** @brief Emits one line segment from @p a to @p b. */
	void line(glm::fvec3 a, glm::fvec3 b, glm::fvec4 colour,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Emits RGB X/Y/Z axis rods for @p transform of length @p length. */
	void axes(const glm::mat4& transform, float length = 1.0f,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Emits the 12 wireframe edges of an axis-aligned bounding box. */
	void aabb(const Elv::Util::Aabb& box, glm::fvec4 colour,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Emits the 12 wireframe edges of an oriented bounding box. */
	void obb(const Elv::Util::Obb& box, glm::fvec4 colour,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Emits three orthogonal wireframe great circles for @p sphere. */
	void sphere(const Elv::Util::Sphere& sphere, glm::fvec4 colour,
		std::uint32_t segments = 16u, DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Emits end rings, side rails, and hemisphere arcs for @p capsule. */
	void capsule(const Elv::Util::Capsule& capsule, glm::fvec4 colour,
		std::uint32_t segments = 12u, DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/**
	 * @brief Emits the 12 edges of a canonical `[0, 1]` clip-space frustum.
	 * @param inverseCanonicalViewProjection Inverse of `Camera::canonicalViewProjection()`.
	 * @param colour Wireframe colour.
	 * @param mode Depth mode.
	 */
	void frustum(const glm::mat4& inverseCanonicalViewProjection, glm::fvec4 colour,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Emits a wireframe cone originating at @p apex along @p direction. */
	void cone(glm::fvec3 apex, glm::fvec3 direction, float length, float halfAngleRadians,
		glm::fvec4 colour, std::uint32_t segments = 12u,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Emits a ray shaft with arrowhead ticks. */
	void ray(const Elv::Util::Ray& ray, float length, glm::fvec4 colour,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/**
	 * @brief Emits bone segments and joint crosses for a @ref Scene::SceneSkinNode.
	 * @param skin Skin node whose joints are queried (world transforms are refreshed).
	 * @param boneColour Colour of parent-to-child bone segments.
	 * @param jointColour Colour of per-joint 3-axis crosses.
	 * @param jointSize Half-size of each joint cross.
	 * @param mode Depth mode (defaults to @ref DebugDrawDepthMode::Overlay).
	 */
	void skeleton(const Scene::SceneSkinNode& skin, glm::fvec4 boneColour,
		glm::fvec4 jointColour = glm::fvec4(1.0f, 0.85f, 0.2f, 1.0f), float jointSize = 0.03f,
		DebugDrawDepthMode mode = DebugDrawDepthMode::Overlay);

	/** @brief Emits a gizmo for a point or spot @ref Material::PunctualLight. */
	void lightGizmo(const Material::PunctualLight& light, glm::fvec4 colour,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Emits the outer bounds and individual probe markers for an @ref Material::IrradianceProbeGrid. */
	void probeGrid(const Material::IrradianceProbeGrid& grid, glm::fvec4 boundsColour,
		glm::fvec4 probeColour = glm::fvec4(0.2f, 0.9f, 1.0f, 1.0f), float probeSize = 0.05f,
		DebugDrawDepthMode mode = DebugDrawDepthMode::DepthTested);

	/** @brief Queues a world-space 3D text label. */
	void label(glm::fvec3 worldPosition, std::string text, glm::fvec4 colour = glm::fvec4(1.0f),
		float scale = 1.0f, DebugDrawDepthMode mode = DebugDrawDepthMode::Overlay);

	/** @brief Read-only view of depth-tested line vertices (pairs form segments). */
	[[nodiscard]] std::span<const DebugLineVertex> depthTestedVertices() const noexcept {
		return depthTested_;
	}

	/** @brief Read-only view of overlay / x-ray line vertices (pairs form segments). */
	[[nodiscard]] std::span<const DebugLineVertex> overlayVertices() const noexcept {
		return overlay_;
	}

	/** @brief Read-only view of queued world-space labels. */
	[[nodiscard]] std::span<const DebugTextLabel> labels() const noexcept { return labels_; }

	/** @brief True when no vertices and no labels are queued. */
	[[nodiscard]] bool empty() const noexcept {
		return depthTested_.empty() && overlay_.empty() && labels_.empty();
	}

	/** @brief Total number of line segments across both depth buckets. */
	[[nodiscard]] std::size_t lineCount() const noexcept {
		return (depthTested_.size() + overlay_.size()) / 2u;
	}

	/**
	 * @brief Projects queued world-space labels into top-left viewport pixel coordinates.
	 * @param camera Camera whose canonical view-projection is used for projection.
	 * @param viewportSize Target width and height in pixels.
	 * @return One @ref ProjectedDebugLabel per queued label.
	 */
	[[nodiscard]] std::vector<ProjectedDebugLabel> projectLabels(const Camera& camera,
		glm::fvec2 viewportSize) const;

private:
	std::vector<DebugLineVertex> depthTested_; ///< Depth-tested line vertices.
	std::vector<DebugLineVertex> overlay_;     ///< Overlay / x-ray line vertices.
	std::vector<DebugTextLabel> labels_;       ///< Queued world-space text labels.
};

/**
 * @class DebugDrawPass
 * @brief Renders a @ref DebugDrawBuffer over an existing @ref RenderTarget using `Kld::Opcode::DrawLines`.
 */
class MH_LOTTE_API DebugDrawPass {
public:
	DebugDrawPass();
	~DebugDrawPass();
	DebugDrawPass(const DebugDrawPass&) = delete;
	DebugDrawPass& operator=(const DebugDrawPass&) = delete;
	DebugDrawPass(DebugDrawPass&&) noexcept;
	DebugDrawPass& operator=(DebugDrawPass&&) noexcept;

	/**
	 * @brief Creates the line pipeline from the embedded `debug_line.vert`/`debug_line.frag` modules.
	 * @param factory Resource factory owning the created pipeline and buffers.
	 * @return Constructed pass.
	 */
	[[nodiscard]] static DebugDrawPass create(ResourceFactory& factory);

	/** @brief True when the graphics pipeline handle is valid. */
	[[nodiscard]] bool isValid() const noexcept { return pipelineHandle_.id() != 0; }

	/**
	 * @brief Records depth-tested and overlay debug lines onto @p target without clearing it.
	 * @param target Colour (and optional depth) target to draw into (`LoadOp::Load`).
	 * @param camera Active camera providing the adapted view-projection.
	 * @param buffer Accumulated wireframe geometry.
	 * @param settings Enable flags and line thickness.
	 * @param worldOrigin Camera-relative floating-origin offset added before projection.
	 */
	void record(const RenderTarget& target, const Camera& camera, const DebugDrawBuffer& buffer,
		const DebugDrawSettings& settings = {}, glm::fvec3 worldOrigin = glm::fvec3(0.0f));

private:
	struct Uniforms {
		glm::mat4 viewProjection { 1.0f };
		glm::fvec4 worldOrigin { 0.0f };
	};
	static_assert(sizeof(Uniforms) == 80, "DebugDraw uniforms must stay 80 bytes");

	ResourceFactory* factory_ = nullptr;
	Pipeline pipeline_;
	Lotte::Pipeline pipelineHandle_;
	Buffer vertexBuffer_;
	std::shared_ptr<std::vector<DebugLineVertex>> vertexData_;
	Buffer uniformBuffer_;
	std::shared_ptr<Uniforms> uniformData_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEDEBUGDRAW_HPP
