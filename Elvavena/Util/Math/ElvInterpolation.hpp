#ifndef ELVINTERPOLATION_HPP
#define ELVINTERPOLATION_HPP
/**
 * @file ElvInterpolation.hpp
 * @brief Declares the ElvInterpolation API in the Elvavena/Util module.
 *
 * This header is part of the public declaration surface for Elvavena/Util.
 * It exposes types, functions, constants, and helpers used by clients
 * and backend implementations that include this module.
 */
#include <Elvavena/Util/Math/ElvFixedPoint.hpp>
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <cassert>
namespace Elv {
namespace Util {

/**
 * @brief Concept defining valid interpolation weights.
 * @tparam T Type to be checked.
 *
 * Interpolation weights must be either floating-point numbers or fixed-point types.
 */
template <typename T> concept InterpolationWeight = std::floating_point<T> || FixedPoint<T>;

/**
 * @brief Concept defining interpolable types.
 * @tparam T The main type.
 * @tparam Scalar The scalar type for interpolation.
 *
 * A type is interpolable if it supports scalar multiplication, addition, and compound addition.
 */
template <typename T, typename Scalar> concept Interpolable = std::same_as<T,Scalar> || requires(T a, T b, Scalar s) {
	{ a * s } -> std::same_as<T>;  ///< Scalar multiplication must return T
	{ s * a } -> std::same_as<T>;  ///< Scalar multiplication (commutative)
	{ a + b } -> std::same_as<T>;  ///< Addition must return T
	{ a += b };                    ///< Compound addition must be valid
};

/**
 * @brief Provides interpolation functions.
 * @tparam TData The data type.
 * @tparam TWeight The weight type.
 *
 * Implements various forms of interpolation, including linear, bilinear, triangular, and array-based interpolation.
 */
template <typename TData, typename TWeight>
	requires Interpolable<TData, TWeight> && InterpolationWeight<TWeight>
struct Interpolation {
	/**
	 * @brief Computes 1 - value for interpolation.
	 * @param minus Value to subtract from 1.
	 * @return The complement of the given weight.
	 */
	static constexpr TWeight getOneMinus(const TWeight& minus) {
		return static_cast<TWeight>(1.0) - minus;
	}

	/**
	 * @brief Performs linear interpolation.
	 * @param a First data point.
	 * @param b Second data point.
	 * @param wA Weight for the first data point.
	 * @param wB Weight for the second data point.
	 * @return Interpolated result.
	 */
	inline static TData lerp(const TData& a, const TData& b, const TWeight& wA, const TWeight& wB) {
		return (a * wA) + (b * wB);
	}

	/**
	 * @brief Performs linear interpolation with a single weight.
	 * @param a First data point.
	 * @param b Second data point.
	 * @param w Weight for the second data point.
	 * @return Interpolated result.
	 */
	inline static TData lerp(const TData& a, const TData& b, const TWeight& w) {
		return lerp(a, b, getOneMinus(w), w);
	}

	/**
	 * @brief Performs bilinear interpolation using explicit weights.
	 * @param topLeft Top-left data point.
	 * @param topRight Top-right data point.
	 * @param bottomLeft Bottom-left data point.
	 * @param bottomRight Bottom-right data point.
	 * @param weightTopLeft Weight for top-left.
	 * @param weightTopRight Weight for top-right.
	 * @param weightBottomLeft Weight for bottom-left.
	 * @param weightBottomRight Weight for bottom-right.
	 * @return Interpolated result.
	 */
	inline static TData blerp(
		const TData& topLeft, const TData& topRight,
		const TData& bottomLeft, const TData& bottomRight,
		const TWeight& weightTopLeft, const TWeight& weightTopRight,
		const TWeight& weightBottomLeft, const TWeight& weightBottomRight
		) {
		return (topLeft * weightTopLeft) + (topRight * weightTopRight) + (bottomLeft * weightBottomLeft) + (bottomRight * weightBottomRight);
	}

