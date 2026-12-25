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
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteVolume.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Procedural/LteProceduralMaterialEval.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>
#include <vector>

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

TEST_CASE("ScenePager loads by distance, evicts by budget and stamps the frame", "[scene][seams][paging]")
{
	auto provider = std::make_shared<TestPageProvider>();
	const auto makeProxy = [&provider](double x, const char* key) {
		auto proxy = std::make_shared<SceneProxy>(key, provider, key);
		// A proxy with no bounds is placed by its world translation (`ScenePager::pageDistance`).
		proxy->setLocalMatrix(glm::translate(glm::dmat4(1.0), glm::dvec3(x, 0.0, 0.0)));
		proxy->refreshWorldTransform();
		return proxy;
	};
	auto near = makeProxy(10.0, "near");
	auto mid = makeProxy(50.0, "mid");
	auto far = makeProxy(100.0, "far");
	ScenePager pager;
	pager.add(near);
	pager.add(mid);
	pager.add(far);
	pager.add(near); // duplicate ignored
	CHECK(pager.size() == 3u);
	CHECK(ScenePager::pageDistance(*near, glm::dvec3(0.0, 0.0, 0.0)) == Catch::Approx(10.0));

	ScenePagePolicy policy;
	policy.maxResidentPages = 2;
	policy.maxResidentDistance = 80.0;
	// From the origin: near (10) and mid (50) are inside the range, far (100) is not.
	const ScenePagerStats first = pager.update(glm::dvec3(0.0, 0.0, 0.0), 1, policy);
	CHECK(first.loaded == 2u);
	CHECK(first.unloaded == 0u);
	CHECK(first.resident == 2u);
	CHECK(near->residency() == ScenePageResidency::Resident);
	CHECK(near->lastTouchedFrame() == 1u);
	CHECK(far->residency() == ScenePageResidency::Unloaded);
	// From the far end: near is out of range and released, far loads, mid stays.
	const ScenePagerStats second = pager.update(glm::dvec3(100.0, 0.0, 0.0), 2, policy);
	CHECK(second.loaded == 1u);
	CHECK(second.unloaded == 1u);
	CHECK(second.resident == 2u);
	CHECK(near->residency() == ScenePageResidency::Unloaded);
	CHECK(mid->lastTouchedFrame() == 2u);
	CHECK(far->residency() == ScenePageResidency::Resident);
	// In the middle all three are wanted but the budget is two: nothing loads or unloads.
	const ScenePagerStats third = pager.update(glm::dvec3(50.0, 0.0, 0.0), 3, policy);
	CHECK(third.loaded == 0u);
	CHECK(third.unloaded == 0u);
	CHECK(third.resident == 2u);
	CHECK(pager.residentCount() == 2u);

	// An unlimited policy keeps every page resident on the next update.
	ScenePagePolicy unlimited;
	unlimited.maxResidentPages = 0;
	unlimited.maxResidentDistance = 0.0;
	const ScenePagerStats roomy = pager.update(glm::dvec3(50.0, 0.0, 0.0), 4, unlimited);
	CHECK(roomy.loaded == 1u);
	CHECK(roomy.resident == 3u);

	// Least-recently-touched order: give the *nearest* page the oldest stamp and the budget
	// evicts it, where farthest-first would have evicted the farthest.
	near->touch(1);
	mid->touch(8);
	far->touch(9);
	ScenePagePolicy lru = unlimited;
	lru.maxResidentPages = 2;
	lru.farthestFirst = false;
	const ScenePagerStats evicted = pager.update(glm::dvec3(0.0, 0.0, 0.0), 10, lru);
	CHECK(evicted.unloaded == 1u);
	CHECK(evicted.resident == 2u);
	CHECK(near->residency() == ScenePageResidency::Unloaded);
	CHECK(mid->residency() == ScenePageResidency::Resident);
	CHECK(far->residency() == ScenePageResidency::Resident);
	CHECK(pager.remove(far.get()));
	CHECK(pager.size() == 2u);
}

TEST_CASE("SceneTransformManipulator constraints lock, snap and clamp deltas", "[scene][seams][manipulator]")
{
	SceneTransform transform;
	SceneTransformManipulator manipulator;
	SceneManipulatorConstraints constraints;
	constraints.allowY = false;
	constraints.snapTranslation = 0.25;
	constraints.snapRotation = 0.5;
	constraints.maxScale = 2.0;
	manipulator.setConstraints(constraints);
	manipulator.begin(transform);
	SceneManipulatorDelta delta;
	delta.translation = glm::dvec3(0.3, 5.0, -0.4);
	delta.scale = glm::dvec3(3.0);
	manipulator.apply(delta);
	// y is locked; x and z snap to the 0.25 delta step; the scale clamps to the maximum.
	CHECK(transform.position().x == Catch::Approx(0.25));
	CHECK(transform.position().y == Catch::Approx(0.0));
	CHECK(transform.position().z == Catch::Approx(-0.5));
	CHECK(transform.scale().x == Catch::Approx(2.0));
	// The rotation snap quantises the angle: 0.7 rad about z lands on 0.5 rad.
	SceneManipulatorDelta spin;
	spin.rotation = glm::angleAxis(0.7, glm::dvec3(0.0, 0.0, 1.0));
	manipulator.apply(spin);
	const double angle = 2.0 * std::acos(std::clamp(transform.rotation().w, -1.0, 1.0));
	CHECK(angle == Catch::Approx(0.5).margin(1e-6));
	manipulator.cancel();
	CHECK(transform.position().x == Catch::Approx(0.0));
	CHECK(transform.scale().x == Catch::Approx(1.0));
	// The pure filter is the same rule without a target.
	const SceneManipulatorDelta filtered =
		SceneTransformManipulator::constrain(delta, constraints);
	CHECK(filtered.translation.x == Catch::Approx(0.25));
	CHECK(filtered.translation.y == Catch::Approx(0.0));
	CHECK(filtered.translation.z == Catch::Approx(-0.5));
}

