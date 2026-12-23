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
 * | material/tile data (future) | `Procedural::TerrainMaterialPass`, `TerrainGpuParams` | a second terrain material model |
 *
 * The node stores tile metadata and bounds only; generating height fields, selecting terrain
 * LODs and recording `TerrainMaterialPass` draws is TODO until a terrain renderer exists.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <cstddef>
#include <memory>
#include <string>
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
 * @brief Terrain tile hierarchy seam over the existing terrain material recipe.
 *
 * It stores tiles by grid key and unions their bounds; generating height fields, selecting LODs
 * and recording `Procedural::TerrainMaterialPass` draws is TODO until a terrain renderer exists.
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
	void accept(SceneVisitor& visitor) override;
	void traverse(SceneVisitor& visitor) override;

private:
	double cellSize_ = 1.0;
	std::vector<SceneTerrainTile> tiles_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENETERRAIN_HPP