	/**
	 * @brief Performs bilinear interpolation with X and Y weights.
	 * @param topLeft Top-left data point.
	 * @param topRight Top-right data point.
	 * @param bottomLeft Bottom-left data point.
	 * @param bottomRight Bottom-right data point.
	 * @param wX Horizontal weight.
	 * @param wY Vertical weight.
	 * @return Interpolated result.
	 */
	inline static TData blerp(
		const TData& topLeft, const TData& topRight,
		const TData& bottomLeft, const TData& bottomRight,
		const TWeight& wX, const TWeight& wY
		) {
		const TWeight oneMinusWX = getOneMinus(wX);
		const TWeight oneMinusWY = getOneMinus(wY);
		const TWeight weightTopLeft = oneMinusWX * oneMinusWY;
		const TWeight weightTopRight = wX * oneMinusWY;
		const TWeight weightBottomLeft = oneMinusWX * wY;
		const TWeight weightBottomRight = wX * wY;
		return blerp(topLeft, topRight, bottomLeft, bottomRight, weightTopLeft, weightTopRight, weightBottomLeft, weightBottomRight);
	}

	/**
	 * @brief Performs triangular interpolation.
	 * @param t0 First data point.
	 * @param t1 Second data point.
	 * @param t2 Third data point.
	 * @param w0 Weight for the first data point.
	 * @param w1 Weight for the second data point.
	 * @param w2 Weight for the third data point.
	 * @return Interpolated result.
	 */
	inline static TData triangular_lerp(const TData& t0, const TData& t1, const TData& t2,
										const TWeight& w0, const TWeight& w1, const TWeight& w2) {
		return (t0 * w0) + (t1 * w1) + (t2 * w2);
	}

