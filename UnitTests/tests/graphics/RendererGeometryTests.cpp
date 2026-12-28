/**
 * @file RendererGeometryTests.cpp
 * @brief Renderer geometry and world-data tests: decal clipping, portal views, Bézier tessellation,
 *        flares, lightgrid, fog volumes and sky shells.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteBezier.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteDecals.hpp>
#include <Lotte/GFX/LteFlares.hpp>
#include <Lotte/GFX/LteLensFlare.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LtePortalConsumer.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/GFX/LteWorldData.hpp>
#include <Lotte/Material/LteEnvironment.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace Lotte;
using namespace Lotte::Gfx;

/** @brief A one-element span over @p value (the `{ x }` shorthand does not bind to span). */
template <class T>
std::span<const T> spanOf(const T& value)
{
	return std::span<const T>(&value, 1);
}

/** @brief True when every element of two matrices is within @p epsilon. */
bool matricesNear(const glm::mat4& left, const glm::mat4& right, float epsilon = 1e-4f)
{
	for (int column = 0; column < 4; ++column)
		for (int row = 0; row < 4; ++row)
			if (std::abs(left[column][row] - right[column][row]) > epsilon)
				return false;
	return true;
}

/** @brief A triangle on the plane y=0 with the given world points and normal. */
DecalSurfaceTriangle floorTriangle(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
{
	DecalSurfaceTriangle triangle;
	triangle.positions = { a, b, c };
	triangle.normal = glm::vec3(0.0f, 1.0f, 0.0f);
	triangle.material = "stone";
	return triangle;
}

/** @brief A two-patch flat lattice in the x-z plane: x = column*0.5, z = row*0.5. */
BezierTopology flatLattice(std::uint32_t patchesU, std::uint32_t patchesV)
{
	BezierTopology topology;
	topology.patchesU = patchesU;
	topology.patchesV = patchesV;
	const std::uint32_t columns = patchesU * 3u + 1u;
	const std::uint32_t rows = patchesV * 3u + 1u;
	topology.controlPoints.reserve(std::size_t(columns) * rows);
	for (std::uint32_t row = 0; row < rows; ++row)
		for (std::uint32_t column = 0; column < columns; ++column)
			topology.controlPoints.emplace_back(float(column) * 0.5f, 0.0f, float(row) * 0.5f);
	return topology;
}

} // namespace