TEST_CASE("SceneTransformManipulator commits to a history that undoes and redoes", "[scene][seams][manipulator]")
{
	SceneTransform transform;
	transform.setPosition(glm::dvec3(1.0, 0.0, 0.0));
	SceneManipulatorHistory history;
	SceneTransformManipulator manipulator;
	manipulator.setHistory(&history);
	manipulator.begin(transform);
	SceneManipulatorDelta delta;
	delta.translation = glm::dvec3(2.0, 0.0, 0.0);
	manipulator.apply(delta);
	manipulator.end();
	REQUIRE(history.undoCount() == 1u);
	CHECK(transform.position().x == Catch::Approx(3.0));
	REQUIRE(history.undo());
	CHECK(transform.position().x == Catch::Approx(1.0));
	REQUIRE(history.canRedo());
	REQUIRE(history.redo());
	CHECK(transform.position().x == Catch::Approx(3.0));
	// An untouched gesture records nothing.
	manipulator.begin(transform);
	manipulator.end();
	CHECK(history.undoCount() == 1u);
	// A new edit after an undo forks the timeline and drops the redo branch.
	REQUIRE(history.undo());
	REQUIRE(history.canRedo());
	manipulator.begin(transform);
	delta.translation = glm::dvec3(0.0, 1.0, 0.0);
	manipulator.apply(delta);
	manipulator.end();
	CHECK_FALSE(history.canRedo());
	CHECK(history.undoCount() == 1u);
	CHECK(transform.position().y == Catch::Approx(1.0));
	REQUIRE(history.undo());
	CHECK(transform.position().y == Catch::Approx(0.0));
	CHECK(transform.position().x == Catch::Approx(1.0));
}


TEST_CASE("SceneTerrainNode records the terrain material pass over its field", "[scene][seams][terrain]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Procedural::TerrainMaterialPass pass =
		Lotte::Procedural::TerrainMaterialPass::create(factory, 8, 8, 4);
	REQUIRE(pass.isValid());
	SceneTerrainNode terrain(16.0, "terrain");
	CHECK_FALSE(terrain.hasMaterial());
	CHECK_FALSE(terrain.recordMaterial(pass, commands));
	const std::vector<float> elevation(64, 0.5f);
	CHECK_FALSE(terrain.setElevationField(elevation, 0, 8)); // a zero extent is rejected
	CHECK_FALSE(terrain.setElevationField(std::span<const float>(elevation).first(32), 8, 8));
	REQUIRE(terrain.setElevationField(elevation, 8, 8));
	CHECK(terrain.elevationField().size() == 64u);
	CHECK(terrain.elevationWidth() == 8u);
	CHECK(terrain.elevationHeight() == 8u);
	CHECK_FALSE(terrain.hasMaterial()); // a field without a recipe is not a material yet
	Lotte::Procedural::TerrainGpuParams params;
	params.layers = { { Lotte::Procedural::proceduralParamsForSand(3u), 0.35f } };
	terrain.setMaterialParams(params);
	REQUIRE(terrain.hasMaterial());
	CHECK(terrain.recordMaterial(pass, commands));
	// A field smaller than the pass's grid propagates the pass's own error.
	const std::vector<float> small(4, 0.5f);
	REQUIRE(terrain.setElevationField(small, 2, 2));
	CHECK_THROWS_AS(terrain.recordMaterial(pass, commands), std::invalid_argument);
}