	/**
	 * @brief Performs interpolation on an array of values.
	 * @param data Data points.
	 * @param weight Corresponding weights.
	 * @return Interpolated result.
	 */
	inline static TData array_lerp(const std::span<const TData>& data, const std::span<const TWeight>& weight) {
		assert(data.size() == weight.size() && !data.empty());
		TData toReturn = data[0] * weight[0];
		for (size_t i = 1; i < data.size(); ++i) {
			toReturn += data[i] * weight[i];
		}
		return toReturn;
	}
};
/**
 * @brief Linear interpolation between two data points.
 *
 * This function performs linear interpolation between two data points using the specified weights.
 * It is a convenience wrapper around the corresponding method in the Interpolation struct.
 *
 * @tparam TData The type of the data to be interpolated.
 * @tparam TWeight The type of the interpolation weights.
 * @param a The first data point.
 * @param b The second data point.
 * @param wA The weight for the first data point.
 * @param wB The weight for the second data point.
 * @return TData The interpolated result.
 */
template <typename TData, typename TWeight> requires Interpolable<TData, TWeight> && InterpolationWeight<TWeight>
inline TData lerp(const TData& a, const TData& b, const TWeight& wA, const TWeight& wB) {
	return Interpolation<TData,TWeight>::lerp(a,b,wA,wB);
}
/**
 * @brief Linear interpolation between two data points with a single weight.
 *
 * This function performs linear interpolation between two data points using a single weight.
 * It is a convenience wrapper around the corresponding method in the Interpolation struct.
 *
 * @tparam TData The type of the data to be interpolated.
 * @tparam TWeight The type of the interpolation weights.
 * @param a The first data point.
 * @param b The second data point.
 * @param w The weight for the first data point.
 * @return TData The interpolated result.
 */
template <typename TData, typename TWeight> requires Interpolable<TData, TWeight> && InterpolationWeight<TWeight>
inline TData lerp(const TData& a, const TData& b, const TWeight& w) {
	return Interpolation<TData,TWeight>::lerp(a,b,w);
}
/**
 * @brief Bilinear interpolation between four data points with explicit weights.
 *
 * This function performs bilinear interpolation between four data points using the specified weights.
 * It is a convenience wrapper around the corresponding method in the Interpolation struct.
 *
 * @tparam TData The type of the data to be interpolated.
 * @tparam TWeight The type of the interpolation weights.
 * @param topLeft The top-left data point.
 * @param topRight The top-right data point.
 * @param bottomLeft The bottom-left data point.
 * @param bottomRight The bottom-right data point.
 * @param weightTopLeft The weight for the top-left data point.
 * @param weightTopRight The weight for the top-right data point.
 * @param weightBottomLeft The weight for the bottom-left data point.
 * @param weightBottomRight The weight for the bottom-right data point.
 * @return TData The interpolated result.
 */
template <typename TData, typename TWeight> requires Interpolable<TData, TWeight> && InterpolationWeight<TWeight>
inline TData blerp(
		const TData& topLeft, const TData& topRight,
		const TData& bottomLeft, const TData& bottomRight,
		const TWeight& weightTopLeft, const TWeight& weightTopRight,
		const TWeight& weightBottomLeft, const TWeight& weightBottomRight
		) {
	return Interpolation<TData,TWeight>::blerp(topLeft, topRight, bottomLeft, bottomRight, weightTopLeft, weightTopRight, weightBottomLeft, weightBottomRight);
}
/**
 * @brief Bilinear interpolation between four data points with X and Y weights.
 *
 * This function performs bilinear interpolation between four data points using X and Y weights.
 * It is a convenience wrapper around the corresponding method in the Interpolation struct.
 *
 * @tparam TData The type of the data to be interpolated.
 * @tparam TWeight The type of the interpolation weights.
 * @param topLeft The top-left data point.
 * @param topRight The top-right data point.
 * @param bottomLeft The bottom-left data point.
 * @param bottomRight The bottom-right data point.
 * @param wX The X weight.
 * @param wY The Y weight.
 * @return TData The interpolated result.
 */
template <typename TData, typename TWeight> requires Interpolable<TData, TWeight> && InterpolationWeight<TWeight>
inline TData blerp(
		const TData& topLeft, const TData& topRight,
		const TData& bottomLeft, const TData& bottomRight,
		const TWeight& wX, const TWeight& wY
		) {
	return Interpolation<TData,TWeight>::blerp(topLeft, topRight, bottomLeft, bottomRight, wX, wY);
}
/**
 * @brief Triangular interpolation between three data points.
 *
 * This function performs triangular interpolation between three data points using the specified weights.
 * It is a convenience wrapper around the corresponding method in the Interpolation struct.
 *
 * @tparam TData The type of the data to be interpolated.
 * @tparam TWeight The type of the interpolation weights.
 * @param t0 The first data point.
 * @param t1 The second data point.
 * @param t2 The third data point.
 * @param w0 The weight for the first data point.
 * @param w1 The weight for the second data point.
 * @param w2 The weight for the third data point.
 * @return TData The interpolated result.
 */
template <typename TData, typename TWeight> requires Interpolable<TData, TWeight> && InterpolationWeight<TWeight>
inline TData triangular_lerp(const TData& t0, const TData& t1, const TData& t2,
						  const TWeight& w0, const TWeight& w1, const TWeight& w2) {
	return Interpolation<TData,TWeight>::triangular_lerp(t0,t1,t2,w0,w1,w2);
}
/**
 * @brief Interpolation from an array of data points with corresponding weights.
 *
 * This function performs interpolation from an array of data points using the specified weights.
 * It is a convenience wrapper around the corresponding method in the Interpolation struct.
 * The number of data points and weights must be the same and non-empty.
 *
 * @tparam TData The type of the data to be interpolated.
 * @tparam TWeight The type of the interpolation weights.
 * @param data The array of data points.
 * @param weight The array of weights.
 * @return TData The interpolated result.
 */
template <typename TData, typename TWeight> requires Interpolable<TData, TWeight> && InterpolationWeight<TWeight>
inline TData array_lerp(const std::span<const TData>& data, const std::span<const TWeight>& weight) {
	return Interpolation<TData,TWeight>::array_lerp(data,weight);
}

/**
 * @brief The four corner weights of one bilinear blend.
 * @tparam TWeight Weight type; must be a floating-point or fixed-point type.
 *
 * A caller that needs the weights themselves (to blend several fields with one fetch, or
 * to hand them to a shader) can compute them once instead of re-deriving them per channel.
 * The corner order matches `blerp` top-left, top-right, bottom-left, bottom-right.
 */
template <typename TWeight> requires InterpolationWeight<TWeight>
struct BilinearWeights {
	/// @brief Weight of the top-left corner.
	TWeight topLeft {};
	/// @brief Weight of the top-right corner.
	TWeight topRight {};
	/// @brief Weight of the bottom-left corner.
	TWeight bottomLeft {};
	/// @brief Weight of the bottom-right corner.
	TWeight bottomRight {};