TEST_CASE("A surface triangle clips against the decal box and keeps its UVs", "[decals][clip]")
{
	const DecalProjection projection = projectDecal(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
		glm::vec2(2.0f, 2.0f), 0.5f);
	REQUIRE(projection.valid);

	// Completely inside: one triangle with the same world positions and local UVs.
	DecalSurfaceTriangle inside = floorTriangle(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 0.0f, 1.0f));
	const DecalFragment insideFragment = clipDecalToSurface(projection, inside);
	REQUIRE(insideFragment.triangles.size() == 1);
	CHECK(insideFragment.material == "stone");
	const DecalTriangle& triangle = insideFragment.triangles.front();
	CHECK(triangle.a == glm::vec3(0.0f));
	CHECK(glm::length(triangle.b - glm::vec3(1.0f, 0.0f, 0.0f)) == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(glm::length(triangle.c - glm::vec3(0.0f, 0.0f, 1.0f)) == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(triangle.uvA == glm::vec2(0.5f, 0.5f));
	CHECK(triangle.uvB.x == Catch::Approx(0.5f));
	CHECK(triangle.uvB.y == Catch::Approx(0.75f));
	CHECK(triangle.uvC.x == Catch::Approx(0.75f));
	CHECK(triangle.uvC.y == Catch::Approx(0.5f));

	// Crossing the box boundary: the clipped quad fans into two triangles inside the box.
	const DecalProjection small = projectDecal(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
		glm::vec2(1.0f, 1.0f), 0.5f);
	DecalSurfaceTriangle crossing = floorTriangle(glm::vec3(0.0f), glm::vec3(2.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 0.0f, 2.0f));
	const DecalFragment clipped = clipDecalToSurface(small, crossing);
	REQUIRE(clipped.triangles.size() == 2);
	for (const DecalTriangle& piece : clipped.triangles) {
		for (const glm::vec3& point : { piece.a, piece.b, piece.c }) {
			CHECK(point.x >= -1e-4f);
			CHECK(point.x <= 1.0f + 1e-4f);
			CHECK(point.z >= -1e-4f);
			CHECK(point.z <= 1.0f + 1e-4f);
			CHECK(std::abs(point.y) <= 1e-4f);
		}
		for (const glm::vec2& uv : { piece.uvA, piece.uvB, piece.uvC }) {
			CHECK(uv.x >= 0.0f);
			CHECK(uv.x <= 1.0f);
			CHECK(uv.y >= 0.0f);
			CHECK(uv.y <= 1.0f);
		}
	}

	// Outside the box, behind the depth slab, noMarks, back-facing and invalid projections.
	CHECK(clipDecalToSurface(small,
			floorTriangle(glm::vec3(5.0f, 0.0f, 5.0f), glm::vec3(6.0f, 0.0f, 5.0f),
				glm::vec3(5.0f, 0.0f, 6.0f))).triangles.empty());
	DecalSurfaceTriangle below = floorTriangle(glm::vec3(0.0f, 2.0f, 0.0f),
		glm::vec3(1.0f, 2.0f, 0.0f), glm::vec3(0.0f, 2.0f, 1.0f));
	CHECK(clipDecalToSurface(projection, below).triangles.empty());
	DecalSurfaceTriangle noMarks = inside;
	noMarks.noMarks = true;
	CHECK(clipDecalToSurface(projection, noMarks).triangles.empty());
	DecalSurfaceTriangle back = inside;
	back.normal = glm::vec3(0.0f, -1.0f, 0.0f);
	CHECK(clipDecalToSurface(projection, back).triangles.empty());
	DecalSurfaceTriangle degenerate = inside;
	degenerate.normal = glm::vec3(0.0f);
	CHECK(clipDecalToSurface(projection, degenerate).triangles.empty());
	CHECK(clipDecalToSurface(DecalProjection {}, inside).triangles.empty());

	// Batching merges fragments by non-empty material in first-seen order.
	DecalFragment stoneA;
	stoneA.material = "stone";
	stoneA.triangles = { triangle };
	DecalFragment anonymous;
	anonymous.triangles = { insideFragment.triangles.front(), insideFragment.triangles.front() };
	DecalFragment stoneB;
	stoneB.material = "stone";
	stoneB.triangles = { triangle, triangle };
	DecalFragment metal;
	metal.material = "metal";
	metal.triangles = { triangle };
	DecalFragment empty;
	empty.material = "stone";
	const std::vector<DecalBatch> batches = batchDecalFragments(
		std::array<DecalFragment, 5> { stoneA, anonymous, stoneB, metal, empty });
	REQUIRE(batches.size() == 3);
	CHECK(batches[0].material == "stone");
	CHECK(batches[0].triangles.size() == 3);
	CHECK(batches[1].material.empty());
	CHECK(batches[1].triangles.size() == 2);
	CHECK(batches[2].material == "metal");
	CHECK(batches[2].triangles.size() == 1);
}

TEST_CASE("A clipped decal copies the skinning of the skinned mesh it was cut from", "[decals][clip]")
{
	const DecalProjection projection = projectDecal(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
		glm::vec2(2.0f, 2.0f), 0.5f);
	REQUIRE(projection.valid);

	// A skinned floor triangle: corner 0 fully on joint 2, corner 1 on joint 4, corner 2 split
	// across joints 4 and 6.
	DecalSurfaceTriangle skinned = floorTriangle(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 0.0f, 1.0f));
	skinned.skin[0] = DecalSkin { glm::uvec4(2u, 0u, 0u, 0u), glm::vec4(1.0f, 0.0f, 0.0f, 0.0f) };
	skinned.skin[1] = DecalSkin { glm::uvec4(4u, 0u, 0u, 0u), glm::vec4(1.0f, 0.0f, 0.0f, 0.0f) };
	skinned.skin[2] = DecalSkin { glm::uvec4(4u, 6u, 0u, 0u), glm::vec4(0.25f, 0.75f, 0.0f, 0.0f) };

	// A corner of the clipped triangle that sits on a source corner keeps that corner's skin.
	const DecalFragment whole = clipDecalToSurface(projection, skinned);
	REQUIRE(whole.triangles.size() == 1);
	const DecalTriangle& triangle = whole.triangles.front();
	CHECK(triangle.skin[0].joints == glm::uvec4(2u, 0u, 0u, 0u));
	CHECK(triangle.skin[0].weights.x == Catch::Approx(1.0f));
	CHECK(triangle.skin[1].joints == glm::uvec4(4u, 0u, 0u, 0u));
	// The weighted corner keeps both of its joints, at its own weights.
	// The four influences come out largest-first: joint 6 carries 0.75, joint 4 the 0.25.
	CHECK(triangle.skin[2].joints.x == 6u);
	CHECK(triangle.skin[2].joints.y == 4u);
	CHECK(triangle.skin[2].weights.x == Catch::Approx(0.75f).margin(1e-4f));
	CHECK(triangle.skin[2].weights.y == Catch::Approx(0.25f).margin(1e-4f));

	// A cut vertex takes a blend of the two corners on its edge: half way between corner 0 (joint
	// 2) and corner 1 (joint 4) is 0.5/0.5, and the weights always sum to one.
	DecalSkin halfway = decalSkinAt(skinned, glm::vec3(0.5f, 0.5f, 0.0f));
	CHECK(halfway.skinned());
	CHECK(halfway.weights.x + halfway.weights.y == Catch::Approx(1.0f).margin(1e-4f));
	CHECK(halfway.joints.x == 2u);
	CHECK(halfway.joints.y == 4u);
	CHECK(halfway.weights.x == Catch::Approx(0.5f).margin(1e-4f));
	CHECK(halfway.weights.y == Catch::Approx(0.5f).margin(1e-4f));

	// Only the four strongest influences survive: a triangle with twelve distinct joints across
	// its corners keeps the four largest weights, renormalised.
	DecalSurfaceTriangle crowded = floorTriangle(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 0.0f, 1.0f));
	crowded.skin[0] = DecalSkin { glm::uvec4(0u, 1u, 2u, 3u),
		glm::vec4(0.4f, 0.3f, 0.2f, 0.1f) };
	crowded.skin[1] = DecalSkin { glm::uvec4(4u, 5u, 6u, 7u),
		glm::vec4(0.4f, 0.3f, 0.2f, 0.1f) };
	crowded.skin[2] = DecalSkin { glm::uvec4(8u, 9u, 10u, 11u),
		glm::vec4(0.4f, 0.3f, 0.2f, 0.1f) };
	const DecalSkin crowdedSkin = decalSkinAt(crowded, glm::vec3(0.5f, 0.5f, 0.0f));
	CHECK(crowdedSkin.weights.x + crowdedSkin.weights.y + crowdedSkin.weights.z
			+ crowdedSkin.weights.w == Catch::Approx(1.0f).margin(1e-4f));
	CHECK(crowdedSkin.joints == glm::uvec4(0u, 4u, 1u, 5u));
	CHECK(crowdedSkin.weights.x == Catch::Approx(0.2f / 0.7f).margin(1e-4f));

	// Clipping into two triangles carries the skin onto every corner it creates, and an
	// unskinned surface stays all zeros (the vertex shader leaves it where it is).
	const DecalProjection small = projectDecal(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
		glm::vec2(1.0f, 1.0f), 0.5f);
	DecalSurfaceTriangle crossing = floorTriangle(glm::vec3(0.0f), glm::vec3(2.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 0.0f, 2.0f));
	crossing.skin = skinned.skin;
	const DecalFragment clipped = clipDecalToSurface(small, crossing);
	REQUIRE(clipped.triangles.size() == 2);
	for (const DecalTriangle& piece : clipped.triangles) {
		for (const DecalSkin& corner : piece.skin) {
			CHECK(corner.skinned());
			CHECK(corner.weights.x + corner.weights.y + corner.weights.z + corner.weights.w
				== Catch::Approx(1.0f).margin(1e-4f));
		}
	}
	const DecalFragment unskinned = clipDecalToSurface(projection, floorTriangle(glm::vec3(0.0f),
		glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)));
	REQUIRE(unskinned.triangles.size() == 1);
	for (const DecalSkin& corner : unskinned.triangles.front().skin)
		CHECK_FALSE(corner.skinned());
}


