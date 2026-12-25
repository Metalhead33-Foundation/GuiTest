#ifndef LTEPROCEDURALMATERIALTEXTURES_HPP
#define LTEPROCEDURALMATERIALTEXTURES_HPP
/**
 * @file LteProceduralMaterialTextures.hpp
 * @brief Uploads a procedural material compute sample buffer into forward-material textures.
 *
 * `ProceduralMaterialPass` writes two `float4`s per pixel into a storage buffer. This pass reads
 * that buffer on the device and writes five `RGBA16F` storage images: sRGB-encoded base colour,
 * glTF metallic-roughness (G roughness, B metal), the micro-height derived normal, white
 * occlusion and black emissive. The resulting image handles populate `MaterialTextureHandles` for
 * `ForwardPass::record`.
 */
#include <Lotte/LotteLib.hpp>
#include <Procedural/ProceduralLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Owns the five forward-material images and records the pack compute dispatch. */
class MH_PROCEDURAL_API ProceduralMaterialTextures {
public:
	ProceduralMaterialTextures();
	~ProceduralMaterialTextures();
	ProceduralMaterialTextures(const ProceduralMaterialTextures&) = delete;
	ProceduralMaterialTextures& operator=(const ProceduralMaterialTextures&) = delete;
	ProceduralMaterialTextures(ProceduralMaterialTextures&&) noexcept;
	ProceduralMaterialTextures& operator=(ProceduralMaterialTextures&&) noexcept;

	[[nodiscard]] static ProceduralMaterialTextures create(ResourceFactory& factory,
			std::uint16_t width, std::uint16_t height);
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && baseColour_.id() != 0; }
	[[nodiscard]] std::uint16_t width() const noexcept { return width_; }
	[[nodiscard]] std::uint16_t height() const noexcept { return height_; }
	[[nodiscard]] Kld::HandleId baseColour() const noexcept { return baseColour_.id(); }
	[[nodiscard]] Kld::HandleId metallicRoughness() const noexcept { return metallicRoughness_.id(); }
	[[nodiscard]] Kld::HandleId normal() const noexcept { return normal_.id(); }
	[[nodiscard]] Kld::HandleId occlusion() const noexcept { return occlusion_.id(); }
	[[nodiscard]] Kld::HandleId emissive() const noexcept { return emissive_.id(); }
	/** @brief Packs all five slots for `ForwardPass::record`. */
	[[nodiscard]] MaterialTextureHandles handles() const noexcept;

	/** @brief Reads @p sampleBuffer and writes all five images, then records the dispatch. */
	void recordPack(CommandBuffer& commands, Kld::HandleId sampleBuffer, float microScale = 2.0f);

private:
	ResourceFactory* factory_ = nullptr;
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;
	Lotte::ComputePipeline pipeline_;
	Image baseColour_;
	Image metallicRoughness_;
	Image normal_;
	Image occlusion_;
	Image emissive_;
	Buffer settings_;
	std::shared_ptr<glm::fvec4> settingsData_;
};

/** @brief Keyed cache of packed procedural material texture sets. */
class MH_PROCEDURAL_API ProceduralMaterialCache {
public:
	ProceduralMaterialCache() = default;
	ProceduralMaterialCache(const ProceduralMaterialCache&) = delete;
	ProceduralMaterialCache& operator=(const ProceduralMaterialCache&) = delete;
	ProceduralMaterialCache(ProceduralMaterialCache&&) noexcept = default;
	ProceduralMaterialCache& operator=(ProceduralMaterialCache&&) noexcept = default;

	/** @brief Returns the existing texture set for @p params or creates it once. */
	ProceduralMaterialTextures& acquire(ResourceFactory& factory,
			const Lotte::Procedural::ProceduralMaterialParams& params);
	[[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
	void clear() noexcept { entries_.clear(); }

private:
	struct Entry {
		Lotte::Procedural::ProceduralMaterialParams params;
		ProceduralMaterialTextures textures;
	};
	std::vector<std::unique_ptr<Entry>> entries_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEPROCEDURALMATERIALTEXTURES_HPP
