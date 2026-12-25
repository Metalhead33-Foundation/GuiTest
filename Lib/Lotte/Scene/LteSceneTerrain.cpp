#include <Lotte/Scene/LteSceneTerrain.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <algorithm>

namespace Lotte {
namespace Scene {

SceneTerrainNode::SceneTerrainNode() = default;

SceneTerrainNode::SceneTerrainNode(double cellSize, std::string name)
	: SceneGroup(std::move(name))
	, cellSize_(cellSize > 0.0 ? cellSize : 1.0)
{
}

void SceneTerrainNode::setCellSize(double cellSize) noexcept
{
	if (cellSize > 0.0)
		cellSize_ = cellSize;
}

bool SceneTerrainNode::addTile(SceneTerrainTile tile)
{
	for (SceneTerrainTile& existing : tiles_) {
		if (existing.key == tile.key) {
			existing = std::move(tile);
			markBoundsDirty();
			return true;
		}
	}
	if (tile.content && tile.content->parent() == nullptr)
		addChild(tile.content);
	tiles_.push_back(std::move(tile));
	markBoundsDirty();
	return true;
}

bool SceneTerrainNode::removeTile(const SceneTerrainTileKey& key)
{
	const auto found = std::find_if(tiles_.begin(), tiles_.end(),
		[&key](const SceneTerrainTile& tile) { return tile.key == key; });
	if (found == tiles_.end())
		return false;
	if (found->content && found->content->parent() == this)
		removeChild(found->content.get());
	tiles_.erase(found);
	markBoundsDirty();
	return true;
}

const SceneTerrainTile* SceneTerrainNode::findTile(const SceneTerrainTileKey& key) const noexcept
{
	const auto found = std::find_if(tiles_.begin(), tiles_.end(),
		[&key](const SceneTerrainTile& tile) { return tile.key == key; });
	return found == tiles_.end() ? nullptr : &*found;
}

bool SceneTerrainNode::setElevationField(std::span<const float> elevation, std::uint32_t width,
		std::uint32_t height)
{
	if (width == 0u || height == 0u)
		return false;
	const std::size_t required = std::size_t(width) * std::size_t(height);
	if (elevation.size() < required)
		return false;
	elevation_.assign(elevation.begin(), elevation.begin() + static_cast<std::ptrdiff_t>(required));
	elevationWidth_ = width;
	elevationHeight_ = height;
	return true;
}

bool SceneTerrainNode::recordMaterial(Procedural::TerrainMaterialPass& pass,
		CommandBuffer& commands) const
{
	if (!hasMaterial() || !pass.isValid())
		return false;
	pass.record(commands, materialParams_, elevation_);
	return true;
}

void SceneTerrainNode::accept(SceneVisitor& visitor)
{
	SceneGroup::accept(visitor);
}

void SceneTerrainNode::traverse(SceneVisitor& visitor)
{
	// The node's own producer is the material composition (`recordMaterial`); the traversal
	// still walks the tile content subtrees a caller attached.
	SceneGroup::traverse(visitor);
}

} // namespace Scene
} // namespace Lotte
