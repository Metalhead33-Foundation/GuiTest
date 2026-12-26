#ifndef LTEGUITRANSFORM_HPP
#define LTEGUITRANSFORM_HPP
/**
 * @file LteGuiTransform.hpp
 * @brief 2D affine transforms and non-rectangular hit-test masks for GUI widgets.
 *
 * Transforms operate in pixel space around a normalized pivot (`(0.5, 0.5)` is the
 * widget centre) and compose as:
 *
 *   T(pivot + translation) * R(rotationRadians) * Skew(skewRadians) * S(scale) * T(-pivot)
 *
 * `Widget::contains()` inverts the accumulated world matrix before testing the local
 * rectangle and optional @ref Lotte::Gui::HitTestMask, so rotated dials, skewed bars, and circular
 * portrait buttons stay clickable where they actually draw.
 */

#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Pivot-based 2D affine transform applied to a widget and its subtree. */
struct GuiTransform2D {
	/** @brief Translation offset in pixels. */
	glm::fvec2 translation { 0.0f, 0.0f };
	/** @brief Non-uniform scale factors around @ref pivot. */
	glm::fvec2 scale { 1.0f, 1.0f };
	/** @brief Clockwise rotation in screen space (y-down), in radians. */
	float rotationRadians = 0.0f;
	/** @brief Horizontal/vertical skew angles `(skewX, skewY)` in radians. */
	glm::fvec2 skewRadians { 0.0f, 0.0f };
	/** @brief Normalized pivot inside the widget bounds (`{0.5, 0.5}` = centre). */
	glm::fvec2 pivot { 0.5f, 0.5f };

	/** @brief True when the transform leaves every point unchanged. */
	[[nodiscard]] bool isIdentity() const noexcept
	{
		constexpr float eps = 1e-5f;
		return std::abs(translation.x) <= eps && std::abs(translation.y) <= eps
			&& std::abs(scale.x - 1.0f) <= eps && std::abs(scale.y - 1.0f) <= eps
			&& std::abs(rotationRadians) <= eps
			&& std::abs(skewRadians.x) <= eps && std::abs(skewRadians.y) <= eps;
	}

	/** @brief Builds the column-major 3x3 affine matrix around @p pivotPoint. */
	[[nodiscard]] glm::fmat3 matrix(const glm::fvec2& pivotPoint) const noexcept
	{
		const glm::fmat3 toOrigin(
			glm::fvec3(1.0f, 0.0f, 0.0f),
			glm::fvec3(0.0f, 1.0f, 0.0f),
			glm::fvec3(-pivotPoint.x, -pivotPoint.y, 1.0f));
		const glm::fmat3 scaleMat(
			glm::fvec3(scale.x, 0.0f, 0.0f),
			glm::fvec3(0.0f, scale.y, 0.0f),
			glm::fvec3(0.0f, 0.0f, 1.0f));
		const glm::fmat3 skewMat(
			glm::fvec3(1.0f, std::tan(skewRadians.y), 0.0f),
			glm::fvec3(std::tan(skewRadians.x), 1.0f, 0.0f),
			glm::fvec3(0.0f, 0.0f, 1.0f));
		const float c = std::cos(rotationRadians);
		const float s = std::sin(rotationRadians);
		const glm::fmat3 rotMat(
			glm::fvec3(c, s, 0.0f),
			glm::fvec3(-s, c, 0.0f),
			glm::fvec3(0.0f, 0.0f, 1.0f));
		const glm::fmat3 fromOrigin(
			glm::fvec3(1.0f, 0.0f, 0.0f),
			glm::fvec3(0.0f, 1.0f, 0.0f),
			glm::fvec3(pivotPoint.x + translation.x, pivotPoint.y + translation.y, 1.0f));
		return fromOrigin * rotMat * skewMat * scaleMat * toOrigin;
	}

	/** @brief Applies @p m to a 2D pixel coordinate. */
	[[nodiscard]] static glm::fvec2 transformPoint(const glm::fmat3& m,
												   const glm::fvec2& p) noexcept
	{
		const glm::fvec3 r = m * glm::fvec3(p.x, p.y, 1.0f);
		return glm::fvec2(r.x, r.y);
	}

	/** @brief Inverts @p m into @p out when non-singular. */
	[[nodiscard]] static bool tryInvert(const glm::fmat3& m, glm::fmat3& out) noexcept
	{
		const float det = glm::determinant(m);
		if (std::abs(det) <= 1e-6f) {
			return false;
		}
		out = glm::inverse(m);
		return true;
	}
};

/** @brief Shape strategy used by @ref HitTestMask. */
enum class HitTestShapeKind : std::uint8_t {
	Rectangle, /**< Default axis-aligned bounds test. */
	Circle,    /**< Inscribed circle centred in the widget rectangle. */
	Ellipse,   /**< Inscribed ellipse filling the widget rectangle. */
	Polygon,   /**< Arbitrary polygon with normalized `[0, 1]` vertices. */
	AlphaMask, /**< Single-channel 8-bit alpha mask image. */
	Custom     /**< Caller-supplied predicate callback. */
};

