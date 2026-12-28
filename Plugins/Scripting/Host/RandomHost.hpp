#ifndef MH_SCRIPTING_HOST_RANDOMHOST_HPP
#define MH_SCRIPTING_HOST_RANDOMHOST_HPP
/**
 * @file RandomHost.hpp
 * @brief Header-only standard C++ `<random>` engine handles for scripts and Wasm.
 *
 * Replaces the hand-written `Sandbox/JS/Wrappers/Util/JsRandom.{hpp,cpp}` with a
 * descriptor-driven module reusable across QuickJS, WasmJIT, Lua, Ruby, and Python.
 */
#include <cstdint>
#include <optional>
#include <random>

namespace Mh::Scripting::Host::Random {

/**
 * @brief Generic wrapper around any standard C++ UniformRandomBitGenerator engine.
 * @tparam Engine Standard `<random>` engine type.
 */
template <typename Engine>
class EngineHandle {
public:
	/** @brief Constructs an engine optionally seeded with @p seed. */
	explicit EngineHandle(std::optional<std::int32_t> seed = std::nullopt)
		: engine_(seed.has_value()
					  ? Engine(static_cast<typename Engine::result_type>(*seed))
					  : Engine())
	{
	}

	/** @brief Advances the engine and returns the next sample as `double`. */
	double generate() { return static_cast<double>(engine_()); }

	/** @brief Discards @p count upcoming samples when positive. */
	void discard(std::int64_t count = 1)
	{
		if (count > 0) {
			engine_.discard(static_cast<unsigned long long>(count));
		}
	}

	/** @brief Returns the minimum output value produced by this engine. */
	double min() const noexcept { return static_cast<double>(Engine::min()); }

	/** @brief Returns the maximum output value produced by this engine. */
	double max() const noexcept { return static_cast<double>(Engine::max()); }

private:
	Engine engine_;
};

/** @brief Handle alias for `std::minstd_rand0`. */
using MinstdRand0 = EngineHandle<std::minstd_rand0>;
/** @brief Handle alias for `std::minstd_rand`. */
using MinstdRand = EngineHandle<std::minstd_rand>;
/** @brief Handle alias for `std::mt19937`. */
using Mt19937 = EngineHandle<std::mt19937>;
/** @brief Handle alias for `std::mt19937_64`. */
using Mt19937_64 = EngineHandle<std::mt19937_64>;
/** @brief Handle alias for `std::ranlux24_base`. */
using Ranlux24Base = EngineHandle<std::ranlux24_base>;
/** @brief Handle alias for `std::ranlux48_base`. */
using Ranlux48Base = EngineHandle<std::ranlux48_base>;
/** @brief Handle alias for `std::ranlux24`. */
using Ranlux24 = EngineHandle<std::ranlux24>;
/** @brief Handle alias for `std::ranlux48`. */
using Ranlux48 = EngineHandle<std::ranlux48>;
/** @brief Handle alias for `std::knuth_b`. */
using KnuthB = EngineHandle<std::knuth_b>;

} // namespace Mh::Scripting::Host::Random

#endif // MH_SCRIPTING_HOST_RANDOMHOST_HPP
