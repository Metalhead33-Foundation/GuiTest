#ifndef ELVRNG_HPP
#define ELVRNG_HPP
/**
 * @file ElvRng.hpp
 * @brief The small seeded generator from `MhLib/Util/MhRNG` plus the engine concepts the tree uses instead of naming `std::mt19937`.
 *
 * Salvaged from `MhLib/Util/MhRNG.{hpp,cpp}` on the `GuiTest-legacy2` tree. The
 * algorithm (a 32-bit multiply-xorshift word per call) is the legacy one and is kept
 * bit-for-bit, because saved data and tests written against it must keep reproducing.
 * The surface around it changed:
 *
 * - **It models the standard engine vocabulary.** `Rng` has `result_type`, static
 *   `min()`/`max()` and `operator()`, so it can be handed to `std::uniform_int_distribution`,
 *   to `std::shuffle` and to every generator in Euphemy that used to demand
 *   `std::mt19937`. There is no adapter class: the type itself is the engine.
 * - **Two concepts replace the legacy `RandomNumberGenerator` trait.** `UniformRandomEngine` is what a consumer needs (an engine that emits unsigned words),
 *   `SeededRandomEngine` adds "constructible from a `std::uint32_t` seed", which is
 *   what every seeded convenience overload in the tree actually requires. The legacy
 *   trait required `seed()` to return `void` and `min()`/`max()` to be non-static,
 *   which `std::mt19937` satisfies but most engines do not; it never constrained a
 *   single function.
 * - **Degenerate ranges return instead of crashing.** `generate(0)` used to divide by
 *   zero and `generate(min, max)` with `max <= min` did the same. Both now return
 *   `min` (or 0), and the modulo bias of `%` is documented rather than hidden.
 * - **The odd `operator<<` overloads on `std::deque` are gone.** They were an operator
 *   that picked an element; `pick()` already says that, and overloading `<<` for a
 *   container made the header surprising without adding anything.
 *
 * @note The generator is **not** cryptographic and is not claimed to be. It is a fast,
 *       seedable word source for procedural content, test fixtures and sampling.
 * @note `Rng(0)` is a valid seed: the recurrence adds `0xe120fc15` before the first
 *       multiply, so seed 0 does not produce a degenerate all-zero stream.
 */
#include <Elvavena/Util/ElvUtilGlobals.hpp>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <span>
#include <string>
#include <vector>
namespace Elv {
namespace Util {

/**
 * @brief Concept for a uniform random bit generator: static bounds and a callable that emits words.
 * @tparam Engine Candidate engine type.
 *
 * This is exactly what `std::uniform_int_distribution`, `std::shuffle` and the
 * `rng*` fills in Euphemy need from a generator, expressed once so a consumer can
 * accept `std::mt19937`, `std::minstd_rand`, `Elv::Util::Rng` or a project-specific
 * engine without naming any of them.
 */
template <typename Engine>
concept UniformRandomEngine = requires(Engine& engine) {
	typename Engine::result_type;
	requires std::unsigned_integral<typename Engine::result_type>;
	{ engine() } -> std::convertible_to<typename Engine::result_type>;
	{ Engine::min() } -> std::convertible_to<typename Engine::result_type>;
	{ Engine::max() } -> std::convertible_to<typename Engine::result_type>;
};

/**
 * @brief Concept for an engine that can be constructed from a 32-bit seed.
 * @tparam Engine Candidate engine type.
 *
 * Every seeded convenience overload in the tree does the same three things: take a
 * `std::uint32_t`, construct an engine from it, and fill something. This concept is
 * that requirement; `Rng` and every `std::` engine satisfy it.
 */
template <typename Engine>
concept SeededRandomEngine = UniformRandomEngine<Engine> && std::constructible_from<Engine, std::uint32_t>;

/**
 * @brief A small, seedable, copyable 32-bit generator.
 *
 * The state is the seed itself; every call mutates it. Copying an `Rng` copies the
 * stream position, which is what makes "generate, copy, compare" tests possible.
 */
class MH_UTIL_API Rng
{
public:
	/// @brief Word type emitted by `operator()`.
	using result_type = std::uint32_t;