TEST_CASE("A floor mirror produces the reflected child view with a clip plane", "[portal][mirror]")
{
	Camera camera;
	camera.setViewMatrix(glm::lookAt(glm::vec3(0.0f, 1.0f, 4.0f), glm::vec3(0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f)));
	camera.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	PortalSurface mirror;
	mirror.centre = glm::vec3(0.0f);
	mirror.normal = glm::vec3(0.0f, 1.0f, 0.0f);
	mirror.halfExtent = glm::vec2(5.0f, 5.0f);
	mirror.kind = PortalKind::Mirror;

	const std::vector<PortalChildView> views = buildPortalViews(camera, spanOf(mirror));
	REQUIRE(views.size() == 1);
	const PortalChildView& child = views.front();
	CHECK(child.valid);
	CHECK(child.depth == 0u);
	CHECK(child.parent == -1);
	CHECK(child.portal == 0u);
	const PlanarReflection reference = planarReflection(camera, mirror.centre, mirror.normal);
	REQUIRE(reference.valid);
	CHECK(glm::length(child.eye - reference.virtualEye) < 1e-4f);
	CHECK(matricesNear(child.viewProjection, reference.virtualViewProjection));
	const float side = glm::dot(glm::vec3(child.clipPlane), camera.position()) + child.clipPlane.w;
	CHECK(side >= 0.0f);
	CHECK(std::abs(std::abs(child.clipPlane.y) - 1.0f) < 1e-4f);

	// Facing away, behind the eye and a degenerate normal all produce nothing.
	PortalSurface away = mirror;
	away.normal = glm::vec3(0.0f, -1.0f, 0.0f);
	CHECK(buildPortalViews(camera, spanOf(away)).empty());
	PortalSurface behind;
	behind.centre = glm::vec3(0.0f, 0.0f, 10.0f);
	behind.normal = glm::vec3(0.0f, 0.0f, -1.0f);
	behind.halfExtent = glm::vec2(1.0f);
	CHECK(buildPortalViews(camera, spanOf(behind)).empty());
	PortalSurface degenerate = mirror;
	degenerate.normal = glm::vec3(0.0f);
	CHECK(buildPortalViews(camera, spanOf(degenerate)).empty());
	CHECK(buildPortalViews(camera, spanOf(mirror), PortalViewSettings { 0u }).empty());
}

TEST_CASE("Nested mirrors recurse breadth-first without reflecting themselves",
	"[portal][mirror]")
{
	Camera camera(ClipSpaceConventions {}, Elv::Util::ClipDepthRange::ZeroToOne);
	camera.setViewMatrix(glm::lookAt(glm::vec3(1.0f, 0.0f, 2.0f), glm::vec3(0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f)));
	camera.setPerspective(glm::radians(75.0f), 1.0f, 0.1f, 100.0f);
	PortalSurface zMirror;
	zMirror.centre = glm::vec3(0.0f);
	zMirror.normal = glm::vec3(0.0f, 0.0f, 1.0f);
	zMirror.halfExtent = glm::vec2(4.0f);
	zMirror.kind = PortalKind::Mirror;
	PortalSurface xMirror;
	xMirror.centre = glm::vec3(0.0f);
	xMirror.normal = glm::vec3(1.0f, 0.0f, 0.0f);
	xMirror.halfExtent = glm::vec2(4.0f);
	xMirror.kind = PortalKind::Mirror;
	const std::vector<PortalSurface> portals { zMirror, xMirror };

	// Depth 1: both mirrors are seen by the root camera, nothing recurses.
	const std::vector<PortalChildView> shallow = buildPortalViews(camera, portals,
		PortalViewSettings { 1u });
	REQUIRE(shallow.size() == 2);
	CHECK(shallow[0].portal == 0u);
	CHECK(shallow[0].parent == -1);
	CHECK(shallow[1].portal == 1u);
	CHECK(shallow[1].parent == -1);

	// Depth 3: the perpendicular mirrors see each other once, then stop (each path already
	// contains the portal it would bounce through next).
	const std::vector<PortalChildView> deep = buildPortalViews(camera, portals,
		PortalViewSettings { 3u });
	REQUIRE(deep.size() == 4);
	CHECK(deep[0].depth == 0u);
	CHECK(deep[0].parent == -1);
	CHECK(deep[1].depth == 0u);
	CHECK(deep[1].parent == -1);
	CHECK(deep[2].depth == 1u);
	CHECK(deep[2].parent == 0);
	CHECK(deep[2].portal == 1u);
	CHECK(deep[3].depth == 1u);
	CHECK(deep[3].parent == 1);
	CHECK(deep[3].portal == 0u);
	// A nested view keeps the clip plane on its own parent's side.
	const float nestedSide = glm::dot(glm::vec3(deep[2].clipPlane), deep[0].eye)
		+ deep[2].clipPlane.w;
	CHECK(nestedSide >= 0.0f);
	CHECK(glm::length(deep[2].eye - deep[0].eye) > 0.0f);
	// One reflection (depth 0) flips winding; two reflections (depth 1) restore it.
	CHECK(deep[0].windingFlipped);
	CHECK(deep[1].windingFlipped);
	CHECK_FALSE(deep[2].windingFlipped);
	CHECK_FALSE(deep[3].windingFlipped);
}

