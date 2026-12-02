/**
 * @file NeuronProgramTests.cpp
 * @brief The neuron instruction stream: ordering, activations, determinism, validation.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Util/EuphNeuronProgram.hpp>
#include <vector>

using Euph::Util::Neural::Activation;
using Euph::Util::Neural::Neuron;
using Euph::Util::Neural::Program;

TEST_CASE("A constant and a weighted sum run in order", "[neuron]")
{
	Program program;
	const std::uint32_t first = program.allocateNeuron();
	const std::uint32_t second = program.allocateNeuron();
	const std::uint32_t sum = program.allocateNeuron();
	program.assign(first, 2.0f);
	program.assign(second, 3.0f);
	const std::uint32_t inputs[] { first, second };
	const Neuron weights[] { 0.5f, 0.5f };
	program.weightedSum(sum, inputs, weights);
	REQUIRE(program.validate().empty());

	std::vector<Neuron> state(program.neuronCount());
	Elv::Util::Rng rng(1);
	program.execute(state, rng);
	CHECK(state[first] == Catch::Approx(2.0f));
	CHECK(state[second] == Catch::Approx(3.0f));
	CHECK(state[sum] == Catch::Approx(2.5f));
}

TEST_CASE("Activation functions behave at their fixed points", "[neuron]")
{
	using Euph::Util::Neural::activate;
	CHECK(activate(Activation::Identity, 0.25f) == Catch::Approx(0.25f));
	CHECK(activate(Activation::Tanh, 0.0f) == Catch::Approx(0.0f));
	CHECK(activate(Activation::Sigmoid, 0.0f) == Catch::Approx(0.5f));
	CHECK(activate(Activation::Relu, -2.0f) == Catch::Approx(0.0f));
	CHECK(activate(Activation::Signed, 0.0f) == Catch::Approx(0.0f));
	// The signed sigmoid and plain tanh agree in sign and stay inside the range.
	CHECK(activate(Activation::Signed, 5.0f) < 1.0f);
	CHECK(activate(Activation::Signed, -5.0f) > -1.0f);
}

TEST_CASE("Clamping and the fuzzy conversion agree", "[neuron]")
{
	using Euph::Util::Neural::fromFuzzy;
	using Euph::Util::Neural::isCrisp;
	using Euph::Util::Neural::toFuzzy;

	CHECK(fromFuzzy(0.0f) == Catch::Approx(-1.0f));
	CHECK(fromFuzzy(1.0f) == Catch::Approx(1.0f));
	CHECK(toFuzzy(0.0f) == Catch::Approx(0.5f));
	CHECK(toFuzzy(fromFuzzy(0.3f)) == Catch::Approx(0.3f));
	CHECK(isCrisp(0.0f));
	CHECK_FALSE(isCrisp(-0.1f));

	Program program;
	const std::uint32_t neuron = program.allocateNeuron();
	program.assign(neuron, 4.0f);
	program.clamp(neuron, -1.0f, 1.0f);
	std::vector<Neuron> state(program.neuronCount());
	Elv::Util::Rng rng(2);
	program.execute(state, rng);
	CHECK(state[neuron] == Catch::Approx(1.0f));
}

TEST_CASE("A random neuron is deterministic per seed and stays in range", "[neuron]")
{
	const auto run = [](std::uint32_t seed) {
		Program program;
		const std::uint32_t neuron = program.allocateNeuron();
		program.random(neuron, -1.0f, 1.0f);
		std::vector<Neuron> state(program.neuronCount());
		Elv::Util::Rng rng(seed);
		program.execute(state, rng);
		return state[neuron];
	};
	const float first = run(1234);
	const float same = run(1234);
	const float other = run(4321);
	CHECK(first == same);
	CHECK_FALSE(first == other);
	CHECK(first >= -1.0f);
	CHECK(first < 1.0f);
}

TEST_CASE("A malformed program is reported, not executed blindly", "[neuron]")
{
	Program program;
	program.allocateNeuron();
	program.assign(7, 1.0f);
	CHECK_FALSE(program.validate().empty());

	Program mismatched;
	const std::uint32_t target = mismatched.allocateNeuron();
	const std::uint32_t inputs[] { target };
	const Neuron weights[] { 1.0f, 2.0f };
	CHECK_THROWS(mismatched.weightedSum(target, inputs, weights));

	Program small;
	const std::uint32_t only = small.allocateNeuron();
	small.assign(only, 1.0f);
	std::vector<Neuron> tooSmall;
	Elv::Util::Rng rng(3);
	CHECK_THROWS(small.execute(tooSmall, rng));
}