	/**
	 * @brief Constructs a generator from a seed.
	 * @param seed Initial state. The same seed always produces the same stream.
	 */
	explicit Rng(std::uint32_t seed = 0) noexcept;

	/**
	 * @brief Copy construction copies the stream position.
	 * @param cpy Generator to copy the state from.
	 */
	Rng(const Rng& cpy) = default;
	/**
	 * @brief Copy assignment copies the stream position.
	 * @param cpy Generator to copy the state from.
	 * @return A reference to this generator.
	 */
	Rng& operator=(const Rng& cpy) = default;

	/**
	 * @brief Re-seeds the generator.
	 * @param seed New state; the next @ref generate call restarts the stream from it.
	 * @return A reference to this generator.
	 */
	Rng& operator=(std::uint32_t seed) noexcept;

	/**
	 * @brief Returns the current state.
	 * @return The seed value the next call will start from.
	 */
	[[nodiscard]] std::uint32_t getSeed() const noexcept;

	/**
	 * @brief Re-seeds the generator.
	 * @param value New state.
	 */
	void setSeed(std::uint32_t value) noexcept;

	/**
	 * @brief Smallest value `operator()` can return.
	 * @return Zero.
	 */
	static constexpr result_type min() noexcept { return 0; }

	/**
	 * @brief Largest value `operator()` can return.
	 * @return `UINT32_MAX`.
	 */
	static constexpr result_type max() noexcept { return std::numeric_limits<result_type>::max(); }

	/**
	 * @brief Advances the stream and returns one 32-bit word.
	 * @return A pseudo-random word; the generator's full 32-bit range.
	 */
	[[nodiscard]] result_type operator()() noexcept { return generate(); }

	/**
	 * @brief Advances the stream and returns one 32-bit word.
	 * @return A pseudo-random word; the generator's full 32-bit range.
	 */
	[[nodiscard]] result_type generate() noexcept;

	/**
	 * @brief Returns a value in `[0, 1]`.
	 * @return One normalized word.
	 */
	[[nodiscard]] float generateFloat() noexcept;

	/**
	 * @brief Returns a value in `[0, 1]`.
	 * @return One normalized word, in double precision.
	 */
	[[nodiscard]] double generateDouble() noexcept;

	/**
	 * @brief Returns a value in `[0, max)`.
	 * @param max Exclusive upper bound; zero returns zero instead of dividing by it.
	 * @return One bounded word.
	 * @note This is a plain modulo reduction, so it is biased towards the low end when
	 *       `max` does not divide `2^32`. Use `std::uniform_int_distribution` with this
	 *       engine when the bias matters.
	 */
	[[nodiscard]] std::uint32_t generate(std::uint32_t max) noexcept;

	/**
	 * @brief Returns a value in `[0, max)`.
	 * @param max Exclusive upper bound.
	 * @return One bounded normalized value.
	 */
	[[nodiscard]] float generateFloat(float max) noexcept;

	/**
	 * @brief Returns a value in `[0, max)`.
	 * @param max Exclusive upper bound.
	 * @return One bounded normalized value, in double precision.
	 */
	[[nodiscard]] double generateDouble(double max) noexcept;

	/**
	 * @brief Returns a value in `[min, max)`.
	 * @param min Inclusive lower bound.
	 * @param max Exclusive upper bound; `max <= min` returns @p min.
	 * @return One word inside the range.
	 */
	[[nodiscard]] std::uint32_t generate(std::uint32_t min, std::uint32_t max) noexcept;

	/**
	 * @brief Returns a value in `[min, max)`.
	 * @param min Inclusive lower bound.
	 * @param max Exclusive upper bound; `max <= min` returns @p min.
	 * @return One value inside the range.
	 */
	[[nodiscard]] float generateFloat(float min, float max) noexcept;

	/**
	 * @brief Returns a value in `[min, max)`.
	 * @param min Inclusive lower bound.
	 * @param max Exclusive upper bound; `max <= min` returns @p min.
	 * @return One value inside the range, in double precision.
	 */
	[[nodiscard]] double generateDouble(double min, double max) noexcept;

	/**
	 * @brief Picks an index in `[0, count)`.
	 * @param count Number of candidates; zero returns zero.
	 * @return The chosen index.
	 */
	[[nodiscard]] std::size_t pickIndex(std::size_t count) noexcept;