TEST_CASE("Portal child views clip behind the mirror and cull boxes",
	"[portal][clip][cull]")
{
	Camera camera;
	camera.lookAt(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	camera.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	PortalSurface mirror;
	mirror.centre = glm::vec3(0.0f);
	mirror.normal = glm::vec3(0.0f, 0.0f, 1.0f);
	mirror.halfExtent = glm::vec2(2.0f);
	mirror.kind = PortalKind::Mirror;
	const std::vector<PortalChildView> views = buildPortalViews(camera, spanOf(mirror),
		PortalViewSettings { 1u });
	REQUIRE(views.size() == 1u);
	const PortalChildView& child = views.front();
	const glm::mat4 clip = portalClipViewProjection(child);
	CHECK(glm::length(child.view[3]) > 0.0f);
	CHECK(glm::length(child.eye - glm::vec3(0.0f, 0.0f, -3.0f)) < 1e-4f);
	const auto inside = [&](const glm::vec3& point) {
		const glm::vec4 value = clip * glm::fvec4(point, 1.0f);
		if (!(value.w > 1e-5f))
			return false;
		const glm::vec3 ndc = glm::vec3(value) / value.w;
		return std::abs(ndc.x) <= 1.0f && std::abs(ndc.y) <= 1.0f
			&& ndc.z >= 0.0f && ndc.z <= 1.0f;
	};
	// Geometry between the eye and the mirror is reflected; geometry behind it is clipped.
	CHECK(inside(glm::vec3(0.0f, 0.0f, 1.0f)));
	CHECK_FALSE(inside(glm::vec3(0.0f, 0.0f, -1.0f)));
	Elv::Util::Aabb inFront;
	inFront.minimum = glm::vec3(-1.0f, -1.0f, 0.5f);
	inFront.maximum = glm::vec3(1.0f, 1.0f, 1.5f);
	Elv::Util::Aabb behind;
	behind.minimum = glm::vec3(-1.0f, -1.0f, -1.5f);
	behind.maximum = glm::vec3(1.0f, 1.0f, -0.5f);
	Elv::Util::Aabb offScreen;
	offScreen.minimum = glm::vec3(50.0f, 50.0f, 0.5f);
	offScreen.maximum = glm::vec3(52.0f, 52.0f, 1.5f);
	CHECK(portalBoundsVisible(child, inFront));
	CHECK_FALSE(portalBoundsVisible(child, behind));
	CHECK_FALSE(portalBoundsVisible(child, offScreen));
	const std::array<Elv::Util::Aabb, 3> boxes { inFront, behind, offScreen };
	const std::vector<std::size_t> visible = cullPortalScene(child, boxes);
	REQUIRE(visible.size() == 1u);
	CHECK(visible[0] == 0u);
}

TEST_CASE("Bézier topology extracts patches and stitches shared-edge tessellation",
	"[bezier][tessellation]")
{
	const BezierTopology flat = flatLattice(2u, 1u);
	REQUIRE(flat.isValid());
	CHECK(flat.patchCount() == 2u);
	const BezierPatch left = patchAt(flat, 0u, 0u);
	const BezierPatch right = patchAt(flat, 1u, 0u);
	CHECK(left.controlPoints[0] == glm::vec3(0.0f));
	CHECK(left.controlPoints[15] == glm::vec3(1.5f, 0.0f, 1.5f));
	for (std::uint32_t row = 0; row < 4; ++row)
		CHECK(left.controlPoints[row * 4 + 3] == right.controlPoints[row * 4]);
	BezierTopology broken = flat;
	broken.controlPoints.pop_back();
	CHECK_FALSE(broken.isValid());
	CHECK(tessellateBezierSurface(broken, glm::vec3(0.0f)).patches.empty());
	CHECK(patchAt(flat, 2u, 0u).controlPoints[0] == glm::vec3(0.0f));

	// A flat patch stays at minLevel; curvature raises the level and depth lowers it.
	const BezierTessellationSettings settings;
	CHECK(bezierPatchLevel(left, glm::vec3(0.0f, 1.0f, 0.0f), settings) == 1u);
	BezierTopology curved = flat;
	curved.controlPoints[7 + 1] += glm::vec3(0.0f, 4.0f, 0.0f);
	const BezierPatch curvedPatch = patchAt(curved, 0u, 0u);
	const std::uint32_t nearLevel = bezierPatchLevel(curvedPatch, glm::vec3(0.0f, 1.0f, 0.0f),
		settings);
	const std::uint32_t farLevel = bezierPatchLevel(curvedPatch, glm::vec3(0.0f, 1.0f, 100.0f),
		settings);
	CHECK(nearLevel > 1u);
	CHECK(farLevel <= nearLevel);
	BezierTessellationSettings capped;
	capped.maxLevel = 2u;
	CHECK(bezierPatchLevel(curvedPatch, glm::vec3(0.0f), capped) <= 2u);

	// Tessellation: the curved patch's level is stitched onto its flat neighbour.
	const BezierTessellation surface = tessellateBezierSurface(curved, glm::vec3(0.0f, 1.0f, 0.0f));
	REQUIRE(surface.patches.size() == 2);
	const BezierPatchMesh& first = surface.patches[0];
	const BezierPatchMesh& second = surface.patches[1];
	CHECK(first.level > 1u);
	CHECK(first.level == second.level);
	CHECK(first.vertices.size() == std::size_t(first.level + 1u) * (first.level + 1u));
	CHECK(first.indices.size() == std::size_t(first.level) * first.level * 6u);
	CHECK(surface.vertexCount() == first.vertices.size() + second.vertices.size());
	CHECK(surface.triangleCount() == (first.indices.size() + second.indices.size()) / 3u);

	// Shared boundary vertices coincide: no T-junction between the two patches.
	const std::uint32_t stride = first.level + 1u;
	for (std::uint32_t row = 0; row < stride; ++row) {
		const glm::vec3& fromFirst = first.vertices[row * stride + first.level].position;
		const glm::vec3& fromSecond = second.vertices[row * stride].position;
		CHECK(glm::length(fromFirst - fromSecond) < 1e-4f);
	}

	// UVs are the patch parameters, vertices carry a unit normal, and winding agrees with it.
	for (const BezierMeshVertex& vertex : first.vertices) {
		CHECK(vertex.uv.x >= 0.0f);
		CHECK(vertex.uv.x <= 1.0f);
		CHECK(vertex.uv.y >= 0.0f);
		CHECK(vertex.uv.y <= 1.0f);
		CHECK(std::abs(glm::length(vertex.normal) - 1.0f) < 1e-4f);
	}
	const std::uint32_t a = first.indices[0];
	const std::uint32_t b = first.indices[1];
	const std::uint32_t c = first.indices[2];
	const glm::vec3 face = glm::cross(first.vertices[b].position - first.vertices[a].position,
		first.vertices[c].position - first.vertices[a].position);
	CHECK(glm::dot(glm::normalize(face), first.vertices[a].normal) > 0.0f);
}

TEST_CASE("Flare visibility projects, fades, scales and occludes against the depth pyramid",
	"[occlusion][flare]")
{
	const glm::mat4 view = glm::lookAt(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 viewProjection = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f)
		* view;
	LensFlare flare;
	flare.worldPosition = glm::vec3(0.0f);
	flare.worldSize = 0.2f;
	flare.colour = glm::vec3(1.0f, 0.5f, 0.25f);
	const glm::vec2 viewport(800.0f, 600.0f);

	// No depth source: visible, centred, size 0.2 / 3 * 300 = 20 px, full edge fade.
	const std::vector<ScreenFlare> open = resolveScreenFlares(spanOf(flare), viewProjection, viewport,
		nullptr);
	REQUIRE(open.size() == 1);
	CHECK(open.front().visible);
	CHECK(open.front().visibility == Catch::Approx(1.0f));
	CHECK(std::abs(open.front().ndc.x) < 1e-4f);
	CHECK(std::abs(open.front().ndc.y) < 1e-4f);
	CHECK(open.front().sizePixels == Catch::Approx(20.0f).margin(1e-3f));
	CHECK(open.front().colour == flare.colour);

	// Size clamps both ways.
	LensFlare huge = flare;
	huge.worldSize = 100.0f;
	CHECK(resolveScreenFlares(spanOf(huge), viewProjection, viewport, nullptr).front().sizePixels
		== Catch::Approx(64.0f));
	LensFlare tiny = flare;
	tiny.worldSize = 0.001f;
	CHECK(resolveScreenFlares(spanOf(tiny), viewProjection, viewport, nullptr).front().sizePixels
		== Catch::Approx(2.0f));

	// Behind the eye, off-screen, disabled and beyond maxDistance are all invisible.
	LensFlare behind = flare;
	behind.worldPosition = glm::vec3(0.0f, 0.0f, 10.0f);
	CHECK_FALSE(resolveScreenFlares(spanOf(behind), viewProjection, viewport, nullptr).front().visible);
	LensFlare offscreen = flare;
	offscreen.worldPosition = glm::vec3(100.0f, 0.0f, 0.0f);
	CHECK_FALSE(resolveScreenFlares(spanOf(offscreen), viewProjection, viewport, nullptr)
			.front().visible);
	LensFlare disabled = flare;
	disabled.enabled = false;
	const ScreenFlare disabledResult = resolveScreenFlares(spanOf(disabled), viewProjection, viewport,
		nullptr).front();
	CHECK_FALSE(disabledResult.visible);
	CHECK(disabledResult.visibility == 0.0f);
	FlareSettings shortRange;
	shortRange.maxDistance = 1.0f;
	CHECK_FALSE(resolveScreenFlares(spanOf(flare), viewProjection, viewport, nullptr, shortRange)
			.front().visible);

	// Edge fade ramps to zero at the NDC edge; margin 0 keeps full visibility inside.
	CHECK(screenEdgeFade(glm::vec2(0.0f), 0.1f) == Catch::Approx(1.0f));
	CHECK(screenEdgeFade(glm::vec2(0.95f, 0.0f), 0.1f) == Catch::Approx(0.5f));
	CHECK(screenEdgeFade(glm::vec2(1.0f, 0.0f), 0.1f) == Catch::Approx(0.0f));
	CHECK(screenEdgeFade(glm::vec2(0.99f, 0.0f), 0.0f) == Catch::Approx(1.0f));
	LensFlare nearEdge = flare;
	nearEdge.worldPosition = glm::vec3(1.645f, 0.0f, 0.0f);
	const ScreenFlare edgeResult = resolveScreenFlares(spanOf(nearEdge), viewProjection, viewport,
		nullptr).front();
	CHECK(edgeResult.visibility == Catch::Approx(screenEdgeFade(edgeResult.ndc, 0.1f)));
	CHECK(edgeResult.visibility < 1.0f);
	CHECK(edgeResult.visible);

	// Occlusion: the pyramid's far depth leaves the flare visible, a near depth hides it.
	HierarchicalDepthBuffer farDepth(8, 8, DepthPolarity::ZeroIsNear,
		Elv::Util::ClipDepthRange::MinusOneToOne);
	CHECK_FALSE(farDepth.isBuilt());
	const std::vector<float> farPixels(64, 1.0f);
	REQUIRE(farDepth.build(farPixels));
	const ScreenFlare visibleResult = resolveScreenFlares(spanOf(flare), viewProjection, viewport,
		&farDepth).front();
	CHECK(visibleResult.visible);
	CHECK(visibleResult.visibility == Catch::Approx(1.0f));

	HierarchicalDepthBuffer nearDepth(8, 8, DepthPolarity::ZeroIsNear,
		Elv::Util::ClipDepthRange::MinusOneToOne);
	const std::vector<float> nearPixels(64, 0.0f);
	REQUIRE(nearDepth.build(nearPixels));
	const ScreenFlare hiddenResult = resolveScreenFlares(spanOf(flare), viewProjection, viewport,
		&nearDepth).front();
	CHECK_FALSE(hiddenResult.visible);
	CHECK(hiddenResult.visibility == 0.0f);

	// An allocated but unbuilt pyramid answers Unknown, which never hides a flare.
	HierarchicalDepthBuffer unbuilt(8, 8, DepthPolarity::ZeroIsNear,
		Elv::Util::ClipDepthRange::MinusOneToOne);
	CHECK(resolveScreenFlares(spanOf(flare), viewProjection, viewport, &unbuilt).front().visible);

	// One output per input, in order.
	const std::vector<ScreenFlare> many = resolveScreenFlares(std::array<LensFlare, 3>{ flare, disabled, behind },
		viewProjection, viewport, nullptr);
	REQUIRE(many.size() == 3);
	CHECK(many[0].visible);
	CHECK_FALSE(many[1].visible);
	CHECK_FALSE(many[2].visible);
}

TEST_CASE("The image-space lens-flare layer adds ghosts, a halo and a streak over the screen list",
	"[occlusion][flare][lensflare]")
{
	// The cubic window: 1 at the centre, 0.5 at half the radius, 0 at and beyond the radius, and
	// zero for a degenerate radius.
	CHECK(flareWindow(0.0f, 0.0f, 1.0f) == Catch::Approx(1.0f));
	CHECK(flareWindow(0.5f, 0.0f, 1.0f) == Catch::Approx(0.5f));
	CHECK(flareWindow(1.0f, 0.0f, 1.0f) == Catch::Approx(0.0f));
	CHECK(flareWindow(3.0f, 0.0f, 1.0f) == Catch::Approx(0.0f));
	CHECK(flareWindow(0.0f, 0.0f, 0.0f) == 0.0f);

	ScreenFlare flare;
	flare.ndc = glm::vec2(0.5f, 0.0f);
	flare.sizePixels = 40.0f;
	flare.visibility = 1.0f;
	flare.colour = glm::vec3(1.0f, 0.5f, 0.25f);
	flare.visible = true;
	constexpr std::uint32_t width = 800;
	constexpr std::uint32_t height = 400;
	const glm::vec2 lightUv = flare.ndc * 0.5f + glm::vec2(0.5f);

	// Zero cases: no flares, an invisible flare, zero visibility and zero intensity.
	CHECK(lensFlareLayer({}, lightUv, width, height) == glm::vec3(0.0f));
	ScreenFlare invisible = flare;
	invisible.visible = false;
	CHECK(lensFlareLayer(spanOf(invisible), lightUv, width, height) == glm::vec3(0.0f));
	invisible.visible = true;
	invisible.visibility = 0.0f;
	CHECK(lensFlareLayer(spanOf(invisible), lightUv, width, height) == glm::vec3(0.0f));
	LensFlareLookSettings dark;
	dark.intensity = 0.0f;
	CHECK(lensFlareLayer(spanOf(flare), lightUv, width, height, dark) == glm::vec3(0.0f));

	// The scene passes through and the layer adds on top.
	const glm::vec3 scene(0.2f, 0.4f, 0.6f);
	const glm::vec3 atLight = lensFlareLayer(spanOf(flare), lightUv, width, height);
	CHECK(glm::length(lensFlarePixel(scene, spanOf(flare), lightUv, width, height)
		- (scene + atLight)) < 1e-6f);

	// Linearity in intensity, visibility and colour.
	LensFlareLookSettings doubled;
	doubled.intensity = 2.0f;
	CHECK(glm::length(lensFlareLayer(spanOf(flare), lightUv, width, height, doubled)
		- atLight * 2.0f) < 1e-5f);
	ScreenFlare halfVisibility = flare;
	halfVisibility.visibility = 0.5f;
	CHECK(glm::length(lensFlareLayer(spanOf(halfVisibility), lightUv, width, height)
		- atLight * 0.5f) < 1e-5f);
	ScreenFlare recoloured = flare;
	recoloured.colour = flare.colour * glm::vec3(0.5f, 2.0f, 1.0f);
	CHECK(glm::length(lensFlareLayer(spanOf(recoloured), lightUv, width, height)
		- atLight * glm::vec3(0.5f, 2.0f, 1.0f)) < 1e-5f);

	// Ghosts only: one ghost halfway to the centre. With aspect 2 the light sits at (0.5, 0)
	// height units, so the ghost is at (0.25, 0) - uv (0.625, 0.5) - and the light itself is
	// outside the ghost disc.
	LensFlareLookSettings ghostOnly;
	ghostOnly.ghostCount = 1;
	ghostOnly.ghostSpacing = 0.5f;
	ghostOnly.haloWeight = 0.0f;
	ghostOnly.streakWeight = 0.0f;
	const glm::vec2 ghostUv(0.5f + 0.25f / 2.0f, 0.5f);
	CHECK(glm::length(lensFlareLayer(spanOf(flare), ghostUv, width, height, ghostOnly)
		- flare.colour) < 1e-5f);
	CHECK(glm::length(lensFlareLayer(spanOf(flare), lightUv, width, height, ghostOnly)) < 1e-6f);

	// Halo only: a ring of radius 0.3 around the screen centre, zero at the centre and beyond
	// the ring's half-width.
	LensFlareLookSettings haloOnly;
	haloOnly.ghostCount = 0;
	haloOnly.haloWeight = 1.0f;
	haloOnly.haloRadius = 0.3f;
	haloOnly.haloThickness = 0.1f;
	haloOnly.streakWeight = 0.0f;
	CHECK(glm::length(lensFlareLayer(spanOf(flare), glm::vec2(0.5f, 0.8f), width, height, haloOnly)
		- flare.colour) < 1e-4f);
	CHECK(glm::length(lensFlareLayer(spanOf(flare), glm::vec2(0.5f, 0.5f), width, height, haloOnly))
		< 1e-6f);
	CHECK(glm::length(lensFlareLayer(spanOf(flare), glm::vec2(0.5f, 0.95f), width, height, haloOnly))
		< 1e-6f);

	// Streak only: a horizontal band through the light, half full weight at half the length and
	// zero beyond it or above the band.
	LensFlareLookSettings streakOnly;
	streakOnly.ghostCount = 0;
	streakOnly.haloWeight = 0.0f;
	streakOnly.streakWeight = 1.0f;
	streakOnly.streakLength = 0.4f;
	streakOnly.streakWidth = 0.05f;
	CHECK(glm::length(lensFlareLayer(spanOf(flare), lightUv, width, height, streakOnly)
		- flare.colour) < 1e-5f);
	CHECK(glm::length(lensFlareLayer(spanOf(flare), glm::vec2(0.5f + 0.3f / 2.0f, 0.5f), width,
		height, streakOnly) - flare.colour * 0.5f) < 1e-4f);
	CHECK(glm::length(lensFlareLayer(spanOf(flare), glm::vec2(0.975f, 0.5f), width, height,
		streakOnly)) < 1e-6f);
	CHECK(glm::length(lensFlareLayer(spanOf(flare), glm::vec2(0.65f, 0.6f), width, height,
		streakOnly)) < 1e-6f);

	// Angular noise mask: zero strength is exactly the legacy streak; a nonzero strength
	// modulates the streak by angle/radius but stays in its [0.35, 1] band.
	CHECK(flareStreakNoise(glm::vec2(0.2f, 0.0f), streakOnly) == Catch::Approx(1.0f));
	LensFlareLookSettings noisy = streakOnly;
	noisy.streakNoiseStrength = 1.0f;
	noisy.streakNoiseFrequency = 8.0f;
	const float noiseA = flareStreakNoise(glm::vec2(0.2f, 0.0f), noisy);
	const float noiseB = flareStreakNoise(glm::vec2(0.0f, 0.2f), noisy);
	CHECK(noiseA >= 0.35f);
	CHECK(noiseA <= 1.0f);
	CHECK(std::abs(noiseA - noiseB) > 1e-4f);
	CHECK(glm::length(lensFlareLayer(spanOf(flare), glm::vec2(0.65f, 0.5f), width, height,
		noisy) - lensFlareLayer(spanOf(flare), glm::vec2(0.65f, 0.5f), width, height,
		streakOnly)) > 1e-4f);

	// Per-ghost chromatic aberration separates the RGB ghost centers while the green
	// channel keeps the legacy ghost position.
	LensFlareLookSettings chromatic = ghostOnly;
	chromatic.ghostChromaticAberration = 0.1f;
	const glm::vec3 separated = lensFlareLayer(spanOf(flare), ghostUv, width, height, chromatic);
	CHECK(separated.g > separated.r);
	CHECK(separated.g > separated.b);

	// Caps: the layer ignores flares past MaximumFlares and ghosts past MaximumGhosts.
	const std::vector<ScreenFlare> crowd(LensFlareLookSettings::MaximumFlares + 5, flare);
	const std::vector<ScreenFlare> full(LensFlareLookSettings::MaximumFlares, flare);
	CHECK(glm::length(lensFlareLayer(crowd, lightUv, width, height)
		- lensFlareLayer(full, lightUv, width, height)) < 1e-5f);
	LensFlareLookSettings many = LensFlareLookSettings {};
	many.ghostCount = 1000;
	LensFlareLookSettings capped = LensFlareLookSettings {};
	capped.ghostCount = LensFlareLookSettings::MaximumGhosts;
	CHECK(glm::length(lensFlareLayer(spanOf(flare), lightUv, width, height, many)
		- lensFlareLayer(spanOf(flare), lightUv, width, height, capped)) < 1e-5f);

	// Superposition: two flares contribute the sum of their own layers.
	ScreenFlare other = flare;
	other.ndc = glm::vec2(-0.5f, 0.0f);
	const std::array<ScreenFlare, 2> pair { flare, other };
	CHECK(glm::length(lensFlareLayer(pair, ghostUv, width, height, ghostOnly)
		- (lensFlareLayer(spanOf(flare), ghostUv, width, height, ghostOnly)
			+ lensFlareLayer(spanOf(other), ghostUv, width, height, ghostOnly))) < 1e-5f);
}

TEST_CASE("A lightgrid field samples trilinearly and converts into a probe grid", "[lightgrid]")
{
	LightgridField field;
	field.minimum = glm::vec3(0.0f);
	field.maximum = glm::vec3(1.0f, 1.0f, 1.0f);
	field.counts = glm::uvec3(2u, 2u, 1u);
	field.irradiance = { { 0.0f, 0.0f, 0.0f }, { 2.0f, 0.0f, 0.0f }, { 0.0f, 4.0f, 0.0f },
		{ 2.0f, 4.0f, 0.0f } };
	REQUIRE(field.isValid());
	CHECK(glm::length(field.sample(glm::vec3(0.5f, 0.5f, 0.0f)) - glm::vec3(1.0f, 2.0f, 0.0f))
		< 1e-4f);
	CHECK(glm::length(field.sample(glm::vec3(-5.0f, 5.0f, 2.0f)) - glm::vec3(0.0f, 4.0f, 0.0f))
		< 1e-4f);
	const auto grid = field.toProbeGrid();
	REQUIRE(grid.isValid());
	const glm::vec3 position(0.25f, 0.75f, 0.0f);
	CHECK(glm::length(grid.irradiance(position, glm::vec3(0.0f, 1.0f, 0.0f))
			- field.sample(position)) < 1e-4f);
	LightgridField broken = field;
	broken.irradiance.pop_back();
	CHECK_FALSE(broken.isValid());
	CHECK(broken.sample(glm::vec3(0.5f)) == glm::vec3(0.0f));
	CHECK_FALSE(broken.toProbeGrid().isValid());

	LightgridField single;
	single.maximum = glm::vec3(1.0f);
	single.counts = glm::uvec3(1u);
	single.irradiance = { glm::vec3(0.3f, 0.4f, 0.5f) };
	REQUIRE(single.isValid());
	CHECK(single.sample(glm::vec3(99.0f)) == glm::vec3(0.3f, 0.4f, 0.5f));

	// The shared trilinear helper: the mean of a 2x2x2 grid at the centre, empty counts -> zero.
	std::vector<glm::vec3> values;
	for (int z = 0; z < 2; ++z)
		for (int y = 0; y < 2; ++y)
			for (int x = 0; x < 2; ++x)
				values.emplace_back(float(x), float(y), float(z));
	CHECK(glm::length(Lotte::Material::sampleTrilinearGrid(glm::vec3(0.0f), glm::vec3(1.0f),
			glm::uvec3(2u), values, glm::vec3(0.5f)) - glm::vec3(0.5f)) < 1e-4f);
	CHECK(Lotte::Material::sampleTrilinearGrid(glm::vec3(0.0f), glm::vec3(1.0f),
		glm::uvec3(0u), values, glm::vec3(0.5f)) == glm::vec3(0.0f));
}

TEST_CASE("Fog volumes sum density with falloff and bake into a froxel volume", "[fog][volume]")
{
	FogVolumeScene ambient;
	ambient.ambientDensity = 0.1f;
	ambient.ambientScattering = glm::vec3(0.2f, 0.3f, 0.4f);
	CHECK(ambient.densityAt(glm::vec3(12.0f)) == Catch::Approx(0.1f));
	CHECK(glm::length(ambient.scatteringAt(glm::vec3(12.0f)) - ambient.ambientScattering) < 1e-5f);

	// A hard box: full density inside, zero outside, its scattering colour where only it is.
	FogVolumeScene boxScene;
	FogVolume box;
	box.centre = glm::vec3(5.0f, 0.0f, 0.0f);
	box.halfExtent = glm::vec3(1.0f);
	box.density = 2.0f;
	box.falloff = 0.0f;
	box.scattering = glm::vec3(1.0f, 0.0f, 0.0f);
	boxScene.volumes.push_back(box);
	CHECK(boxScene.densityAt(box.centre) == Catch::Approx(2.0f));
	CHECK(boxScene.densityAt(glm::vec3(7.0f, 0.0f, 0.0f)) == Catch::Approx(0.0f));
	CHECK(glm::length(boxScene.scatteringAt(box.centre) - glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-5f);
	CHECK(boxScene.scatteringAt(glm::vec3(7.0f, 0.0f, 0.0f)) == glm::vec3(0.0f));

	// Smooth falloff over the outer half of the half-extent: full inside, half at q = 0.75.
	FogVolumeScene softScene;
	FogVolume soft = box;
	soft.centre = glm::vec3(0.0f);
	soft.halfExtent = glm::vec3(2.0f);
	soft.density = 1.0f;
	soft.falloff = 0.5f;
	softScene.volumes.push_back(soft);
	CHECK(softScene.densityAt(glm::vec3(0.0f, 0.0f, 1.0f)) == Catch::Approx(1.0f));
	CHECK(softScene.densityAt(glm::vec3(0.0f, 0.0f, 1.5f)) == Catch::Approx(0.5f));
	CHECK(softScene.densityAt(glm::vec3(0.0f, 0.0f, 2.0f)) == Catch::Approx(0.0f));

	// Overlapping volumes sum their density and mix their scattering by density weight.
	FogVolumeScene overlap;
	FogVolume first;
	first.density = 1.0f;
	first.halfExtent = glm::vec3(10.0f);
	first.falloff = 0.0f;
	first.scattering = glm::vec3(1.0f, 0.0f, 0.0f);
	FogVolume second = first;
	second.density = 2.0f;
	second.scattering = glm::vec3(0.0f, 0.0f, 1.0f);
	overlap.volumes = { first, second };
	CHECK(overlap.densityAt(glm::vec3(0.0f)) == Catch::Approx(3.0f));
	CHECK(glm::length(overlap.scatteringAt(glm::vec3(0.0f)) - glm::vec3(1.0f / 3.0f, 0.0f,
			2.0f / 3.0f)) < 1e-5f);

	// Baking: empty scene is transparent, dense ambient attenuates by its cell thickness.
	const FroxelVolume clear = bakeFogVolume(FogVolumeScene {}, glm::vec3(0.0f), glm::vec3(1.0f),
		glm::uvec3(1u));
	CHECK(clear.transmittance.size() == 1);
	CHECK(clear.transmittance[0] == Catch::Approx(1.0f));
	CHECK(clear.inscatter[0] == glm::vec3(0.0f));
	const FroxelVolume dense = bakeFogVolume(ambient, glm::vec3(0.0f), glm::vec3(1.0f),
		glm::uvec3(1u));
	REQUIRE(dense.transmittance.size() == 1);
	const float expectedTransmittance = std::exp(-0.1f);
	CHECK(dense.transmittance[0] == Catch::Approx(expectedTransmittance));
	CHECK(glm::length(dense.inscatter[0]
			- ambient.ambientScattering * (1.0f - expectedTransmittance)) < 1e-4f);
	const FroxelVolume none = bakeFogVolume(ambient, glm::vec3(0.0f), glm::vec3(1.0f),
		glm::uvec3(0u, 1u, 1u));
	CHECK(none.width == 0u);
	CHECK(none.transmittance.empty());
}

TEST_CASE("Sky shells blend the scrolling cloud layer over the sky cubemap", "[sky][shell]")
{
	const Lotte::Material::CubemapImage skyRed =
		Lotte::Material::CubemapImage::constant(1, glm::vec3(1.0f, 0.0f, 0.0f));
	const Lotte::Material::CubemapImage cloudsBlue =
		Lotte::Material::CubemapImage::constant(1, glm::vec3(0.0f, 0.0f, 1.0f));
	SkyShell shell;
	shell.outer = 10.0f;
	shell.inner = 2.0f;
	shell.cloudHeight = 5.0f;
	shell.cloudOpacity = 0.5f;
	shell.cloudScroll = glm::vec2(0.0f);
	const glm::vec3 up(0.0f, 1.0f, 0.0f);
	const glm::vec3 blended = sampleSkyShell(skyRed, cloudsBlue, shell, up, 0.0f);
	CHECK(glm::length(blended - glm::vec3(0.5f, 0.0f, 0.5f)) < 1e-4f);

	// Opacity clamps; disabled, absent or misconfigured clouds fall back to the sky sample.
	shell.cloudOpacity = 2.0f;
	CHECK(glm::length(sampleSkyShell(skyRed, cloudsBlue, shell, up, 0.0f)
			- glm::vec3(0.0f, 0.0f, 1.0f)) < 1e-4f);
	shell.cloudOpacity = 0.0f;
	CHECK(glm::length(sampleSkyShell(skyRed, cloudsBlue, shell, up, 0.0f)
			- glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-4f);
	shell.cloudOpacity = 1.0f;
	const Lotte::Material::CubemapImage invalidClouds;
	CHECK(glm::length(sampleSkyShell(skyRed, invalidClouds, shell, up, 0.0f)
			- glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-4f);
	SkyShell badHeight = shell;
	badHeight.cloudHeight = 1.0f;
	CHECK(glm::length(sampleSkyShell(skyRed, cloudsBlue, badHeight, up, 0.0f)
			- glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-4f);
	SkyShell inverted = shell;
	inverted.inner = 20.0f;
	CHECK(glm::length(sampleSkyShell(skyRed, cloudsBlue, inverted, up, 0.0f)
			- glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-4f);
	CHECK(sampleSkyShell(skyRed, cloudsBlue, shell, glm::vec3(0.0f), 0.0f) == glm::vec3(0.0f));
	CHECK(sampleSkyShell(Lotte::Material::CubemapImage {}, cloudsBlue, shell, up, 0.0f)
		== glm::vec3(0.0f));

	// The cloud layer scrolls in yaw: +Z at time 0, +X after a quarter turn.
	Lotte::Material::CubemapImage directions;
	directions.size = 1;
	for (std::vector<glm::vec3>& face : directions.faces)
		face.assign(1, glm::vec3(0.0f));
	directions.faces[0][0] = glm::vec3(1.0f, 0.0f, 0.0f); // +X
	directions.faces[4][0] = glm::vec3(0.0f, 1.0f, 0.0f); // +Z
	const Lotte::Material::CubemapImage black =
		Lotte::Material::CubemapImage::constant(1, glm::vec3(0.0f));
	SkyShell scroll = shell;
	scroll.cloudOpacity = 1.0f;
	scroll.cloudScroll = glm::vec2(1.5707963f, 0.0f); // 90 degrees per second
	const glm::vec3 forward(0.0f, 0.0f, 1.0f);
	const glm::vec3 atStart = sampleSkyShell(black, directions, scroll, forward, 0.0f);
	const glm::vec3 afterTurn = sampleSkyShell(black, directions, scroll, forward, 1.0f);
	CHECK(glm::length(atStart - glm::vec3(0.0f, 1.0f, 0.0f)) < 1e-4f);
	CHECK(glm::length(afterTurn - glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-4f);
}

TEST_CASE("MeshData carries patch topology and Bézier displacement modifies its lattice",
	  "[bezier][tessellation][mesh]")
{
	MeshData mesh { VertexLayoutBuilder {}.with(VertexChannel::Position).build() };
	CHECK(mesh.patchCount() == 0u);
	MeshPatch patch;
	patch.controlPoints[0] = glm::vec3(1.0f, 0.0f, 0.0f);
	patch.material = 2u;
	mesh.addPatch(patch);
	REQUIRE(mesh.patchCount() == 1u);
	CHECK(mesh.patches()[0].material == 2u);
	CHECK(mesh.patches()[0].controlPoints[0] == glm::vec3(1.0f, 0.0f, 0.0f));

	BezierTopology topology;
	topology.patchesU = 1;
	topology.patchesV = 1;
	topology.controlPoints.assign(16, glm::vec3(1.0f, 0.0f, 0.0f));
	BezierDisplacementSettings displacement;
	displacement.amplitude = 0.5f;
	displacement.frequency = 1.0f;
	displacement.direction = glm::vec3(0.0f, 1.0f, 0.0f);
	REQUIRE(displaceBezierTopology(topology, displacement) == 16u);
	CHECK(topology.controlPoints[0].y ==
	      Catch::Approx(0.5f * std::sin(1.0f) * std::cos(0.0f)).margin(1e-5f));
	const glm::vec3 displaced = topology.controlPoints[0];
	BezierDisplacementSettings zero;
	CHECK(displaceBezierTopology(topology, zero) == 0u);
	CHECK(topology.controlPoints[0] == displaced);

	mesh.clear();
	CHECK(mesh.patchCount() == 0u);
}



