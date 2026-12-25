#ifndef LTESCENETERRAIN_HPP
#define LTESCENETERRAIN_HPP
/**
 * @file LteSceneTerrain.hpp
 * @brief Terrain tile hierarchy seam over Lotte's existing terrain material recipe.
 *
 * @section lte_scene_terrain_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | tile hierarchy | `SceneGroup` (`LteSceneNode.hpp`) | a second scene tree |
 * | tile bounds | `Elv::Util::Aabb` (`ElvBounds.hpp`) | a second terrain box type |
 * | material recipe and composition | `Procedural::TerrainMaterialPass`, `TerrainGpuParams` (`LteMaterialGpu.hpp`) | a second terrain material model |
 * | elevation storage | `std::vector<float>` row-major heights | a second height-field type |
 *
 * The node stores tile metadata and bounds, a terrain material recipe and an elevation field,
 * and @ref Lotte::Scene::SceneTerrainNode::recordMaterial records the `Procedural::TerrainMaterialPass`
 * composition over them - the terrain material producer the scene render adapter can drive.
 * Generating the height field and selecting terrain LODs stay the application's.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Terrain tile identity: grid coordinate and LOD level. */
struct SceneTerrainTileKey {
	int x = 0;
	int y = 0;
	int lod = 0;

	bool operator==(const SceneTerrainTileKey& other) const noexcept
	{
		return x == other.x && y == other.y && lod == other.lod;
	}
};

/** @brief One terrain tile's metadata and optional content subtree. */
struct SceneTerrainTile {
	SceneTerrainTileKey key {};
	Elv::Util::Aabb bounds {};
	std::shared_ptr<SceneNode> content;
};

/**
 * @brief Terrain tile hierarchy over the existing terrain material recipe.
 *
 * It stores tiles by grid key and unions their bounds, carries the `Procedural::TerrainGpuParams`
 * recipe (layers blended by elevation) and the row-major elevation field the recipe composes
 * over, and @ref recordMaterial records the `Procedural::TerrainMaterialPass` dispatch for them.
 */
class MH_LOTTE_API SceneTerrainNode : public SceneGroup {
public:
	SceneTerrainNode();
	explicit SceneTerrainNode(double cellSize, std::string name = {});
	~SceneTerrainNode() override = default;

	[[nodiscard]] double cellSize() const noexcept { return cellSize_; }
	void setCellSize(double cellSize) noexcept;
	bool addTile(SceneTerrainTile tile);
	bool removeTile(const SceneTerrainTileKey& key);
	[[nodiscard]] const SceneTerrainTile* findTile(const SceneTerrainTileKey& key) const noexcept;
	[[nodiscard]] std::size_t tileCount() const noexcept { return tiles_.size(); }

	/** @brief Sets the material recipe `TerrainMaterialPass` composes (layers by elevation). */
	void setMaterialParams(Procedural::TerrainGpuParams params)
	{
		materialParams_ = std::move(params);
	}
	[[nodiscard]] const Procedural::TerrainGpuParams& materialParams() const noexcept
	{
		return materialParams_;
	}
	/**
	 * @brief Installs the elevation field the material pass composes over.
	 * @param elevation Row-major heights, @p width * @p height entries.
	 * @param width Field width in samples; @param height Field height in samples.
	 * @return False when an extent is zero or @p elevation is shorter than the field; the
	 *         previous field is kept then.
	 */
	bool setElevationField(std::span<const float> elevation, std::uint32_t width,
			std::uint32_t height);
	[[nodiscard]] std::span<const float> elevationField() const noexcept { return elevation_; }
	[[nodiscard]] std::uint32_t elevationWidth() const noexcept { return elevationWidth_; }
	[[nodiscard]] std::uint32_t elevationHeight() const noexcept { return elevationHeight_; }
	/** @brief True when the node has both a recipe layer and an elevation field. */
	[[nodiscard]] bool hasMaterial() const noexcept
	{
		return !materialParams_.layers.empty() && !elevation_.empty();
	}
	/**
	 * @brief Records the terrain material composition for this node's field and recipe.
	 * @param pass The `Procedural::TerrainMaterialPass` to record one dispatch into.
	 * @param commands Command buffer the dispatch is appended to.
	 * @return True when a dispatch was recorded; false when the node has no material
	 *         (@ref hasMaterial) or the pass is invalid. A field smaller than the pass needs
	 *         propagates the pass's own `std::invalid_argument`.
	 */
	bool recordMaterial(Procedural::TerrainMaterialPass& pass, CommandBuffer& commands) const;

	void accept(SceneVisitor& visitor) override;
	void traverse(SceneVisitor& visitor) override;

private:
	double cellSize_ = 1.0;
	std::vector<SceneTerrainTile> tiles_;
	Procedural::TerrainGpuParams materialParams_ {};
	std::vector<float> elevation_;
	std::uint32_t elevationWidth_ = 0;
	std::uint32_t elevationHeight_ = 0;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENETERRAIN_HPP