	/**
	 * @brief Derives the four weights from two axis weights.
	 * @param wX Horizontal weight, usually in `[0, 1]`.
	 * @param wY Vertical weight, usually in `[0, 1]`.
	 * @return The weights, summing to one when the inputs are in range.
	 */
	static constexpr BilinearWeights fromWeights(const TWeight& wX, const TWeight& wY) {
		const TWeight oneMinusWX = Interpolation<TWeight, TWeight>::getOneMinus(wX);
		const TWeight oneMinusWY = Interpolation<TWeight, TWeight>::getOneMinus(wY);
		return { oneMinusWX * oneMinusWY, wX * oneMinusWY, oneMinusWX * wY, wX * wY };
	}
};

/**
 * @brief The eight corner weights of one trilinear blend.
 * @tparam TWeight Weight type; must be a floating-point or fixed-point type.
 *
 * The corner names read as `x y z`, so `c100` is the corner at `x1, y0, z0`: the first
 * digit is the X side, the second the Y side, the third the Z side. Ordered that way the
 * eight weights are a direct extension of `BilinearWeights`, which is what keeps the
 * trilinear case auditable instead of a wall of `(1 - t)` products.
 */
template <typename TWeight> requires InterpolationWeight<TWeight>
struct TrilinearWeights {
	/// @brief Weight of the `(x0, y0, z0)` corner.
	TWeight c000 {};
	/// @brief Weight of the `(x1, y0, z0)` corner.
	TWeight c100 {};
	/// @brief Weight of the `(x0, y1, z0)` corner.
	TWeight c010 {};
	/// @brief Weight of the `(x1, y1, z0)` corner.
	TWeight c110 {};
	/// @brief Weight of the `(x0, y0, z1)` corner.
	TWeight c001 {};
	/// @brief Weight of the `(x1, y0, z1)` corner.
	TWeight c101 {};
	/// @brief Weight of the `(x0, y1, z1)` corner.
	TWeight c011 {};
	/// @brief Weight of the `(x1, y1, z1)` corner.
	TWeight c111 {};

