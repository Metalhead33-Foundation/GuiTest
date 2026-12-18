#ifndef LTEOCCLUDERPASS_HPP
#define LTEOCCLUDERPASS_HPP
/**
 * @file LteOccluderPass.hpp
 * @brief GPU occluder depth pass: draws world-space occluder triangles with `occluder.*`.
 *
 * The pass owns a dynamic vertex buffer of `OccluderTriangle` corners and a 64-byte
 * view-projection block. `record` opens the caller's target pass, draws the occluder list into
 * the target's depth attachment and ends the pass; `recordReadback` appends the Kaldi image
 * readback whose callback feeds `readbackOccluderDepthImage` / `HierarchicalDepthBuffer`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One occluder vertex: world-space position. */
struct OccluderVertex {
	glm::vec3 position { 0.0f }; ///< World-space position.
};
static_assert(sizeof(OccluderVertex) == 12, "OccluderVertex must stay 12 bytes");

/** @brief Records depth-only occluder geometry into a caller-owned @ref RenderTarget. */
class MH_LOTTE_API OccluderDepthPass {
public:
	/// @brief Vertex capacity of the dynamic vertex buffer (1024 triangles).
	static constexpr std::uint32_t kMaxVertices = 3072;
	OccluderDepthPass();
	~OccluderDepthPass();
	OccluderDepthPass(const OccluderDepthPass&) = delete;
	OccluderDepthPass& operator=(const OccluderDepthPass&) = delete;
	OccluderDepthPass(OccluderDepthPass&&) noexcept;
	OccluderDepthPass& operator=(OccluderDepthPass&&) noexcept;
	/// @brief Builds the pipeline, uniform block and dynamic vertex buffer.
	[[nodiscard]] static OccluderDepthPass create(ResourceFactory& factory);
	/// @brief True when the pipeline exists.
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	/**
	 * @brief Uploads and draws up to the vertex capacity of @p triangles.
	 * @param target Target whose depth attachment receives the occluder depth.
	 * @param viewProjection Camera view-projection for this frame.
	 * @param triangles World-space occluder triangles.
	 * @param options Pass clear choices.
	 * @return Number of triangles drawn (zero records nothing).
	 */
	std::uint32_t record(RenderTarget& target, const glm::mat4& viewProjection,
			std::span<const OccluderTriangle> triangles, const RenderPassOptions& options = {});
	/** @brief Appends the image readback of @p depthImage for @p width x @p height pixels. */
	void recordReadback(CommandBuffer& commands, Kld::HandleId depthImage, std::uint16_t width,
			std::uint16_t height, Kld::ImageReadbackCallback callback, void* userData) const;

private:
	struct Uniforms {
		glm::mat4 viewProjection { 1.0f };
	};
	static_assert(sizeof(Uniforms) == 64, "the occluder block must stay 64 bytes");
	ResourceFactory* factory_ = nullptr;
	Lotte::Pipeline pipeline_;
	Buffer uniforms_;
	Buffer vertexBuffer_;
	std::shared_ptr<Uniforms> uniformData_;
	std::vector<OccluderVertex> vertices_;
};

} // namespace Gfx
} // namespace Lotte
#endif // LTEOCCLUDERPASS_HPP
