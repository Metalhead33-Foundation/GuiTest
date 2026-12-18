/**
 * @file MorphTargetTests.cpp
 * @brief Checks the morph-target seam: validation, weights and the CPU delta sum.
 *
 * The importer records target accessors; this suite pins the independent data type that a future
 * vertex stage will read. It deliberately does not pretend to upload a palette yet.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteMorphTarget.hpp>

using Lotte::Gfx::MorphTarget;
using Lotte::Gfx::MorphTargetSet;

TEST_CASE("Morph target deltas are validated against the base vertex count", "[morph][mesh]")
{
	MorphTargetSet set;
	set.setVertexCount(2);
	MorphTarget target;
	target.positions = { glm::fvec3(1.0f, 0.0f, 0.0f), glm::fvec3(0.0f, 1.0f, 0.0f) };
	CHECK(set.addTarget(target));
	CHECK(set.targetCount() == 1u);

	MorphTarget wrong;
	wrong.positions = { glm::fvec3(1.0f) };
	CHECK_FALSE(set.addTarget(wrong));
	CHECK(set.targetCount() == 1u);
	CHECK(set.weight(0) == Catch::Approx(0.0f));
}

TEST_CASE("Morph weights blend the target deltas", "[morph][mesh]")
{
	MorphTargetSet set;
	set.setVertexCount(1);
	MorphTarget target;
	target.positions = { glm::fvec3(2.0f, 0.0f, 0.0f) };
	target.normals = { glm::fvec3(0.0f, 1.0f, 0.0f) };
	REQUIRE(set.addTarget(target));
	set.setWeight(0, 0.25f);
	CHECK(set.weight(0) == Catch::Approx(0.25f));
	CHECK(set.displacement(0).x == Catch::Approx(0.5f));
	CHECK(set.normalDelta(0).y == Catch::Approx(0.25f));
	set.setWeight(0, 4.0f); // clamped
	CHECK(set.weight(0) == Catch::Approx(1.0f));
	CHECK(set.displacement(9) == glm::fvec3(0.0f));
}