	/**
	 * @brief Derives the eight weights from three axis weights.
	 * @param wX Horizontal weight, usually in `[0, 1]`.
	 * @param wY Vertical weight, usually in `[0, 1]`.
	 * @param wZ Depth weight, usually in `[0, 1]`.
	 * @return The weights, summing to one when the inputs are in range.
	 */
	static constexpr TrilinearWeights fromWeights(const TWeight& wX, const TWeight& wY,
												  const TWeight& wZ) {
		const BilinearWeights<TWeight> nearPlane = BilinearWeights<TWeight>::fromWeights(wX, wY);
		const TWeight oneMinusWZ = Interpolation<TWeight, TWeight>::getOneMinus(wZ);
		return { nearPlane.topLeft * oneMinusWZ,    nearPlane.topRight * oneMinusWZ,
				 nearPlane.bottomLeft * oneMinusWZ, nearPlane.bottomRight * oneMinusWZ,
				 nearPlane.topLeft * wZ,            nearPlane.topRight * wZ,
				 nearPlane.bottomLeft * wZ,         nearPlane.bottomRight * wZ };
	}
};

/**
 * @brief Trilinear interpolation between the eight corners of a cell.
 *
 * The trilinear case is bilinear twice: blend the four near-plane corners and the four
 * far-plane corners horizontally and vertically, then blend those two results along Z.
 * Writing it that way keeps it consistent with @ref blerp instead of growing a separate
 * eight-term formula that can disagree with the 2D one at `wZ == 0`.
 *
 * @tparam TData The type of the data to be interpolated.
 * @tparam TWeight The type of the interpolation weights.
 * @param c000 Corner at `(x0, y0, z0)`.
 * @param c100 Corner at `(x1, y0, z0)`.
 * @param c010 Corner at `(x0, y1, z0)`.
 * @param c110 Corner at `(x1, y1, z0)`.
 * @param c001 Corner at `(x0, y0, z1)`.
 * @param c101 Corner at `(x1, y0, z1)`.
 * @param c011 Corner at `(x0, y1, z1)`.
 * @param c111 Corner at `(x1, y1, z1)`.
 * @param wX Horizontal weight.
 * @param wY Vertical weight.
 * @param wZ Depth weight.
 * @return The interpolated result.
 */
template <typename TData, typename TWeight> requires Interpolable<TData, TWeight> && InterpolationWeight<TWeight>
inline TData tlerp(const TData& c000, const TData& c100, const TData& c010, const TData& c110,
				   const TData& c001, const TData& c101, const TData& c011, const TData& c111,
				   const TWeight& wX, const TWeight& wY, const TWeight& wZ) {
	const TData nearPlane = blerp(c000, c100, c010, c110, wX, wY);
	const TData farPlane = blerp(c001, c101, c011, c111, wX, wY);
	return lerp(nearPlane, farPlane, wZ);
}

/**
 * @brief Bilinearly samples a flat, row-major 2D grid with clamped edges.
 * @tparam TData Sample type of the grid.
 * @tparam TWeight Coordinate type; must be floating point so the lattice cell can be found.
 * @param grid Samples, `width * height` entries, row-major.
 * @param width Grid width in samples.
 * @param height Grid height in samples.
 * @param x Sample position in samples; clamped into `[0, width - 1]`.
 * @param y Sample position in samples; clamped into `[0, height - 1]`.
 * @return The interpolated sample, or `TData{}` when the grid is empty or too small.
 *
 * This is the "sample my field at a fractional position" case that several callsites had
 * written by hand (`Euphemy/Util/EuphNoise.cpp`, `Lotte/Procedural/LteGuiMaterials.cpp` and
 * the bilinear kernel of `Euphemy/Media/Image/EuphImage.hpp`). Clamping the coordinate
 * rather than the index is what keeps the right and bottom edges inside the grid instead
 * of reading one row past it.
 */
template <typename TData, typename TWeight>
	requires Interpolable<TData, TWeight> && std::floating_point<TWeight> &&
			 std::default_initializable<TData>
inline TData bilinearSample(const std::span<const TData>& grid, std::uint32_t width,
							std::uint32_t height, const TWeight& x, const TWeight& y) {
	if (width == 0 || height == 0 || grid.size() < std::size_t(width) * height) return TData {};
	const TWeight maximumX = static_cast<TWeight>(width - 1);
	const TWeight maximumY = static_cast<TWeight>(height - 1);
	const TWeight clampedX = x < TWeight(0) ? TWeight(0) : (x > maximumX ? maximumX : x);
	const TWeight clampedY = y < TWeight(0) ? TWeight(0) : (y > maximumY ? maximumY : y);
	const auto x0 = static_cast<std::uint32_t>(clampedX);
	const auto y0 = static_cast<std::uint32_t>(clampedY);
	const std::uint32_t x1 = std::min(x0 + 1, width - 1);
	const std::uint32_t y1 = std::min(y0 + 1, height - 1);
	const std::size_t row0 = std::size_t(y0) * width;
	const std::size_t row1 = std::size_t(y1) * width;
	return blerp(grid[row0 + x0], grid[row0 + x1], grid[row1 + x0], grid[row1 + x1],
				 clampedX - static_cast<TWeight>(x0), clampedY - static_cast<TWeight>(y0));
}

/**
 * @brief Trilinearly samples a flat, row-major 3D grid with clamped edges.
 * @tparam TData Sample type of the grid.
 * @tparam TWeight Coordinate type; must be floating point so the lattice cell can be found.
 * @param grid Samples, `width * height * depth` entries, `x` fastest and `z` slowest.
 * @param width Grid width in samples.
 * @param height Grid height in samples.
 * @param depth Grid depth in samples.
 * @param x Sample position in samples; clamped into `[0, width - 1]`.
 * @param y Sample position in samples; clamped into `[0, height - 1]`.
 * @param z Sample position in samples; clamped into `[0, depth - 1]`.
 * @return The interpolated sample, or `TData{}` when the grid is empty or too small.
 *
 * The companion of `bilinearSample` for volume data: a light-probe grid, a 3D gradient
 * texture or a colour cube all sample this way, and all of them need the same edge rule so
 * a border cell cannot read past the volume.
 */
template <typename TData, typename TWeight>
	requires Interpolable<TData, TWeight> && std::floating_point<TWeight> &&
			 std::default_initializable<TData>
inline TData trilinearSample(const std::span<const TData>& grid, std::uint32_t width,
							 std::uint32_t height, std::uint32_t depth, const TWeight& x,
							 const TWeight& y, const TWeight& z) {
	if (width == 0 || height == 0 || depth == 0 ||
		grid.size() < std::size_t(width) * height * depth) {
		return TData {};
	}
	const TWeight maximumX = static_cast<TWeight>(width - 1);
	const TWeight maximumY = static_cast<TWeight>(height - 1);
	const TWeight maximumZ = static_cast<TWeight>(depth - 1);
	const TWeight clampedX = x < TWeight(0) ? TWeight(0) : (x > maximumX ? maximumX : x);
	const TWeight clampedY = y < TWeight(0) ? TWeight(0) : (y > maximumY ? maximumY : y);
	const TWeight clampedZ = z < TWeight(0) ? TWeight(0) : (z > maximumZ ? maximumZ : z);
	const auto x0 = static_cast<std::uint32_t>(clampedX);
	const auto y0 = static_cast<std::uint32_t>(clampedY);
	const auto z0 = static_cast<std::uint32_t>(clampedZ);
	const std::uint32_t x1 = std::min(x0 + 1, width - 1);
	const std::uint32_t y1 = std::min(y0 + 1, height - 1);
	const std::uint32_t z1 = std::min(z0 + 1, depth - 1);
	const std::size_t slice = std::size_t(width) * height;
	const std::size_t row00 = std::size_t(z0) * slice + std::size_t(y0) * width;
	const std::size_t row10 = std::size_t(z0) * slice + std::size_t(y1) * width;
	const std::size_t row01 = std::size_t(z1) * slice + std::size_t(y0) * width;
	const std::size_t row11 = std::size_t(z1) * slice + std::size_t(y1) * width;
	return tlerp(grid[row00 + x0], grid[row00 + x1], grid[row10 + x0], grid[row10 + x1],
				 grid[row01 + x0], grid[row01 + x1], grid[row11 + x0], grid[row11 + x1],
				 clampedX - static_cast<TWeight>(x0), clampedY - static_cast<TWeight>(y0),
				 clampedZ - static_cast<TWeight>(z0));
}

} // namespace Util
} // namespace Elv

#endif // ELVINTERPOLATION_HPP
