#ifndef EUPHNEURONPROGRAM_HPP
#define EUPHNEURONPROGRAM_HPP
/**
 * @file EuphNeuronProgram.hpp
 * @brief A data-oriented neuron network: one flat state array plus an instruction stream.
 *
 * This design replaces the object-per-neuron model (`Simpleton`, `Complex`, `Random`, the
 * `Node` hierarchy and `NeuronValue`). That model made every neuron an object with a virtual
 * `getNeuron()`, a `std::unordered_map` of weighted parents, and a clamp on every write - the
 * shape two independent reviews of it (`DEEPSEEK_SUGGESTION.md`, `GEMINI_SUGGESTION.md`) said
 * to replace with **contiguous state plus an opcode program**.
 *
 * @section euph_neuron_what_was_kept What survived the rewrite
 *
 * | Original | Here |
 * |---|---|
 * | `NeuronValue` (a value in `[-1, 1]`, fuzzy convertible) | `Neuron` is `float`; `fromFuzzy`/`toFuzzy` are the conversions, `clamp` an instruction |
 * | `Simpleton` (a constant) | `assign()` |
 * | `Complex` (weighted parents) | `weightedSum()` - parents are indices, weights a parallel span |
 * | `Random` | `random()` - deterministic from an `Elv::Util::Rng` the caller owns |
 * | `Node`'s virtual `getNeuron()` | nothing: the value is `state[index]` |
 *
 * @section euph_neuron_execution How a pass runs
 *
 * The caller owns the state buffer (`std::span<Neuron>` of `neuronCount` entries)
 * and hands it to `execute`, so a pass allocates nothing and the same buffer can be
 * fed to a compute shader later. Instructions are a struct array with the indices and weights in
 * two parallel arrays - one cache-friendly walk, no per-instruction `std::vector`.
 *
 * Execution is *strictly sequential*: an instruction may read anything written before it, which
 * is exactly the depth ordering a forward pass needs and why a cycle is impossible by
 * construction.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Util/Core/ElvRng.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Euph {
namespace Util {
namespace Neural {

/** @brief The scalar a neuron holds; `[-1, 1]` is the convention, not an invariant. */
using Neuron = float;

/** @brief What one instruction computes. */
enum class NeuronOpcode : std::uint8_t {
	Assign,      ///< `state[target] = parameter`.
	WeightedSum, ///< `state[target] = sum(arguments[i] * weights[i])`.
	Activate,    ///< `state[target] = activation(state[firstArgument])`.
	Random,      ///< `state[target] = uniform(parameter, parameter2)`.
	Clamp        ///< `state[target] = clamp(state[target], parameter, parameter2)`.
};

/** @brief The activation functions an @ref NeuronOpcode::Activate can apply. */
enum class Activation : std::uint8_t {
	Identity, ///< Pass through.
	Tanh,     ///< `tanh(x)`, the natural fit for a `[-1, 1]` neuron.
	Sigmoid,  ///< `1 / (1 + exp(-x))`, in `(0, 1)`.
	Relu,     ///< `max(x, 0)`.
	Signed    ///< `2 / (1 + exp(-x)) - 1`, a sigmoid mapped to `[-1, 1]`.
};

/** @brief Maps a fuzzy value in `[0, 1]` onto a neuron value in `[-1, 1]`. */
[[nodiscard]] MH_EUPH_API Neuron fromFuzzy(float membership) noexcept;
/** @brief Maps a neuron value in `[-1, 1]` onto a fuzzy membership in `[0, 1]`. */
[[nodiscard]] MH_EUPH_API float toFuzzy(Neuron value) noexcept;
/** @brief Applies an activation function to one value. */
[[nodiscard]] MH_EUPH_API Neuron activate(Activation function, Neuron value) noexcept;
/** @brief A crisp answer: true when the value reaches @p threshold. */
[[nodiscard]] MH_EUPH_API bool isCrisp(Neuron value, Neuron threshold = 0.0f) noexcept;

