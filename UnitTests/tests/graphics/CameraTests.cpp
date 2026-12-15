#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>

using Elv::Util::Aabb;
using Lotte::Gfx::Camera;
using Lotte::Gfx::ClipSpaceConventions;
using Lotte::Gfx::Ray;

namespace {

/// @brief A box centred at @p centre with a half extent of @p half.
Aabb boxAt(glm::vec3 centre, float half = 0.5f)
{
	return Aabb { centre - glm::vec3(half), centre + glm::vec3(half) };
}

/// @brief True when every element of a matrix is finite.
bool allFinite(const glm::mat4& matrix)
{
	for (int column = 0; column < 4; ++column)
		for (int row = 0; row < 4; ++row)
			if (!std::isfinite(matrix[column][row]))
				return false;
	return true;
}

} // namespace

TEST_CASE("The default camera looks down -z", "[camera][gfx]")
{
	const Camera camera;
	CHECK(camera.position() == glm::vec3(0.0f));
	const glm::vec3 forward = camera.forward();
	CHECK(forward.x == Catch::Approx(0.0f).margin(1e-6f));
	CHECK(forward.y == Catch::Approx(0.0f).margin(1e-6f));
	CHECK(forward.z == Catch::Approx(-1.0f).margin(1e-6f));
	CHECK_FALSE(camera.isOrthographic());
}

TEST_CASE("lookAt places the eye and points the view", "[camera][gfx]")
{
	Camera camera;
	camera.lookAt(glm::vec3(0.0f, 2.0f, 10.0f), glm::vec3(0.0f, 0.0f, 0.0f));
	CHECK(camera.position().x == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(camera.position().y == Catch::Approx(2.0f).margin(1e-5f));
	CHECK(camera.position().z == Catch::Approx(10.0f).margin(1e-5f));
	const glm::vec3 expected = glm::normalize(glm::vec3(0.0f, -2.0f, -10.0f));
	CHECK(camera.forward().x == Catch::Approx(expected.x).margin(1e-5f));
	CHECK(camera.forward().y == Catch::Approx(expected.y).margin(1e-5f));
	CHECK(camera.forward().z == Catch::Approx(expected.z).margin(1e-5f));
}

TEST_CASE("The frustum bounds what the camera can see", "[camera][gfx]")
{
	Camera camera;
	camera.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const auto frustum = camera.frustum();
	REQUIRE(frustum.isValid());

	CHECK(frustum.intersects(boxAt(glm::vec3(0.0f, 0.0f, -5.0f))));   // straight ahead
	CHECK_FALSE(frustum.intersects(boxAt(glm::vec3(0.0f, 0.0f, 5.0f)))); // behind the eye
	// Entirely between the eye and the near plane: everything this near is clipped away.
	CHECK_FALSE(frustum.intersects(boxAt(glm::vec3(0.0f, 0.0f, -0.05f), 0.03f)));
	CHECK_FALSE(frustum.intersects(boxAt(glm::vec3(0.0f, 0.0f, -200.0f)))); // past the far plane
	CHECK_FALSE(frustum.intersects(boxAt(glm::vec3(50.0f, 0.0f, -5.0f)))); // off to the side
}

TEST_CASE("The projection mirrors for a y-down backend but the rays do not", "[camera][gfx]")
{
	Camera yUp(ClipSpaceConventions::fromYAxis(Kld::ClipSpaceYAxis::Up));
	Camera yDown(ClipSpaceConventions::fromYAxis(Kld::ClipSpaceYAxis::Down));
	yUp.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	yDown.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);

	// The same world point is above the centre of the picture; on a y-down backend that is a
	// negative clip y, which is exactly the mirror the convention object exists for.
	const glm::vec4 point(0.0f, 1.0f, -5.0f, 1.0f);
	const glm::vec4 upClip = yUp.viewProjection() * point;
	const glm::vec4 downClip = yDown.viewProjection() * point;
	CHECK(upClip.y / upClip.w == Catch::Approx(-(downClip.y / downClip.w)).margin(1e-5f));
	CHECK(upClip.x / upClip.w == Catch::Approx(downClip.x / downClip.w).margin(1e-5f));

	// A ray is geometry, not a picture: both conventions must produce the same world ray.
	const glm::fvec2 viewport(800.0f, 600.0f);
	const glm::fvec2 pixel(100.0f, 50.0f);
	const Ray upRay = yUp.rayThroughPixel(pixel, viewport);
	const Ray downRay = yDown.rayThroughPixel(pixel, viewport);
	CHECK(upRay.origin == downRay.origin);
	CHECK(glm::length(upRay.direction - downRay.direction) < 1e-5f);
}

