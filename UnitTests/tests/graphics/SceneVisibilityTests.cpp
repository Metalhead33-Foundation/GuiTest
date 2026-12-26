/**
 * @file SceneVisibilityTests.cpp
 * @brief Catch2 tests for anti-portals, the generic sector-portal graph and SceneCullVisitor hooks.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Scene/LteSceneVisibility.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <memory>

namespace {

using Lotte::Gfx::MeshData;
using Lotte::Gfx::VertexChannel;
using Lotte::Gfx::VertexLayout;

std::shared_ptr<Lotte::Scene::SceneMeshResource> makeUnitCubeResource()
{
	const VertexLayout layout = Lotte::Gfx::VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.build();
	auto mesh = std::make_shared<MeshData>(layout);
	const float verts[4][3] {
		{ -0.5f, -0.5f, 0.0f },
		{  0.5f, -0.5f, 0.0f },
		{  0.5f,  0.5f, 0.0f },
		{ -0.5f,  0.5f, 0.0f },
	};
	for (const auto& v : verts) {
		const std::uint32_t i = mesh->pushVertex();
		mesh->setVertexChannel(i, VertexChannel::Position, std::span<const float>(v, 3));
	}
	mesh->openSubmesh();
	mesh->pushIndex(0u);
	mesh->pushIndex(1u);
	mesh->pushIndex(2u);
	mesh->pushIndex(0u);
	mesh->pushIndex(2u);
	mesh->pushIndex(3u);
	mesh->closeSubmesh();
	auto resource = std::make_shared<Lotte::Scene::SceneMeshResource>();
	resource->name = "UnitQuad";
	resource->mesh = std::move(mesh);
	return resource;
}

Elv::Util::Aabb boxFrom(glm::vec3 lo, glm::vec3 hi)
{
	Elv::Util::Aabb b;
	b.minimum = lo;
	b.maximum = hi;
	return b;
}

} // namespace

TEST_CASE("AntiPortalSet hides boxes fully behind a quad and keeps peeking boxes",
	"[scene][visibility][antiportal]")
{
	using namespace Lotte::Scene;
	AntiPortalSet set;
	const std::size_t idx = set.add(AntiPortal::fromQuad(
		glm::vec3(0.0f, 0.0f, -5.0f),
		glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f),
		glm::vec2(2.0f, 2.0f), true, "Wall"));
	CHECK(set.count() == 1u);
	set.prepare(glm::vec3(0.0f, 0.0f, 0.0f));
	CHECK(set.activeVolumeCount() == 1u);

	const Elv::Util::Aabb fullyBehind = boxFrom(glm::vec3(-0.5f, -0.5f, -8.0f), glm::vec3(0.5f, 0.5f, -7.0f));
	const Elv::Util::Aabb peeking = boxFrom(glm::vec3(1.0f, -0.5f, -8.0f), glm::vec3(5.0f, 0.5f, -7.0f));
	const Elv::Util::Aabb inFront = boxFrom(glm::vec3(-0.5f, -0.5f, -3.0f), glm::vec3(0.5f, 0.5f, -2.0f));
	CHECK(set.isOccluded(fullyBehind));
	CHECK_FALSE(set.isOccluded(peeking));
	CHECK_FALSE(set.isOccluded(inFront));

	AntiPortalGate gate(&set);
	CHECK(gate.isReady());
	CHECK(gate.test(fullyBehind) == Lotte::Gfx::OcclusionVerdict::Occluded);
	CHECK(gate.test(peeking) == Lotte::Gfx::OcclusionVerdict::Visible);

	// Disabled anti-portal produces no shadow volume.
	set.setEnabled(idx, false);
	set.prepare(glm::vec3(0.0f, 0.0f, 0.0f));
	CHECK(set.activeVolumeCount() == 0u);
	CHECK_FALSE(gate.isReady());
	CHECK(gate.test(fullyBehind) == Lotte::Gfx::OcclusionVerdict::Unknown);

	// Single-sided anti-portal does not occlude from behind its winding normal.
	AntiPortalSet single;
	single.add(AntiPortal::fromQuad(
		glm::vec3(0.0f, 0.0f, -5.0f),
		glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f),
		glm::vec2(2.0f, 2.0f), false, "OneSided"));
	single.prepare(glm::vec3(0.0f, 0.0f, 0.0f));
	CHECK(single.activeVolumeCount() == 1u);
	single.prepare(glm::vec3(0.0f, 0.0f, -10.0f));
	CHECK(single.activeVolumeCount() == 0u);
}

TEST_CASE("SectorPortalGraph clips portals, handles cycles, anti-portals and closed doors",
	"[scene][visibility][portal]")
{
	using namespace Lotte::Scene;
	SectorPortalGraph graph;
	const SectorId roomA = graph.addSector(boxFrom(glm::vec3(-5.0f, -2.0f, -5.0f), glm::vec3(5.0f, 4.0f, 5.0f)), "A");
	const SectorId roomB = graph.addSector(boxFrom(glm::vec3(-5.0f, -2.0f, -15.0f), glm::vec3(5.0f, 4.0f, -5.0f)), "B");
	const SectorId roomC = graph.addSector(boxFrom(glm::vec3(-5.0f, -2.0f, -25.0f), glm::vec3(5.0f, 4.0f, -15.0f)), "C");
	const std::vector<glm::vec3> doorAB {
		{ -1.0f, -1.0f, -5.0f }, { 1.0f, -1.0f, -5.0f },
		{  1.0f,  2.0f, -5.0f }, { -1.0f, 2.0f, -5.0f },
	};
	// From (0, 0.5, 0) through doorAB at z=-5 (x in [-1, 1]), the right ray hits x=+3.0 at z=-15;
	// place doorBC at x in [3.5, 5.0] so it lies strictly outside the tightened portal frustum.
	const std::vector<glm::vec3> doorBC {
		{  3.5f, -1.0f, -15.0f }, { 5.0f, -1.0f, -15.0f },
		{  5.0f,  2.0f, -15.0f }, { 3.5f,  2.0f, -15.0f },
	};
	REQUIRE(graph.addBidirectionalPortal(roomA, roomB, doorAB, true));
	REQUIRE(graph.addBidirectionalPortal(roomB, roomC, doorBC, true));

	Lotte::Gfx::Camera cam;
	cam.lookAt(glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.0f, 0.5f, -10.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	cam.setPerspective(glm::radians(75.0f), 1.0f, 0.1f, 50.0f);

	// From (0, 0.5, 0) looking straight down -Z, the offset doorway at x=[3.5..5.0] is clipped out.
	const SectorVisibilityResult resOffset = graph.cull(cam.frustum(), cam.position(), 8u);
	CHECK(resOffset.eyeSector == roomA);
	CHECK(resOffset.isSectorVisible(roomA));
	CHECK(resOffset.isSectorVisible(roomB));
	CHECK_FALSE(resOffset.isSectorVisible(roomC));
	CHECK(resOffset.traversedPortals == 1u);

	// Closing doorAB blocks roomB too.
	graph.setPortalOpen(roomA, 0u, false);
	const SectorVisibilityResult resClosed = graph.cull(cam.frustum(), cam.position(), 8u);
	CHECK(resClosed.isSectorVisible(roomA));
	CHECK_FALSE(resClosed.isSectorVisible(roomB));
	graph.setPortalOpen(roomA, 0u, true);

	// An anti-portal placed right in front of doorAB also blocks roomB.
	AntiPortalSet blockers;
	blockers.add(AntiPortal::fromQuad(
		glm::vec3(0.0f, 0.5f, -3.0f), glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f), glm::vec2(2.0f, 2.5f)));
	blockers.prepare(cam.position());
	const SectorVisibilityResult resBlocked = graph.cull(cam.frustum(), cam.position(), 8u, &blockers);
	CHECK(resBlocked.isSectorVisible(roomA));
	CHECK_FALSE(resBlocked.isSectorVisible(roomB));
}

TEST_CASE("SceneCullVisitor honours sectorVisibility, antiPortals, bounds override and nodeOcclusion",
	"[scene][visibility][cull]")
{
	using namespace Lotte::Scene;
	const auto mesh = makeUnitCubeResource();
	SceneGraph graph;

	auto nodeA = std::make_shared<SceneStaticMesh>(mesh, nullptr, "NodeA");
	nodeA->setLocalBoundsOverride(boxFrom(glm::vec3(-0.5f, -0.5f, -3.0f), glm::vec3(0.5f, 0.5f, -2.0f)));
	auto nodeB = std::make_shared<SceneStaticMesh>(mesh, nullptr, "NodeB");
	nodeB->setLocalBoundsOverride(boxFrom(glm::vec3(-0.5f, -0.5f, -12.0f), glm::vec3(0.5f, 0.5f, -11.0f)));
	auto nodeUnassigned = std::make_shared<SceneStaticMesh>(mesh, nullptr, "NodeUnassigned");
	nodeUnassigned->setLocalBoundsOverride(boxFrom(glm::vec3(0.2f, 0.2f, -4.0f), glm::vec3(0.6f, 0.6f, -3.5f)));
	graph.addChild(nodeA);
	graph.addChild(nodeB);
	graph.addChild(nodeUnassigned);
	CHECK(nodeA->hasLocalBoundsOverride());
	CHECK(nodeA->localBounds().minimum.z == -3.0f);
	updateScene(graph, SceneUpdateContext {});

	SectorPortalGraph portalGraph;
	const SectorId secA = portalGraph.addSector(boxFrom(glm::vec3(-5.0f, -5.0f, -5.0f), glm::vec3(5.0f, 5.0f, 5.0f)));
	const SectorId secB = portalGraph.addSector(boxFrom(glm::vec3(-5.0f, -5.0f, -15.0f), glm::vec3(5.0f, 5.0f, -5.0f)));
	portalGraph.assignNode(secA, nodeA->id());
	portalGraph.assignNode(secB, nodeB->id());

	Lotte::Gfx::Camera cam;
	cam.lookAt(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -10.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	cam.setPerspective(glm::radians(75.0f), 1.0f, 0.1f, 50.0f);
	const SectorVisibilityResult vis = portalGraph.cull(cam.frustum(), cam.position());

	SceneCullSettings settings;
	settings.sectorVisibility = &vis;
	const SceneDrawList sectorDraws = cullScene(graph, cam, settings);
	CHECK(sectorDraws.size() == 2u); // nodeA + unassigned

	settings.nodeOcclusion = [id = nodeA->id()](const SceneNode& node) {
		return node.id() == id ? Lotte::Gfx::OcclusionVerdict::Occluded
			: Lotte::Gfx::OcclusionVerdict::Visible;
	};
	const SceneDrawList occludedDraws = cullScene(graph, cam, settings);
	REQUIRE(occludedDraws.size() == 1u);
	CHECK(occludedDraws[0].node == nodeUnassigned->id());
}