TEST_CASE("SceneParticleNode binds its capacity and settings to a ParticlesPass", "[scene][seams][particles]")
{
	SceneParticleNode node(16, "particles");
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Gfx::ParticlesPass pass = node.createPass(factory);
	REQUIRE(pass.isValid());
	CHECK(pass.maxParticles() == 16u);
	std::vector<Kld::GfxOp> ops;
	const auto refresh = [&ops, &commands] {
		commands.getCommandBuffer().onWriteBuffer(
			[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	};
	refresh();
	const std::size_t before = ops.size();
	CHECK(node.recordCompute(pass, commands, 1.0f / 60.0f));
	refresh();
	REQUIRE(ops.size() > before);
	const bool dispatched = std::any_of(ops.begin() + static_cast<std::ptrdiff_t>(before),
		ops.end(), [](const Kld::GfxOp& op) { return op.opcode == Kld::Opcode::DispatchCompute; });
	CHECK(dispatched);
	// An invalid pass records nothing and says so.
	Gfx::ParticlesPass empty;
	CHECK_FALSE(node.recordCompute(empty, commands, 0.016f));
	CHECK_FALSE(node.recordDraw(empty, commands, 0, glm::mat4(1.0f),
		glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
}

TEST_CASE("The volume composite integrates a box-bounded ray and records its pass", "[scene][seams][volume]")
{
	Gfx::VolumeSettings volume;
	volume.boundsMin = glm::fvec3(-1.0f);
	volume.boundsMax = glm::fvec3(1.0f);
	volume.density = 0.5f;
	volume.emission = glm::fvec3(1.0f, 0.5f, 0.0f);
	REQUIRE(volume.valid());
	// A camera at z = -5 looking through the box: entry at 4, exit at 6.
	const Gfx::VolumeSegment segment = Gfx::volumeSegment(glm::fvec3(0.0f, 0.0f, -5.0f),
		glm::fvec3(0.0f, 0.0f, 5.0f), volume);
	REQUIRE(segment.hit);
	CHECK(segment.near == Catch::Approx(4.0f));
	CHECK(segment.far == Catch::Approx(6.0f));
	// A fragment before the exit ends the segment at the fragment.
	const Gfx::VolumeSegment shortSegment = Gfx::volumeSegment(glm::fvec3(0.0f, 0.0f, -5.0f),
		glm::fvec3(0.0f, 0.0f, 0.0f), volume);
	REQUIRE(shortSegment.hit);
	CHECK(shortSegment.near == Catch::Approx(4.0f));
	CHECK(shortSegment.far == Catch::Approx(5.0f));
	// The two-unit segment: scene * exp(-density * 2) plus the emission's share.
	const glm::fvec3 scene { 0.2f, 0.4f, 0.6f };
	const float transmittance = std::exp(-0.5f * 2.0f);
	const glm::fvec3 integrated = Gfx::integrateVolume(scene, glm::fvec3(0.0f, 0.0f, -5.0f),
		glm::fvec3(0.0f, 0.0f, 5.0f), volume);
	CHECK(integrated.x == Catch::Approx(scene.x * transmittance + 1.0f * (1.0f - transmittance)));
	CHECK(integrated.y == Catch::Approx(scene.y * transmittance + 0.5f * (1.0f - transmittance)));
	CHECK(integrated.z == Catch::Approx(scene.z * transmittance));
	// A ray beside the box and a zero-density volume both leave the scene untouched.
	CHECK(Gfx::integrateVolume(scene, glm::fvec3(5.0f, 0.0f, -5.0f), glm::fvec3(5.0f, 0.0f, 5.0f),
		volume) == scene);
	Gfx::VolumeSettings clear = volume;
	clear.density = 0.0f;
	CHECK_FALSE(clear.valid());
	CHECK(Gfx::integrateVolume(scene, glm::fvec3(0.0f, 0.0f, -5.0f), glm::fvec3(0.0f, 0.0f, 5.0f),
		clear) == scene);

	// The node converts its local box through the world transform and records the pass.
	SceneVolumeSettings settings;
	settings.bounds.expandToInclude(glm::fvec3(-1.0f, -1.0f, -1.0f));
	settings.bounds.expandToInclude(glm::fvec3(1.0f, 1.0f, 1.0f));
	settings.density = volume.density;
	settings.colour = glm::fvec4(volume.emission, 1.0f);
	SceneVolumeNode node(settings, "volume");
	node.setLocalMatrix(glm::translate(glm::dmat4(1.0), glm::dvec3(10.0, 0.0, 0.0)));
	node.refreshWorldTransform();
	const Gfx::VolumeSettings asVolume = node.volumeSettings();
	CHECK(asVolume.boundsMin.x == Catch::Approx(9.0f));
	CHECK(asVolume.boundsMax.x == Catch::Approx(11.0f));
	CHECK(asVolume.density == Catch::Approx(volume.density));
	CHECK(asVolume.emission.x == Catch::Approx(1.0f));

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Gfx::VolumePass pass = Gfx::VolumePass::create(factory);
	REQUIRE(pass.isValid());
	Gfx::RenderTargetDescription description;
	description.width = 16;
	description.height = 16;
	const Gfx::RenderTarget target = Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());
	CHECK(node.recordVolume(pass, 100, 101, target.colorImage().id(), glm::mat4(1.0f),
		glm::vec3(0.0f, 0.0f, -5.0f), 16, 16));
	Gfx::VolumePass empty;
	CHECK_FALSE(node.recordVolume(empty, 100, 101, target.colorImage().id(), glm::mat4(1.0f),
		glm::vec3(0.0f), 16, 16));
}