TEST_CASE("Screen rays fan out from the eye", "[camera][gfx]")
{
	Camera camera;
	camera.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const glm::fvec2 viewport(800.0f, 600.0f);

	const Ray centre = camera.rayThroughPixel(glm::fvec2(400.0f, 300.0f), viewport);
	CHECK(glm::length(centre.direction - camera.forward()) < 1e-5f);
	CHECK(glm::length(centre.origin - camera.position()) < 1e-5f);

	// Top-left is up and to the left in canonical space, which is +y and -x in view space.
	const Ray corner = camera.rayThroughPixel(glm::fvec2(0.0f, 0.0f), viewport);
	CHECK(corner.direction.x < -0.1f);
	CHECK(corner.direction.y > 0.1f);
	CHECK(corner.direction.z < 0.0f);
	CHECK(glm::length(corner.direction) == Catch::Approx(1.0f).margin(1e-5f));
}

TEST_CASE("An orthographic camera has parallel rays", "[camera][gfx]")
{
	Camera camera;
	camera.setOrthographic(-8.0f, 8.0f, -4.5f, 4.5f, 0.1f, 100.0f);
	REQUIRE(camera.isOrthographic());
	const glm::fvec2 viewport(800.0f, 600.0f);

	const Ray left = camera.rayThroughPixel(glm::fvec2(0.0f, 300.0f), viewport);
	const Ray right = camera.rayThroughPixel(glm::fvec2(800.0f, 300.0f), viewport);
	CHECK(glm::length(left.direction - right.direction) < 1e-5f);
	// The origins differ by the view width, because the near plane is where the ray starts.
	CHECK(right.origin.x - left.origin.x == Catch::Approx(16.0f).margin(1e-4f));
	CHECK(left.origin.z == Catch::Approx(camera.position().z - camera.nearPlane()).margin(1e-4f));
}

TEST_CASE("The projection matches the clip depth convention", "[camera][gfx]")
{
	using Elv::Util::ClipDepthRange;
	// The same camera, two depth forms. Everything but clip z must be identical, and clip z must
	// put the near plane where the convention says it is (CULLING.md's table).
	Camera zeroToOne(ClipSpaceConventions(), ClipDepthRange::ZeroToOne);
	Camera minusOneToOne(ClipSpaceConventions(), ClipDepthRange::MinusOneToOne);
	for (Camera* camera : { &zeroToOne, &minusOneToOne }) {
		camera->setPerspective(glm::radians(60.0f), 1.6f, 0.5f, 250.0f);
	}
	CHECK(zeroToOne.depthRange() == ClipDepthRange::ZeroToOne);
	CHECK(minusOneToOne.depthRange() == ClipDepthRange::MinusOneToOne);

	// A point on the view axis at the near plane, and the same at the far plane.
	const auto clipDepth = [](const Camera& camera, float distance) {
		const glm::vec4 point(0.0f, 0.0f, -distance, 1.0f);
		const glm::vec4 clip = camera.projectionMatrix() * point;
		return clip.z / clip.w;
	};
	CHECK(clipDepth(zeroToOne, 0.5f) == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(clipDepth(minusOneToOne, 0.5f) == Catch::Approx(-1.0f).margin(1e-5f));
	CHECK(clipDepth(zeroToOne, 250.0f) == Catch::Approx(1.0f).margin(1e-5f));
	CHECK(clipDepth(minusOneToOne, 250.0f) == Catch::Approx(1.0f).margin(1e-5f));

	// The picture is untouched: x and y of any point agree, and so does the visible frustum.
	const glm::vec4 corner(1.0f, 0.75f, -3.0f, 1.0f);
	const glm::vec4 a = zeroToOne.viewProjection() * corner;
	const glm::vec4 b = minusOneToOne.viewProjection() * corner;
	CHECK(a.x / a.w == Catch::Approx(b.x / b.w).margin(1e-5f));
	CHECK(a.y / a.w == Catch::Approx(b.y / b.w).margin(1e-5f));

	const auto frustumZero = zeroToOne.frustum();
	const auto frustumMinus = minusOneToOne.frustum();
	REQUIRE(frustumZero.isValid());
	REQUIRE(frustumMinus.isValid());
	for (const glm::vec3 centre : { glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, 0.0f, -100.0f),
									glm::vec3(0.0f, 0.0f, -300.0f), glm::vec3(9.0f, 0.0f, -5.0f),
									glm::vec3(0.0f, 0.0f, -0.2f) }) {
		CHECK(frustumZero.intersects(boxAt(centre)) == frustumMinus.intersects(boxAt(centre)));
	}

	// And a ray is geometry: unprojection uses the canonical matrix, so nothing moves.
	const glm::fvec2 viewport(640.0f, 400.0f);
	const Ray rayZero = zeroToOne.rayThroughPixel(glm::fvec2(100.0f, 50.0f), viewport);
	const Ray rayMinus = minusOneToOne.rayThroughPixel(glm::fvec2(100.0f, 50.0f), viewport);
	CHECK(rayZero.origin == rayMinus.origin);
	CHECK(glm::length(rayZero.direction - rayMinus.direction) < 1e-6f);
}

