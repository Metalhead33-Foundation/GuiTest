/**
 * @file SceneSeamsTests.cpp
 * @brief Checks the optional scene seams/stubs: paging, terrain, particles, manipulator, volume.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Scene/LteScenePaging.hpp>
#include <Lotte/Scene/LteSceneTerrain.hpp>
#include <Lotte/Scene/LteSceneParticles.hpp>
#include <Lotte/Scene/LteSceneManipulator.hpp>
#include <Lotte/Scene/LteSceneVolume.hpp>
#include <Lotte/GFX/LteParticles.hpp>

using namespace Lotte;
using namespace Lotte::Scene;

namespace {

class TestPageProvider : public ScenePageProvider {
public:
	std::shared_ptr<SceneNode> load(const ScenePageRequest& request) override
	{
		lastRequest = request;
		++loads;
		return std::make_shared<SceneGroup>(request.pageKey);
	}
	void unload(const ScenePageRequest& request) override
	{
		lastUnloaded = request.pageKey;
		++unloads;
	}

	int loads = 0;
	int unloads = 0;
	ScenePageRequest lastRequest {};
	std::string lastUnloaded;
};

} // namespace

TEST_CASE("SceneProxy loads and unloads a page through the provider seam", "[scene][seams]")
{
	auto provider = std::make_shared<TestPageProvider>();
	SceneGraph graph;
	auto proxy = std::make_shared<SceneProxy>("zone/a", provider, "proxy");
	REQUIRE(graph.addChild(proxy));
	CHECK_FALSE(proxy->loaded());
	CHECK(proxy->requestLoad(12.5));
	CHECK(proxy->loaded());
	CHECK(proxy->childCount() == 1u);
	CHECK(provider->loads == 1);
	CHECK(provider->lastRequest.pageKey == "zone/a");
	CHECK(provider->lastRequest.distance == Catch::Approx(12.5));
	proxy->unload();
	CHECK_FALSE(proxy->loaded());
	CHECK(proxy->childCount() == 0u);
	CHECK(provider->unloads == 1);
	CHECK(provider->lastUnloaded == "zone/a");
}

TEST_CASE("ScenePagedNode selects a page by distance", "[scene][seams]")
{
	ScenePagedNode paged;
	paged.addPage(ScenePageEntry { "near", 100.0 });
	paged.addPage(ScenePageEntry { "far", 1000.0 });
	paged.addPage(ScenePageEntry { "always", 0.0 });
	REQUIRE(paged.pages().size() == 3u);
	REQUIRE(paged.selectPage(50.0) != nullptr);
	CHECK(paged.selectPage(50.0)->pageKey == "near");
	REQUIRE(paged.selectPage(500.0) != nullptr);
	CHECK(paged.selectPage(500.0)->pageKey == "far");
	REQUIRE(paged.selectPage(5000.0) != nullptr);
	CHECK(paged.selectPage(5000.0)->pageKey == "always");
}

TEST_CASE("SceneTerrainNode stores tile metadata by grid key", "[scene][seams]")
{
	SceneTerrainNode terrain(16.0);
	CHECK(terrain.cellSize() == Catch::Approx(16.0));
	SceneTerrainTile tile;
	tile.key = SceneTerrainTileKey { 2, -3, 1 };
	tile.bounds.expandToInclude(glm::fvec3(0.0f, 0.0f, 0.0f));
	tile.bounds.expandToInclude(glm::fvec3(16.0f, 4.0f, 16.0f));
	tile.content = std::make_shared<SceneGroup>("tile-content");
	REQUIRE(terrain.addTile(tile));
	CHECK(terrain.tileCount() == 1u);
	REQUIRE(terrain.findTile(tile.key) != nullptr);
	CHECK(terrain.findTile(tile.key)->bounds.maximum.y == Catch::Approx(4.0f));
	CHECK(terrain.childCount() == 1u);
	CHECK(terrain.removeTile(tile.key));
	CHECK(terrain.tileCount() == 0u);
	CHECK(terrain.childCount() == 0u);
	terrain.setCellSize(0.0); // ignored
	CHECK(terrain.cellSize() == Catch::Approx(16.0));
}

TEST_CASE("SceneParticleNode wraps the existing particle pool update", "[scene][seams]")
{
	SceneParticleNode node(4, "particles");
	CHECK(node.particles().capacity == 4u);
	Gfx::Particle particle;
	particle.position = glm::vec3(0.0f, 1.0f, 0.0f);
	particle.velocity = glm::vec3(0.0f, 1.0f, 0.0f);
	particle.lifetime = 2.0f;
	REQUIRE(Gfx::spawnParticle(node.particles(), particle));
	SceneUpdateContext context;
	context.deltaSeconds = 0.5f;
	node.update(context);
	CHECK(node.particles().particles.front().age == Catch::Approx(0.5f));
}

TEST_CASE("SceneTransformManipulator applies and cancels transform deltas", "[scene][seams]")
{
	SceneTransform transform;
	transform.setPosition(glm::dvec3(1.0, 2.0, 3.0));
	SceneTransformManipulator manipulator;
	manipulator.begin(transform);
	SceneManipulatorDelta delta;
	delta.translation = glm::dvec3(2.0, 0.0, -1.0);
	manipulator.apply(delta);
	CHECK(transform.position().x == Catch::Approx(3.0));
	CHECK(transform.position().z == Catch::Approx(2.0));
	manipulator.cancel();
	CHECK(transform.localMatrix()[3].x == Catch::Approx(1.0));
	CHECK(transform.localMatrix()[3].y == Catch::Approx(2.0));
	CHECK(transform.localMatrix()[3].z == Catch::Approx(3.0));
}

TEST_CASE("SceneVolumeNode exposes bounds for a future volume renderer", "[scene][seams]")
{
	SceneVolumeSettings settings;
	settings.bounds.expandToInclude(glm::fvec3(-1.0f, -2.0f, -3.0f));
	settings.bounds.expandToInclude(glm::fvec3(1.0f, 2.0f, 3.0f));
	settings.density = 0.5f;
	SceneVolumeNode volume(settings, "volume");
	CHECK(volume.localBounds().minimum.y == Catch::Approx(-2.0f));
	CHECK(volume.localBounds().maximum.z == Catch::Approx(3.0f));
	CHECK(volume.worldBounds().maximum.x == Catch::Approx(1.0f));
	settings.density = 2.0f;
	volume.setSettings(settings);
	CHECK(volume.settings().density == Catch::Approx(2.0f));
}