/** @brief Optional non-rectangular hit-test shape owned by a @ref Widget. */
struct HitTestMask {
	/** @brief Active hit-test mode. */
	HitTestShapeKind kind = HitTestShapeKind::Rectangle;
	/** @brief Normalized `[0, 1]` polygon vertices for @ref HitTestShapeKind::Polygon. */
	std::vector<glm::fvec2> polygon;
	/** @brief Alpha mask width in pixels. */
	std::uint32_t maskWidth = 0;
	/** @brief Alpha mask height in pixels. */
	std::uint32_t maskHeight = 0;
	/** @brief Row-major alpha bytes (`maskWidth * maskHeight`). */
	std::vector<std::uint8_t> alphaBytes;
	/** @brief Minimum alpha byte treated as opaque for @ref HitTestShapeKind::AlphaMask. */
	std::uint8_t alphaThreshold = 128;
	/** @brief Custom hit-test predicate for @ref HitTestShapeKind::Custom. */
	std::function<bool(const glm::fvec2& localPoint, const glm::fvec2& size)> predicate;

	/** @brief Default full-rectangle mask. */
	static HitTestMask rectangle() { return HitTestMask {}; }

	/** @brief Inscribed circle mask. */
	static HitTestMask circle()
	{
		HitTestMask out;
		out.kind = HitTestShapeKind::Circle;
		return out;
	}

	/** @brief Inscribed ellipse mask. */
	static HitTestMask ellipse()
	{
		HitTestMask out;
		out.kind = HitTestShapeKind::Ellipse;
		return out;
	}

	/** @brief Polygon mask with normalized `[0, 1]` vertices. */
	static HitTestMask fromPolygon(std::vector<glm::fvec2> vertices)
	{
		HitTestMask out;
		out.kind = HitTestShapeKind::Polygon;
		out.polygon = std::move(vertices);
		return out;
	}

	/** @brief Single-channel alpha mask (`width * height` bytes). */
	static HitTestMask fromAlphaMask(std::uint32_t width, std::uint32_t height,
									 std::vector<std::uint8_t> bytes,
									 std::uint8_t threshold = 128)
	{
		HitTestMask out;
		out.kind = HitTestShapeKind::AlphaMask;
		out.maskWidth = width;
		out.maskHeight = height;
		out.alphaBytes = std::move(bytes);
		out.alphaThreshold = threshold;
		return out;
	}

	/** @brief Custom callback predicate mask. */
	static HitTestMask fromPredicate(
		std::function<bool(const glm::fvec2& localPoint, const glm::fvec2& size)> fn)
	{
		HitTestMask out;
		out.kind = HitTestShapeKind::Custom;
		out.predicate = std::move(fn);
		return out;
	}

	/**
	 * @brief Tests whether @p localPoint (relative to widget top-left) hits the mask.
	 * @param localPoint Local coordinates inside `[0, size]`.
	 * @param size Positive widget extent `(width, height)`.
	 */
	[[nodiscard]] bool hitTest(const glm::fvec2& localPoint,
							   const glm::fvec2& size) const noexcept
	{
		if (size.x <= 0.0f || size.y <= 0.0f) {
			return false;
		}
		switch (kind) {
		case HitTestShapeKind::Rectangle:
			return localPoint.x >= 0.0f && localPoint.x <= size.x
				&& localPoint.y >= 0.0f && localPoint.y <= size.y;
		case HitTestShapeKind::Circle: {
			const glm::fvec2 centre = size * 0.5f;
			const float radius = std::min(size.x, size.y) * 0.5f;
			const glm::fvec2 d = localPoint - centre;
			return (d.x * d.x + d.y * d.y) <= (radius * radius);
		}
		case HitTestShapeKind::Ellipse: {
			const glm::fvec2 half = size * 0.5f;
			const glm::fvec2 norm = (localPoint - half) / half;
			return (norm.x * norm.x + norm.y * norm.y) <= 1.0f;
		}
		case HitTestShapeKind::Polygon: {
			if (polygon.size() < 3) {
				return false;
			}
			const glm::fvec2 u = localPoint / size;
			bool inside = false;
			std::size_t j = polygon.size() - 1;
			for (std::size_t i = 0; i < polygon.size(); j = i++) {
				const glm::fvec2& pi = polygon[i];
				const glm::fvec2& pj = polygon[j];
				const bool crossesY = (pi.y > u.y) != (pj.y > u.y);
				if (crossesY) {
					const float xIntersect = (pj.x - pi.x) * (u.y - pi.y) / (pj.y - pi.y) + pi.x;
					if (u.x < xIntersect) {
						inside = !inside;
					}
				}
			}
			return inside;
		}
		case HitTestShapeKind::AlphaMask: {
			if (maskWidth == 0 || maskHeight == 0
				|| alphaBytes.size() < std::size_t(maskWidth) * std::size_t(maskHeight)) {
				return false;
			}
			const float u = std::clamp(localPoint.x / size.x, 0.0f, 1.0f);
			const float v = std::clamp(localPoint.y / size.y, 0.0f, 1.0f);
			const std::uint32_t px = std::min(
				static_cast<std::uint32_t>(u * static_cast<float>(maskWidth)), maskWidth - 1u);
			const std::uint32_t py = std::min(
				static_cast<std::uint32_t>(v * static_cast<float>(maskHeight)), maskHeight - 1u);
			return alphaBytes[std::size_t(py) * maskWidth + px] >= alphaThreshold;
		}
		case HitTestShapeKind::Custom:
			return predicate ? predicate(localPoint, size) : false;
		}
		return false;
	}
};

} // namespace Gui
} // namespace Lotte

#endif // LTEGUITRANSFORM_HPP