TEST_CASE("The depth remap agrees with the OpenGL builder", "[camera][gfx]")
{
	using Elv::Util::ClipDepthRange;
	// The camera remaps one stored `[0, 1]` projection instead of rebuilding it, so the result has
	// to match `glm::perspectiveRH_NO` exactly - that is the check that the row is right.
	Camera camera(ClipSpaceConventions(), ClipDepthRange::MinusOneToOne);
	camera.setPerspective(glm::radians(70.0f), 1.25f, 0.25f, 90.0f);
	const glm::mat4 expected = glm::perspectiveRH_NO(glm::radians(70.0f), 1.25f, 0.25f, 90.0f);
	const glm::mat4 actual = camera.projectionMatrix();
	for (int column = 0; column < 4; ++column)
		for (int row = 0; row < 4; ++row)
			CHECK(actual[column][row] == Catch::Approx(expected[column][row]).margin(1e-6f));

	// The orthographic pair behaves the same way.
	Camera ortho(ClipSpaceConventions(), ClipDepthRange::MinusOneToOne);
	ortho.setOrthographic(-8.0f, 8.0f, -4.5f, 4.5f, 0.5f, 50.0f);
	const glm::mat4 expectedOrtho = glm::orthoRH_NO(-8.0f, 8.0f, -4.5f, 4.5f, 0.5f, 50.0f);
	const glm::mat4 actualOrtho = ortho.projectionMatrix();
	for (int column = 0; column < 4; ++column)
		for (int row = 0; row < 4; ++row)
			CHECK(actualOrtho[column][row]
				  == Catch::Approx(expectedOrtho[column][row]).margin(1e-6f));

	// Switching the range on a live camera is reversible and changes only z.
	Camera roundTrip;
	roundTrip.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const glm::mat4 before = roundTrip.projectionMatrix();
	roundTrip.setDepthRange(ClipDepthRange::MinusOneToOne);
	CHECK(roundTrip.depthRange() == ClipDepthRange::MinusOneToOne);
	roundTrip.setDepthRange(ClipDepthRange::ZeroToOne);
	const glm::mat4 after = roundTrip.projectionMatrix();
	for (int column = 0; column < 4; ++column)
		for (int row = 0; row < 4; ++row)
			CHECK(after[column][row] == Catch::Approx(before[column][row]).margin(1e-6f));
}

TEST_CASE("Projection jitter moves the drawing matrix but not rays or culling", "[camera][taa]")
{
	Camera camera;
	camera.lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f));
	camera.setPerspective(1.0f, 2.0f, 0.1f, 100.0f);
	const glm::mat4 base = camera.viewProjection();
	const glm::mat4 baseUnjittered = camera.unjitteredViewProjection();
	const Ray baseRay = camera.rayThroughPixel(glm::fvec2(20.0f, 10.0f),
		glm::fvec2(64.0f, 32.0f));
	const glm::vec4 point(0.0f, 0.0f, -5.0f, 1.0f);
	const glm::vec4 baseClip = base * point;

	camera.setProjectionJitterPixels(glm::fvec2(4.0f, 0.0f), glm::fvec2(800.0f, 600.0f));
	CHECK(camera.projectionJitter().x == Catch::Approx(0.01f));
	CHECK(camera.projectionJitter().y == Catch::Approx(0.0f));
	const glm::vec4 jitteredClip = camera.viewProjection() * point;
	CHECK(jitteredClip.x / jitteredClip.w
		== Catch::Approx(baseClip.x / baseClip.w + 0.01f).margin(1e-5f));
	CHECK(jitteredClip.y / jitteredClip.w
		== Catch::Approx(baseClip.y / baseClip.w).margin(1e-5f));

	// Frustum, picking ray and unjittered view-projection are geometry and stay put.
	CHECK(camera.unjitteredViewProjection() == baseUnjittered);
	const Ray jitteredRay = camera.rayThroughPixel(glm::fvec2(20.0f, 10.0f),
		glm::fvec2(64.0f, 32.0f));
	CHECK(jitteredRay.origin == baseRay.origin);
	CHECK(glm::length(jitteredRay.direction - baseRay.direction) < 1e-6f);

	// A non-positive viewport clears jitter rather than dividing by zero.
	camera.setProjectionJitterPixels(glm::fvec2(2.0f, 2.0f), glm::fvec2(0.0f, 16.0f));
	CHECK(camera.projectionJitter() == glm::fvec2(0.0f));
}

TEST_CASE("A degenerate projection is clamped instead of becoming NaN", "[camera][gfx]")
{
	Camera camera;
	camera.setPerspective(0.0f, 0.0f, 0.0f, -1.0f);
	const glm::mat4 projection = camera.projectionMatrix();
	CHECK(allFinite(projection));
	CHECK(camera.nearPlane() > 0.0f);
	CHECK(camera.farPlane() > camera.nearPlane());
	CHECK(allFinite(camera.viewProjection()));

	// A zero-sized viewport still answers with the view direction rather than dividing by zero.
	const Ray ray = camera.rayThroughPixel(glm::fvec2(0.0f, 0.0f), glm::fvec2(0.0f, 0.0f));
	CHECK(std::isfinite(ray.direction.x));
	CHECK(std::isfinite(ray.direction.y));
	CHECK(std::isfinite(ray.direction.z));
}
