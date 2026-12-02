#ifndef LTEPINGPONG_HPP
#define LTEPINGPONG_HPP
/**
 * @file LtePingPong.hpp
 * @brief Two buffers that take turns being the read side and the write side of a pass.
 *
 * Every multi-pass image operation in this engine - blur, depth of field, bloom, the grade
 * chain - has the same shape: pass *n* reads buffer A, writes buffer B, and pass *n+1* does the
 * reverse. A pass cannot read and write one buffer at the same time (that is a feedback loop,
 * and on tiled hardware it is undefined even when it "works"), so the pair is not an
 * optimisation; it is the requirement.
 *
 * @section lte_pingpong_general One template, any storage
 *
 * The pattern is about *two identical buffers and an index*, not about textures, so the class is
 * a template over the storage type: `std::vector<T>` in a CPU reference, `Image2D<Pixel>` for an
 * intermediate image, `Lotte::Texture` for a GPU pass. The GPU case gets a factory helper and an
 * `isValid` overload at the bottom of this file; everything else needs nothing.
 *
 * @section lte_pingpong_usage How it is used
 *
 * @code
 * auto targets = createPingPongTexture(factory, Kld::TextureFormat::RGBA16F, width, height);
 * for (int pass = 0; pass < passes; ++pass) {
 *     recordBlur(commands, targets.read(), targets.write(), direction);
 *     targets.swap();          // the fresh result becomes the next pass's input
 * }
 * // After an even number of passes, `read()` holds the original again; after an odd number it
 * // holds the result. Callers that care either fix the parity or blit the final image out.
 * @endcode
 *
 * @warning `swap()` moves no data. If the caller forgets it, the next pass reads the buffer it
 *          just wrote - which is not always a crash, and is always a wrong picture.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Euphemy/Media/Image/EuphImage.hpp>
#include <array>
#include <cstdint>
#include <utility>

namespace Lotte {
namespace Gfx {

/**
 * @brief Two buffers with a read side and a write side that trade places.
 *
 * @tparam T Storage type; must be default-constructible and movable, which every buffer type
 *           here is (a Kaldi proxy, an `Image2D`, a `std::vector`).
 *
 * The default-constructed pair is empty in whatever sense @p T allows; the class itself only
 * promises that @ref read and @ref write are different objects.
 */
template <typename T>
class PingPong {
public:
	/** @brief Creates two default-constructed buffers. */
	PingPong() = default;
	/**
	 * @brief Creates a pair from two already-built buffers.
	 * @param first Buffer that becomes the initial read side.
	 * @param second Buffer that becomes the initial write side.
	 */
	PingPong(T first, T second)
		: buffers_ { std::move(first), std::move(second) }
	{
	}

	/** @brief The buffer a pass should read. */
	[[nodiscard]] T& read() noexcept { return buffers_[front_]; }
	/** @brief The buffer a pass should read. */
	[[nodiscard]] const T& read() const noexcept { return buffers_[front_]; }
	/** @brief The buffer a pass should write into. */
	[[nodiscard]] T& write() noexcept { return buffers_[1 - front_]; }
	/** @brief The buffer a pass should write into. */
	[[nodiscard]] const T& write() const noexcept { return buffers_[1 - front_]; }

	/**
	 * @brief Promotes the write side to the read side.
	 *
	 * Call this exactly once after recording the pass that filled @ref write().
	 */
	void swap() noexcept { front_ = 1 - front_; }

	/** @brief `0` when the first buffer is the read side, `1` otherwise. */
	[[nodiscard]] std::uint32_t readIndex() const noexcept { return front_; }

private:
	std::array<T, 2> buffers_ {};
	std::uint32_t front_ = 0;
};

/**
 * @brief Creates a pair of identically described textures for a multi-pass operation.
 * @param factory Factory that records the two create commands (and their destroys).
 * @param format Texel format; `RGBA16F` for an HDR chain.
 * @param width Width in pixels; must be non-zero.
 * @param height Height in pixels; must be non-zero.
 * @param options Mip behaviour; a ping-pong target is normally single-mip.
 * @return The pair, first buffer readable.
 * @throws std::invalid_argument When an extent is zero (through the factory).
 *
 * Both textures must live as long as the passes do; the factory owns their destroy commands, so
 * dropping the pair is enough.
 */
[[nodiscard]] MH_LOTTE_API PingPong<Texture> createPingPongTexture(
	ResourceFactory& factory, Kld::TextureFormat format, std::uint16_t width,
	std::uint16_t height, TextureCreateOptions options = {});

/** @brief True when both sides of a texture pair hold a live Kaldi handle. */
[[nodiscard]] MH_LOTTE_API bool isValid(const PingPong<Texture>& textures) noexcept;

/** @brief True when both sides of an image pair carry pixels of the same size. */
[[nodiscard]] MH_LOTTE_API bool isValid(
	const PingPong<Euph::Media::Image::Image2D<Euph::Media::Image::PixelRGBA_U8> >& images) noexcept;

} // namespace Gfx
} // namespace Lotte

#endif // LTEPINGPONG_HPP