/** @brief One entry of the instruction stream. */
struct Instruction {
	/** @brief What to compute. */
	NeuronOpcode opcode = NeuronOpcode::Assign;
	/** @brief Neuron the result is written to. */
	std::uint32_t target = 0;
	/** @brief First index into @ref Program::arguments (or the source neuron for `Activate`). */
	std::uint32_t firstArgument = 0;
	/** @brief Number of arguments; also the number of weights for `WeightedSum`. */
	std::uint32_t argumentCount = 0;
	/** @brief Constant, activation selector or lower bound, depending on the opcode. */
	float parameter = 0.0f;
	/** @brief Upper bound for `Random` and `Clamp`. */
	float parameter2 = 0.0f;
};

/**
 * @brief A neuron graph as a program over a flat state array.
 *
 * Build it once (at load time), then execute it per frame over a state buffer the caller owns.
 */
class MH_EUPH_API Program {
public:
	/** @brief Allocates a neuron and returns its index. */
	std::uint32_t allocateNeuron();
	/** @brief Number of neurons the state buffer must hold. */
	[[nodiscard]] std::uint32_t neuronCount() const noexcept { return neuronCount_; }

	/**
	 * @brief Writes a constant into a neuron.
	 * @param target Neuron index.
	 * @param value Constant to store.
	 */
	void assign(std::uint32_t target, Neuron value);
	/**
	 * @brief Writes a weighted sum of other neurons.
	 * @param target Neuron to write.
	 * @param inputs Source neurons, read in order.
	 * @param weights One weight per input; must have the same length.
	 * @throws std::invalid_argument When the spans differ in length.
	 */
	void weightedSum(std::uint32_t target, std::span<const std::uint32_t> inputs,
					 std::span<const Neuron> weights);
	/**
	 * @brief Applies an activation function to a neuron in place.
	 * @param target Neuron to read and write.
	 * @param function Activation to apply.
	 */
	void activate(std::uint32_t target, Activation function);
	/**
	 * @brief Writes a uniform random value into a neuron.
	 * @param target Neuron to write.
	 * @param minimum Lower bound, inclusive.
	 * @param maximum Upper bound, exclusive.
	 */
	void random(std::uint32_t target, Neuron minimum, Neuron maximum);
	/**
	 * @brief Clamps a neuron in place.
	 * @param target Neuron to clamp.
	 * @param minimum Lower bound.
	 * @param maximum Upper bound.
	 */
	void clamp(std::uint32_t target, Neuron minimum, Neuron maximum);

	/**
	 * @brief Runs the program over @p state.
	 * @param state Buffer with at least @ref neuronCount entries.
	 * @param rng Random source used by `Random` instructions.
	 * @throws std::invalid_argument When @p state is too small.
	 */
	void execute(std::span<Neuron> state, Elv::Util::Rng& rng) const;

	/**
	 * @brief Checks the program against itself.
	 * @return An empty string when the program is well formed, otherwise the first problem.
	 *
	 * Building a program is a load-time activity, so validating it once is cheaper than
	 * bounds-checking every instruction on every frame.
	 */
	[[nodiscard]] std::string validate() const;

	/** @brief The instruction stream, in execution order. */
	[[nodiscard]] std::span<const Instruction> instructions() const noexcept
	{
		return instructions_;
	}
	/** @brief The argument indices every instruction indexes into. */
	[[nodiscard]] std::span<const std::uint32_t> arguments() const noexcept
	{
		return arguments_;
	}
	/** @brief The weights every `WeightedSum` indexes into. */
	[[nodiscard]] std::span<const Neuron> weights() const noexcept { return weights_; }

private:
	std::vector<Instruction> instructions_;
	std::vector<std::uint32_t> arguments_;
	std::vector<Neuron> weights_;
	std::uint32_t neuronCount_ = 0;
};

} // namespace Neural
} // namespace Util
} // namespace Euph

#endif // EUPHNEURONPROGRAM_HPP