	/**
	 * @brief Picks an element of a contiguous container.
	 * @tparam T Element type of the container.
	 * @param data Container to index; an empty container is a precondition violation.
	 * @return A reference to the chosen element.
	 * @warning A reference cannot represent "nothing was picked", so the container must
	 *          not be empty. Use @ref pickIndex when the size may be zero.
	 */
	template <typename T> T& pick(std::vector<T>& data) noexcept
	{
		return data[pickIndex(data.size())];
	}

	/**
	 * @brief Picks an element of a contiguous container.
	 * @tparam T Element type of the container.
	 * @param data Container to index; an empty container is a precondition violation.
	 * @return A reference to the chosen element.
	 */
	template <typename T> const T& pick(const std::vector<T>& data) noexcept
	{
		return data[pickIndex(data.size())];
	}

	/**
	 * @brief Picks an element of a fixed-extent array.
	 * @tparam T Element type of the array.
	 * @tparam Size Number of elements; zero is a precondition violation.
	 * @param data Array to index.
	 * @return A reference to the chosen element.
	 */
	template <typename T, std::size_t Size> T& pick(std::array<T, Size>& data) noexcept
	{
		return data[pickIndex(data.size())];
	}

	/**
	 * @brief Picks an element of a fixed-extent array.
	 * @tparam T Element type of the array.
	 * @tparam Size Number of elements; zero is a precondition violation.
	 * @param data Array to index.
	 * @return A reference to the chosen element.
	 */
	template <typename T, std::size_t Size> const T& pick(const std::array<T, Size>& data) noexcept
	{
		return data[pickIndex(data.size())];
	}

	/**
	 * @brief Picks a character of a string.
	 * @tparam Char Character type.
	 * @tparam Traits Character traits of the string.
	 * @tparam Allocator Allocator of the string.
	 * @param data String to index; an empty string is a precondition violation.
	 * @return A reference to the chosen character.
	 */
	template <typename Char, typename Traits, typename Allocator>
	Char& pick(std::basic_string<Char, Traits, Allocator>& data) noexcept
	{
		return data[pickIndex(data.size())];
	}

	/**
	 * @brief Picks a character of a string.
	 * @tparam Char Character type.
	 * @tparam Traits Character traits of the string.
	 * @tparam Allocator Allocator of the string.
	 * @param data String to index; an empty string is a precondition violation.
	 * @return A reference to the chosen character.
	 */
	template <typename Char, typename Traits, typename Allocator>
	const Char& pick(const std::basic_string<Char, Traits, Allocator>& data) noexcept
	{
		return data[pickIndex(data.size())];
	}

	/**
	 * @brief Picks an element of a deque.
	 * @tparam T Element type of the deque.
	 * @param data Deque to index; an empty deque is a precondition violation.
	 * @return A reference to the chosen element.
	 */
	template <typename T> T& pick(std::deque<T>& data) noexcept { return data[pickIndex(data.size())]; }

	/**
	 * @brief Picks an element of a deque.
	 * @tparam T Element type of the deque.
	 * @param data Deque to index; an empty deque is a precondition violation.
	 * @return A reference to the chosen element.
	 */
	template <typename T> const T& pick(const std::deque<T>& data) noexcept
	{
		return data[pickIndex(data.size())];
	}

	/**
	 * @brief Picks an element of a span.
	 * @tparam T Element type of the span.
	 * @param data Span to index; an empty span is a precondition violation.
	 * @return A reference to the chosen element.
	 */
	template <typename T> T& pick(std::span<T> data) noexcept { return data[pickIndex(data.size())]; }

	/**
	 * @brief Picks an element of a span.
	 * @tparam T Element type of the span.
	 * @param data Span to index; an empty span is a precondition violation.
	 * @return A reference to the chosen element.
	 */
	template <typename T> const T& pick(std::span<const T> data) noexcept
	{
		return data[pickIndex(data.size())];
	}

private:
	std::uint32_t seed_; ///< Generator state; every draw mutates it.
};

} // namespace Util
} // namespace Elv

#endif // ELVRNG_HPP
