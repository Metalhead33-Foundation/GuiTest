#ifndef LTETESSELLATIONPASS_HPP
#define LTETESSELLATIONPASS_HPP
/**
 * @file LteTessellationPass.hpp
 * @brief GPU Bézier tessellation pass: vertex -> hull -> domain -> fragment over `OpDrawPatches`.
 *
 * The four modules come from `bezier.vert`, `bezier.hull` (tess-control), `bezier.domain`
 * (tess-evaluation) and `bezier.frag`; the patch is 16 control points (three floats each) and
 * the uniform block holds the view-projection plus the tessellation level the hull rounds to an
 * integer edge factor.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace Lotte {
namespace Gfx {

/** @brief Records `OpDrawPatches` with the Bézier hull/domain pipeline. */
class MH_LOTTE_API TessellationPass {
public:
	TessellationPass();
	~TessellationPass();
	TessellationPass(const TessellationPass&) = delete;
	TessellationPass& operator=(const TessellationPass&) = delete;
	TessellationPass(TessellationPass&&) noexcept;
	TessellationPass& operator=(TessellationPass&&) noexcept;
	/// @brief Builds the four-stage pipeline and the uniform block.
	[[nodiscard]] static TessellationPass create(ResourceFactory& factory);
	/// @brief True when the pipeline exists.
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	/// @brief Tessellation level for @p material: its legacy `tesssize` override or @p fallback.
	[[nodiscard]] static float tessellationLevelFor(const Material::MaterialDescription& material,
		float fallback) noexcept;
	/**
	 * @brief Updates the uniform block and records one tessellated draw.
	 * @param commands Command buffer to append to.
	 * @param viewProjection View-projection for the domain stage.
	 * @param tessLevel Segments per patch edge (rounded and clamped to at least 1 by the shader).
	 * @param indexBuffer Control-point index buffer.
	 * @param firstPatch First patch in the index buffer.
	 * @param patchCount Number of patches to draw; zero records nothing.
	 * @param firstIndex First index of the draw.
	 * @param baseVertex Base vertex added to every index.
	 * @param vertexBuffer Control-point vertex buffer to bind at vertex binding 0, or `0` when
	 *        the caller has already bound it (the pipeline's vertex input is one `POSITION`
	 *        `F32x3`, the layout `buildBezierPatchStream` produces).
	 * @param vertexStride Byte stride of @p vertexBuffer; `12` for `glm::vec3` positions.
	 */
	void record(CommandBuffer& commands, const glm::mat4& viewProjection, float tessLevel,
			Kld::HandleId indexBuffer, std::uint32_t firstPatch, std::uint32_t patchCount,
			std::uint32_t firstIndex = 0, std::int32_t baseVertex = 0,
			Kld::HandleId vertexBuffer = 0, std::uint32_t vertexStride = 12u);

private:
	struct Uniforms {
		glm::mat4 viewProjection { 1.0f };
		glm::fvec4 tessellation { 1.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 80, "the bezier uniform block must stay 80 bytes");
	ResourceFactory* factory_ = nullptr;
	Lotte::Pipeline pipeline_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
};

} // namespace Gfx
} // namespace Lotte
#endif // LTETESSELLATIONPASS_HPP
