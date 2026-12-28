#ifndef SANDBOX_FANCYWATEROVERLAY_HPP
#define SANDBOX_FANCYWATEROVERLAY_HPP
/**
 * @file FancyWaterOverlay.hpp
 * @brief Shared FFT ocean + distance-tessellated `WaterPass` overlay for classic map viewers
 *        (`BspScene`, `JklScene`, `BuildScene`, `DaggerfallScene`) when `[Graphics] bFancyWater`
 *        is enabled.
 */
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteOcean.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteWaterPass.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Sandbox {

/** @brief Per-viewer world-scale parameters for @ref FancyWaterOverlay. */
struct FancyWaterConfig {
	float unitsPerMeter = 1.0f;             ///< World units per metre for gravity/depth scaling.
	float patchSize = 64.0f;                ///< World size of cascade 0.
	float displacementScale = 0.25f;        ///< Wave vertical displacement scale in viewer units.
	float displacementFadeDistance = 300.0f;///< Distance at which wave displacement fades flat.
	float tessMinEdgeLength = 0.75f;        ///< Target edge length close to camera.
	float tessDistanceScale = 0.06f;        ///< Edge length growth per unit of camera distance.
	float tessMaxFactor = 16.0f;            ///< Maximum edge tessellation factor (`1..64`).
};

/**
 * @brief Replaces flat classic-map water polygons with Lotte's FFT ocean and distance-based GPU
 *        triangle tessellation (falling back to non-tessellated `WaterPass` if unavailable).
 */
class FancyWaterOverlay {
public:
	FancyWaterOverlay() = default;

	/**
	 * @brief Creates the FFT ocean, water pass, optional SSR target, and dynamic vertex/index buffers.
	 * @param factory Resource factory owned by the active `KaldiContext`.
	 * @param width,height Initial framebuffer dimensions.
	 * @param config World-scale wave and tessellation settings for the owning viewer.
	 * @return Initialized overlay; check @ref isValid.
	 */
	[[nodiscard]] static std::unique_ptr<FancyWaterOverlay> create(
		Lotte::Gfx::ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
		const FancyWaterConfig& config);

	/** @brief True when the ocean FFT and water passes are ready. */
	[[nodiscard]] bool isValid() const noexcept;

	/** @brief Recreates resolution-dependent SSR targets after a viewport resize. */
	void resize(std::uint16_t width, std::uint16_t height);

	/** @brief Advances simulation time and records the FFT ocean update when ready. */
	void update(float deltaSeconds);

	/**
	 * @brief Uploads this frame's visible water triangles and records the tessellated water draw.
	 * @param hdr Scene HDR chain (writes into `hdr.sceneTarget()` and uses Hi-Z for SSR).
	 * @param frame Frame uniform block matching the opaque scene pass.
	 * @param canonicalViewProjection Canonical VP matrix for screen-space reflection tracing.
	 * @param positions World-space Y-up vertex positions for water triangles.
	 * @param indices Triangle index list addressing @p positions (size must be a multiple of 3).
	 * @param skyCube Skybox cubemap handle (or 0).
	 * @param shadow0,shadow1,shadow2 Optional cascaded shadow map handles.
	 */
	void record(Lotte::Gfx::HdrChain& hdr, const Lotte::Gfx::FrameUniforms& frame,
		const glm::mat4& canonicalViewProjection,
		std::span<const glm::vec3> positions,
		std::span<const std::uint32_t> indices,
		Kld::HandleId skyCube,
		Kld::HandleId shadow0 = 0,
		Kld::HandleId shadow1 = 0,
		Kld::HandleId shadow2 = 0);

private:
	void createTargets(std::uint16_t width, std::uint16_t height);
	void ensureBuffers(std::size_t vertexCount, std::size_t indexCount);

	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	FancyWaterConfig config_ {};
	Lotte::Gfx::OceanFftPass oceanPass_;
	Lotte::Gfx::OceanSettings oceanSettings_ {};
	Lotte::Gfx::WaterPass waterPass_;
	Lotte::Gfx::ScreenSpaceReflectionPass reflectionPass_;
	std::optional<Lotte::Gfx::RenderTarget> reflectionTarget_;
	std::optional<Lotte::Gfx::RenderTarget> reflectionSurface_;

	std::shared_ptr<std::vector<glm::vec3>> uploadVertices_;
	std::shared_ptr<std::vector<std::uint32_t>> uploadIndices_;
	Lotte::Buffer vertexBuffer_;
	Lotte::Buffer indexBuffer_;
	std::size_t vertexCapacity_ = 0u;
	std::size_t indexCapacity_ = 0u;
	Kld::AttributeDescriptor positionAttr_ { "POSITION", 0, Kld::PrimitiveType::F32x3, 0 };
	Kld::VertexDescriptor vertexDescriptor_ {};

	float time_ = 0.0f;
	bool initialized_ = false;
	bool oceanDirty_ = true;
};

} // namespace Sandbox

#endif // SANDBOX_FANCYWATEROVERLAY_HPP
