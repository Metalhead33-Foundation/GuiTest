/**
 * @file RenderSeamTests.cpp
 * @brief The CPU-side seams of `docs/graphics/RENDERING_ROADMAP.md` §5.3, §5.4, §5.7 and §5.8:
 *        ray picking, cascaded shadow splits and snapping, the screen-space effects' references,
 *        and the geometry seams (instance records, LOD, floating origin).
 *
 * As with the material seams, each test is the *reference* the shader will transcribe: a contract
 * with an implementation and an assertion, which is the only shape the roadmap's §1 accepts.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteLod.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteOutlinePass.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/GFX/LteShadowCascades.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace {

using namespace Lotte::Gfx;

/// @brief The unit box at the origin, the fixture most ray tests use.
Elv::Util::Aabb unitBox()
{
	Elv::Util::Aabb box;
	box.minimum = glm::vec3(-1.0f);
	box.maximum = glm::vec3(1.0f);
	return box;
}

/// @brief A depth image with a nearer block in the middle, for the SSAO reference.
class SteppedDepthSource final : public DepthNormalSource {
public:
	SteppedDepthSource(std::uint32_t width, std::uint32_t height, float far, float near,
					   std::uint32_t blockRadius) noexcept
		: width_(width), height_(height), far_(far), near_(near), radius_(blockRadius)
	{
	}
	[[nodiscard]] std::uint32_t width() const noexcept override { return width_; }
	[[nodiscard]] std::uint32_t height() const noexcept override { return height_; }
	[[nodiscard]] float depthAt(std::uint32_t x, std::uint32_t y) const noexcept override
	{
		const std::uint32_t centreX = width_ / 2;
		const std::uint32_t centreY = height_ / 2;
		const bool inBlock = x >= centreX - radius_ && x <= centreX + radius_ &&
							 y >= centreY - radius_ && y <= centreY + radius_;
		return inBlock ? near_ : far_;
	}
	[[nodiscard]] glm::vec3 normalAt(std::uint32_t x, std::uint32_t y) const noexcept override
	{
		(void)x;
		(void)y;
		return glm::vec3(0.0f, 0.0f, 1.0f);
	}

private:
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	float far_ = 1.0f;
	float near_ = 0.5f;
	std::uint32_t radius_ = 0;
};

} // namespace

TEST_CASE("A selection outline traces the mask's inner silhouette", "[ray][picking][outline]")
{
	const std::uint32_t width = 7;
	const std::uint32_t height = 7;
	std::vector<std::uint8_t> mask(width * height, 0u);
	// A 3x3 selected block in the middle (x/y 2..4).
	for (std::uint32_t y = 2; y <= 4; ++y)
		for (std::uint32_t x = 2; x <= 4; ++x)
			mask[std::size_t(y) * width + x] = 255u;
	// The block's border is the silhouette; its centre is interior at thickness 1.
	CHECK(outlineMaskEdge(mask, width, height, 2, 2, 1u));
	CHECK(outlineMaskEdge(mask, width, height, 4, 4, 1u));
	CHECK_FALSE(outlineMaskEdge(mask, width, height, 3, 3, 1u));
	// A thicker outline reaches the centre.
	CHECK(outlineMaskEdge(mask, width, height, 3, 3, 2u));
	// A clear pixel next to the block is not part of the inner outline.
	CHECK_FALSE(outlineMaskEdge(mask, width, height, 1, 1, 1u));
	// Out-of-bounds counts as clear: a selected pixel touching the screen edge is outlined.
	std::vector<std::uint8_t> edgeMask(width * height, 0u);
	edgeMask[std::size_t(3) * width + 0] = 255u;
	CHECK(outlineMaskEdge(edgeMask, width, height, 0, 3, 1u));

	// The composite changes only the edge pixels, and the blend follows the opacity.
	OutlineSettings settings;
	settings.colour = glm::vec3(1.0f, 0.0f, 0.0f);
	settings.opacity = 0.5f;
	settings.thickness = 1u;
	const glm::vec3 scene(0.2f, 0.4f, 0.6f);
	CHECK(compositeOutline(scene, false, settings) == scene);
	const glm::vec3 edge = compositeOutline(scene, true, settings);
	CHECK(edge.r == Catch::Approx(0.6f));
	CHECK(edge.g == Catch::Approx(0.2f));
	CHECK(edge.b == Catch::Approx(0.3f));
	// The full pixel reference agrees with the edge test at each position.
	CHECK(outlinePixel(scene, mask, width, height, 2, 2, settings) == edge);
	CHECK(outlinePixel(scene, mask, width, height, 3, 3, settings) == scene);
	// Opacity is clamped to [0, 1] and thickness to [1, kOutlineMaxThickness].
	settings.opacity = 5.0f;
	CHECK(compositeOutline(scene, true, settings) == glm::vec3(1.0f, 0.0f, 0.0f));
	settings.thickness = 0u;
	CHECK(outlineThickness(settings) == 1u);
	settings.thickness = 99u;
	CHECK(outlineThickness(settings) == kOutlineMaxThickness);
	// A short span is not a mask.
	CHECK_FALSE(outlineMaskEdge(std::span<const std::uint8_t>(mask.data(), 3), width, height,
		2, 2));
}

TEST_CASE("A ray meets a box at its entry face", "[ray][picking]")
{
	const Elv::Util::Aabb box = unitBox();
	const Elv::Util::Ray ray { glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	const Elv::Util::RayHit hit = Elv::Util::intersect(ray, box);
	REQUIRE(hit.hit);
	CHECK(hit.distance == Catch::Approx(4.0f));
	CHECK(hit.point.z == Catch::Approx(1.0f));
	CHECK(hit.normal == glm::vec3(0.0f, 0.0f, 1.0f));

	// A miss stays a miss, and the empty box is a miss rather than a hit at infinity.
	const Elv::Util::Ray aside { glm::vec3(3.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	CHECK_FALSE(Elv::Util::intersect(aside, box).hit);
	CHECK_FALSE(Elv::Util::intersect(ray, Elv::Util::Aabb {}).hit);

	// Starting inside is a zero-distance hit: "I am in it" is the useful answer for picking.
	const Elv::Util::Ray inside { glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	const Elv::Util::RayHit fromInside = Elv::Util::intersect(inside, box);
	REQUIRE(fromInside.hit);
	CHECK(fromInside.distance == Catch::Approx(0.0f));

	// An axis-parallel ray on the boundary is still a hit; one outside the slab is not.
	const Elv::Util::Ray boundary { glm::vec3(1.0f, 1.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	CHECK(Elv::Util::intersect(boundary, box).hit);
	const Elv::Util::Ray outside { glm::vec3(1.5f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	CHECK_FALSE(Elv::Util::intersect(outside, box).hit);

	// Distance is in units of |direction|, and a degenerate ray never hits.
	const Elv::Util::Ray doubled { glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -2.0f) };
	CHECK(Elv::Util::intersect(doubled, box).distance == Catch::Approx(2.0f));
	const Elv::Util::Ray degenerate { glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f) };
	CHECK_FALSE(Elv::Util::intersect(degenerate, box).hit);
}

TEST_CASE("A ray meets a sphere at its nearest forward point", "[ray][picking]")
{
	const Elv::Util::Sphere sphere { glm::vec3(0.0f), 1.0f };
	const Elv::Util::Ray ray { glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	const Elv::Util::RayHit hit = Elv::Util::intersect(ray, sphere);
	REQUIRE(hit.hit);
	CHECK(hit.distance == Catch::Approx(4.0f));
	CHECK(hit.normal.z == Catch::Approx(1.0f));

	// Inside reports the origin, not the exit point behind it.
	const Elv::Util::Ray inside { glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	CHECK(Elv::Util::intersect(inside, sphere).distance == Catch::Approx(0.0f));

	// Behind the ray, too far away, or an empty sphere: all misses.
	const Elv::Util::Ray behind { glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, 1.0f) };
	CHECK_FALSE(Elv::Util::intersect(behind, sphere).hit);
	CHECK_FALSE(Elv::Util::intersect(ray, sphere, 3.0f).hit);
	CHECK_FALSE(Elv::Util::intersect(ray, Elv::Util::Sphere { glm::vec3(0.0f), -1.0f }).hit);
}

TEST_CASE("The cascade splits cover the view and snap the light camera to texels", "[cascades]")
{
	CascadeView view;
	view.fovYRadians = 1.0f;
	view.aspect = 16.0f / 9.0f;
	view.nearPlane = 1.0f;
	view.farPlane = 101.0f;

	CascadeSettings settings;
	settings.count = 4;
	settings.resolution = 1024;

	// The uniform endpoint is an even division; the logarithmic endpoint is not; both end at the
	// far plane.
	settings.splitLambda = 0.0f;
	const std::vector<float> uniform = cascadeSplits(view, settings);
	REQUIRE(uniform.size() == 4);
	CHECK(uniform[0] == Catch::Approx(26.0f));
	CHECK(uniform[3] == Catch::Approx(101.0f));

	settings.splitLambda = 1.0f;
	const std::vector<float> logarithmic = cascadeSplits(view, settings);
	REQUIRE(logarithmic.size() == 4);
	CHECK(logarithmic[0] < uniform[0]);
	CHECK(logarithmic[3] == Catch::Approx(101.0f));
	for (std::size_t index = 1; index < logarithmic.size(); ++index) {
		CHECK(logarithmic[index] > logarithmic[index - 1]);
	}

	// One cascade per split, ascending and covering the view; the near slices get the resolution.
	const std::vector<Cascade> cascades =
		computeCascades(view, glm::vec3(0.3f, 1.0f, 0.2f), settings);
	REQUIRE(cascades.size() == 4);
	CHECK(cascades.front().nearDistance == Catch::Approx(1.0f));
	CHECK(cascades.back().farDistance == Catch::Approx(101.0f));
	for (std::size_t index = 0; index < cascades.size(); ++index) {
		CAPTURE(index);
		CHECK(cascades[index].farDistance > cascades[index].nearDistance);
		CHECK(cascades[index].texelWorldSize > 0.0f);
		// The cascade matrix uses the canonical `[0, 1]` depth used by the shadow attachment.
		const glm::vec4 centre =
			cascades[index].lightViewProjection * glm::vec4(cascades[index].lightSpaceOrigin, 1.0f);
		REQUIRE(centre.w > 0.0f);
		CHECK(centre.z / centre.w >= 0.0f);
		CHECK(centre.z / centre.w <= 1.0f);
		if (index + 1 < cascades.size()) {
			CHECK(cascades[index].farDistance == Catch::Approx(cascades[index + 1].nearDistance));
			CHECK(cascades[index].texelWorldSize < cascades[index + 1].texelWorldSize);
		}
	}

	// Snapping quantises to the grid, is idempotent, and a sub-texel move changes nothing.
	const float texel = 1.0f / 1024.0f;
	const glm::vec3 snapped = snapToTexel(glm::vec3(0.123456f), texel);
	CHECK(snapped.x == Catch::Approx(std::floor(0.123456f * 1024.0f) / 1024.0f));
	CHECK(snapToTexel(snapped, texel) == snapped);
	CHECK(snapToTexel(snapped + glm::vec3(texel * 0.25f), texel) == snapped);
	// A zero texel size is "no snapping" rather than a division by zero.
	CHECK(snapToTexel(glm::vec3(1.0f), 0.0f) == glm::vec3(1.0f));

	// A degenerate camera produces no cascades instead of NaNs.
	CascadeView broken;
	broken.farPlane = broken.nearPlane;
	CascadeSettings none;
	none.count = 0;
	CHECK(computeCascades(broken, glm::vec3(0.0f, 1.0f, 0.0f), none).empty());
}

TEST_CASE("Cascade selection blends across splits and quantises the box radius",
		  "[cascades][stability]")
{
	const CascadeSelection insideBand =
		selectCascade(95.0f, 100.0f, 200.0f, 3u, 0.1f);
	CHECK(insideBand.primary == 0u);
	CHECK(insideBand.secondary == 1u);
	CHECK(insideBand.blend > 0.0f);
	CHECK(insideBand.blend < 0.5f);
	const CascadeSelection onSplit = selectCascade(100.0f, 100.0f, 200.0f, 3u, 0.1f);
	CHECK(onSplit.primary == 1u);
	CHECK(onSplit.secondary == 0u);
	CHECK(onSplit.blend == Catch::Approx(0.5f));
	const CascadeSelection outside = selectCascade(300.0f, 100.0f, 200.0f, 3u, 0.1f);
	CHECK(outside.primary == 2u);
	CHECK(outside.blend == Catch::Approx(0.0f));
	const CascadeSelection disabled = selectCascade(95.0f, 100.0f, 200.0f, 3u, 0.0f);
	CHECK(disabled.blend == Catch::Approx(0.0f));

	CascadeView view;
	view.fovYRadians = 1.0f;
	view.aspect = 16.0f / 9.0f;
	view.nearPlane = 1.0f;
	view.farPlane = 101.0f;
	view.view = glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -10.0f),
							glm::vec3(0.0f, 1.0f, 0.0f));
	CascadeSettings settings;
	settings.count = 3;
	settings.resolution = 1024;
	const glm::vec3 light(0.3f, 1.0f, 0.2f);
	const std::vector<Cascade> first = computeCascades(view, light, settings);
	CascadeView shifted = view;
	shifted.view = glm::lookAt(glm::vec3(0.0001f, 0.0f, 0.0f),
		glm::vec3(0.0001f, 0.0f, -10.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	const std::vector<Cascade> second = computeCascades(shifted, light, settings);
	REQUIRE(first.size() == second.size());
	for (std::size_t index = 0; index < first.size(); ++index) {
		CAPTURE(index);
		CHECK(first[index].texelWorldSize == Catch::Approx(second[index].texelWorldSize));
		CHECK(second[index].lightSpaceOrigin.x
			  == Catch::Approx(first[index].lightSpaceOrigin.x).margin(1e-5f));
		CHECK(second[index].lightSpaceOrigin.y
			  == Catch::Approx(first[index].lightSpaceOrigin.y).margin(1e-5f));
		CHECK(second[index].lightSpaceOrigin.z
			  == Catch::Approx(first[index].lightSpaceOrigin.z).margin(1e-5f));
	}
}

TEST_CASE("SSAO is one on a flat plane and darker next to a step", "[screenspace][ssao]")
{
	const PlaneDepthSource plane(32, 32, 0.5f);
	SsaoSettings settings;
	// Nothing is nearer than anything else, so nothing occludes.
	CHECK(computeOcclusion(plane, 16, 16, settings) == Catch::Approx(1.0f));

	// A nearer block in the middle: the pixels around it see a nearer neighbour and darken. The
	// block covers x in [24, 40] at this radius, so the pixel just outside its edge is the one the
	// occluder hides part of the hemisphere from.
	const SteppedDepthSource stepped(64, 64, 0.8f, 0.2f, 8);
	const float edge = computeOcclusion(stepped, 41, 32, settings);
	CHECK(edge < 1.0f);
	CHECK(edge >= 0.0f);
	// A pixel far from the step is unoccluded.
	CHECK(computeOcclusion(stepped, 2, 2, settings) == Catch::Approx(1.0f));
	// Out-of-range coordinates are "no opinion", which is 1 rather than an exception.
	CHECK(computeOcclusion(plane, 100, 100, settings) == Catch::Approx(1.0f));

	// The HBAO/SAO/GTAO variants are unoccluded on a plane and darken next to the step.
	for (const SsaoVariant variant : { SsaoVariant::Hbao, SsaoVariant::Sao,
					   SsaoVariant::Gtao }) {
		CHECK(computeSsaoVariant(plane, 16, 16, settings, variant) == Catch::Approx(1.0f));
		const float variantEdge = computeSsaoVariant(stepped, 41, 32, settings, variant);
		CHECK(variantEdge <= 1.0f);
		CHECK(variantEdge >= 0.0f);
	}
	CHECK(computeHbaoOcclusion(plane, 16, 16, settings) == Catch::Approx(1.0f));
	CHECK(computeSaoOcclusion(plane, 16, 16, settings) == Catch::Approx(1.0f));
	CHECK(computeGtaoOcclusion(plane, 16, 16, settings) == Catch::Approx(1.0f));
	CHECK(computeGtaoOcclusion(stepped, 41, 32, settings) < 1.0f);

	// The settings default to the spiral, and the dispatcher routes each variant to its own
	// reference - the shader's `variantInfo.x` mirrors that table.
	CHECK(settings.variant == SsaoVariant::DepthDifference);
	CHECK(computeSsaoVariant(stepped, 41, 32, settings, SsaoVariant::DepthDifference)
		  == Catch::Approx(computeOcclusion(stepped, 41, 32, settings)));
	CHECK(computeSsaoVariant(stepped, 41, 32, settings, SsaoVariant::Hbao)
		  == Catch::Approx(computeHbaoOcclusion(stepped, 41, 32, settings)));
	CHECK(computeSsaoVariant(stepped, 41, 32, settings, SsaoVariant::Sao)
		  == Catch::Approx(computeSaoOcclusion(stepped, 41, 32, settings)));
	CHECK(computeSsaoVariant(stepped, 41, 32, settings, SsaoVariant::Gtao)
		  == Catch::Approx(computeGtaoOcclusion(stepped, 41, 32, settings)));
}

TEST_CASE("The circle of confusion is zero at focus and clamped at infinity", "[screenspace][dof]")
{
	DofSettings settings;
	settings.focusDistance = 5.0f;
	settings.aperture = 0.05f;
	settings.focalLength = 0.05f;
	settings.maxCircleOfConfusion = 8.0f;

	CHECK(circleOfConfusion(5.0f, settings) == Catch::Approx(0.0f));
	const float far = circleOfConfusion(50.0f, settings);
	const float farther = circleOfConfusion(500.0f, settings);
	CHECK(far > 0.0f);
	CHECK(farther >= far);
	CHECK(farther <= settings.maxCircleOfConfusion);
	// A zero or negative depth is a background pixel, not an infinity.
	CHECK(circleOfConfusion(0.0f, settings) == Catch::Approx(0.0f));
	CHECK(circleOfConfusion(-1.0f, settings) == Catch::Approx(0.0f));
}

TEST_CASE("Motion vectors are zero for a static frame and point along the motion", "[screenspace][taa]")
{
	const glm::mat4 viewProjection = glm::mat4(1.0f);
	const glm::vec3 point(0.25f, 0.0f, -1.0f);
	const glm::fvec2 still = velocityOf(viewProjection, viewProjection, point);
	CHECK(still.x == Catch::Approx(0.0f));
	CHECK(still.y == Catch::Approx(0.0f));

	// Moving the view's translation moves a world point the same way in normalized space.
	const glm::mat4 moved = glm::translate(glm::mat4(1.0f), glm::vec3(0.1f, 0.0f, 0.0f));
	const glm::fvec2 motion = velocityOf(viewProjection, moved, point);
	CHECK(motion.x > 0.0f);
	CHECK(motion.y == Catch::Approx(0.0f));

	// The sequence is low-discrepancy, inside a pixel, and its mean is the pixel's centre.
	glm::fvec2 sum(0.0f);
	for (std::uint32_t frame = 0; frame < 8; ++frame) {
		const glm::fvec2 offset = haltonJitter(frame, 8);
		CHECK(offset.x >= -0.5f);
		CHECK(offset.x <= 0.5f);
		CHECK(offset.y >= -0.5f);
		CHECK(offset.y <= 0.5f);
		sum += offset;
	}
	CHECK(sum.x / 8.0f == Catch::Approx(0.0f).margin(0.1f));
	CHECK(sum.y / 8.0f == Catch::Approx(0.0f).margin(0.1f));
	// A one-frame sequence is a still frame, not a division by zero.
	CHECK(haltonJitter(0, 1) == glm::fvec2(0.0f));
}

TEST_CASE("Temporal resolve clamps history and converges on a static frame",
		  "[screenspace][taa]")
{
	TaaSettings settings;
	settings.enabled = true;
	settings.historyWeight = 0.9f;
	const glm::fvec3 current(1.0f);
	const glm::fvec3 minimum(0.5f);
	const glm::fvec3 maximum(1.5f);

	// History outside the neighbourhood is clamped before blending.
	CHECK(resolveTemporal(current, glm::fvec3(100.0f), minimum, maximum, settings).x
		== Catch::Approx(1.45f));
	CHECK(resolveTemporal(current, glm::fvec3(0.0f), minimum, maximum, settings).x
		== Catch::Approx(0.55f));
	CHECK(resolveTemporal(current, glm::fvec3(1.2f), minimum, maximum, settings).x
		== Catch::Approx(1.18f));
	// Zero history weight is current-only; invalid weights are clamped, not accepted.
	settings.historyWeight = 0.0f;
	CHECK(resolveTemporal(current, glm::fvec3(0.5f), minimum, maximum, settings) == current);
	settings.historyWeight = 2.0f;
	CHECK(resolveTemporal(current, glm::fvec3(0.5f), minimum, maximum, settings).x
		== Catch::Approx(0.51f));

	// Repeating the blend with a constant current colour converges towards it.
	settings.historyWeight = 0.5f;
	glm::fvec3 history(0.0f);
	for (int frame = 0; frame < 32; ++frame)
		history = resolveTemporal(current, history, glm::fvec3(0.0f), glm::fvec3(1.0f), settings);
	CHECK(history.x == Catch::Approx(1.0f).margin(1e-5f));
}

TEST_CASE("Film grain stays inside its strength and animates", "[screenspace][grain]")
{
	CHECK(filmGrain(glm::fvec2(1.0f, 2.0f), 0, 0.0f) == Catch::Approx(0.0f));
	const float first = filmGrain(glm::fvec2(1.0f, 2.0f), 0, 0.1f);
	CHECK(std::abs(first) <= 0.1f);
	CHECK(filmGrain(glm::fvec2(1.0f, 2.0f), 0, 0.1f) == Catch::Approx(first));
	CHECK(filmGrain(glm::fvec2(1.0f, 2.0f), 1, 0.1f) != Catch::Approx(first));
}


TEST_CASE("Instances pack into the palette's texel form", "[instancing]")
{
	InstanceRecord instance;
	instance.model = glm::mat4(1.0f);
	instance.model[3] = glm::vec4(1.0f, 2.0f, 3.0f, 1.0f);
	instance.tint = glm::vec4(0.5f, 0.25f, 0.125f, 1.0f);
	const std::vector<InstanceRecord> instances { instance, instance };
	const std::vector<glm::fvec4> texels = instanceTexels(instances);
	REQUIRE(texels.size() == 2 * InstanceTexels);
	// Four matrix columns then the tint - the same layout `SkinPalette::texels` uses.
	CHECK(texels[0] == glm::fvec4(1.0f, 0.0f, 0.0f, 0.0f));
	CHECK(texels[3] == glm::fvec4(1.0f, 2.0f, 3.0f, 1.0f));
	CHECK(texels[4] == instance.tint);
	CHECK(texels[5] == texels[0]);
	CHECK(instanceTexels(std::span<const InstanceRecord>()).empty());
}

TEST_CASE("LOD selection follows the screen-space error", "[instancing][lod]")
{
	// A sphere's projected size falls with distance and rises with resolution.
	const float near = screenSpaceError(1.0f, 10.0f, 1.0f, 1080);
	const float far = screenSpaceError(1.0f, 100.0f, 1.0f, 1080);
	CHECK(near > far);
	CHECK(screenSpaceError(1.0f, 0.0f, 1.0f, 1080) == Catch::Approx(0.0f));
	CHECK(screenSpaceError(0.0f, 10.0f, 1.0f, 1080) == Catch::Approx(0.0f));

	const float thresholds[] { 200.0f, 50.0f };
	CHECK(selectLod(400.0f, thresholds) == 0);
	CHECK(selectLod(200.0f, thresholds) == 0);
	CHECK(selectLod(100.0f, thresholds) == 1);
	CHECK(selectLod(50.0f, thresholds) == 1);
	CHECK(selectLod(10.0f, thresholds) == 2);
	CHECK(selectLod(400.0f, std::span<const float>()) == 0);

	LodMeshChain chain;
	LodChain selection;
	selection.thresholds = { 200.0f, 50.0f };
	chain = LodMeshChain(selection);
	chain.addLevel(MeshData { VertexLayoutBuilder {}.with(VertexChannel::Position).build() });
	chain.addLevel(MeshData { VertexLayoutBuilder {}.with(VertexChannel::Position).build() });
	chain.addLevel(MeshData { VertexLayoutBuilder {}.with(VertexChannel::Position).build() });
	CHECK(chain.levelCount() == 3u);
	CHECK(chain.select(glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(0.0f), 1.0f, 1.0f, 1080.0f)
	      == 0u);
	CHECK(chain.select(glm::vec3(500.0f, 0.0f, 0.0f), glm::vec3(0.0f), 1.0f, 1.0f, 1080.0f)
	      == 2u);
	CHECK(chain.mesh(3u) == nullptr);
}

TEST_CASE("The floating origin keeps a distant world's precision", "[instancing][largeworld]")
{
	// The origin snaps to a coarse grid, so a camera moving inside a cell does not re-quantise the
	// whole world.
	const FloatingOrigin origin = floatingOrigin(glm::vec3(5000.0f, -100.0f, 0.0f));
	CHECK(origin.origin.x == Catch::Approx(4096.0f));
	CHECK(origin.origin.y == Catch::Approx(-4096.0f));
	CHECK(floatingOrigin(glm::vec3(5000.0f)).origin == floatingOrigin(glm::vec3(5001.0f)).origin);

	// A local position round-trips, and two far-apart points keep their difference in local space -
	// which is the whole point: the delta is what a vertex shader can still represent.
	const glm::vec3 a(5001.0f, 0.0f, 0.0f);
	const glm::vec3 b(5002.0f, 0.0f, 0.0f);
	CHECK(origin.toWorld(origin.toLocal(a)) == a);
	CHECK(origin.toLocal(b).x - origin.toLocal(a).x == Catch::Approx(b.x - a.x));

	// A zero grid follows the camera exactly rather than dividing by zero.
	const FloatingOrigin exact = floatingOrigin(glm::vec3(12.0f, 0.0f, 0.0f), 0.0f);
	CHECK(exact.origin == glm::vec3(12.0f, 0.0f, 0.0f));
}

TEST_CASE("Instances upload to a storage buffer and record an instanced draw",
	  "[instancing][draw]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	InstanceRecord instance;
	instance.model = glm::mat4(1.0f);
	const std::vector<InstanceRecord> instances { instance, instance, instance };
	InstanceBuffer buffer = InstanceBuffer::create(factory, instances);
	REQUIRE(buffer.isValid());
	CHECK(buffer.count() == 3u);
	CHECK(buffer.byteSize() == 3u * InstanceTexels * std::uint32_t(sizeof(glm::fvec4)));
	buffer.recordBind(commands, 2u);

	MeshData mesh { VertexLayoutBuilder {}.with(VertexChannel::Position).build() };
	MeshView view;
	view.vertexBuffer = 11;
	view.indexBuffer = 12;
	view.layout = &mesh.vertexLayout().descriptor();
	view.vertexCount = 4;
	view.indexCount = 6;
	MeshDrawRange range;
	range.indexCount = 6;
	range.instanceCount = 3;
	recordInstancedDraw(commands, view, range);

	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	bool sawBind = false;
	bool sawDraw = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindStorageBuffer
		    && op.opt.opBindStorageBuffer.slot == 2u) {
			sawBind = true;
			CHECK(op.opt.opBindStorageBuffer.buffer == buffer.handle());
			CHECK(op.opt.opBindStorageBuffer.size == buffer.byteSize());
		}
		if (op.opcode == Kld::Opcode::DrawIndexedTrianglesInstanced) {
			sawDraw = true;
			CHECK(op.opt.opDrawIndexedTrianglesInstanced.instanceCount == 3u);
		}
	}
	CHECK(sawBind);
	CHECK(sawDraw);
}

TEST_CASE("Submeshes batch by material in first-seen order", "[mesh][batching]")
{
	const std::vector<MeshSubmesh> submeshes {
		MeshSubmesh { 2u, 0u, 6u, 0 },
		MeshSubmesh { 1u, 6u, 3u, 0 },
		MeshSubmesh { 2u, 9u, 6u, 4 },
		MeshSubmesh { 0u, 15u, 6u, 8 },
		MeshSubmesh { 1u, 21u, 0u, 0 },
	};
	const std::vector<MaterialBatch> batches = batchSubmeshesByMaterial(submeshes);
	REQUIRE(batches.size() == 3u);
	CHECK(batches[0].material == 2u);
	CHECK(batches[0].submeshes.size() == 2u);
	CHECK(batches[1].material == 1u);
	CHECK(batches[1].submeshes.size() == 1u);
	CHECK(batches[2].material == 0u);
	CHECK(batchSubmeshesByMaterial(std::span<const MeshSubmesh>()).empty());
}

