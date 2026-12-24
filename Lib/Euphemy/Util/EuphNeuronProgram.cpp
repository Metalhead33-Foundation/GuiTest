#include <Euphemy/Util/EuphNeuronProgram.hpp>
#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>

namespace Euph {
namespace Util {
namespace Neural {

Neuron fromFuzzy(float membership) noexcept
{
	return std::clamp(membership, 0.0f, 1.0f) * 2.0f - 1.0f;
}

float toFuzzy(Neuron value) noexcept
{
	return std::clamp((value + 1.0f) * 0.5f, 0.0f, 1.0f);
}

Neuron activate(Activation function, Neuron value) noexcept
{
	switch (function) {
		case Activation::Identity:
			return value;
		case Activation::Tanh:
			return std::tanh(value);
		case Activation::Sigmoid:
			return 1.0f / (1.0f + std::exp(-value));
		case Activation::Relu:
			return std::max(value, 0.0f);
		case Activation::Signed:
			return 2.0f / (1.0f + std::exp(-value)) - 1.0f;
	}
	return value;
}

bool isCrisp(Neuron value, Neuron threshold) noexcept
{
	return value >= threshold;
}

std::uint32_t Program::allocateNeuron()
{
	return neuronCount_++;
}

void Program::assign(std::uint32_t target, Neuron value)
{
	Instruction instruction;
	instruction.opcode = NeuronOpcode::Assign;
	instruction.target = target;
	instruction.parameter = value;
	instructions_.push_back(instruction);
}

void Program::weightedSum(std::uint32_t target, std::span<const std::uint32_t> inputs,
						  std::span<const Neuron> weights)
{
	if (inputs.size() != weights.size()) {
		throw std::invalid_argument("Program::weightedSum: one weight per input is required");
	}
	Instruction instruction;
	instruction.opcode = NeuronOpcode::WeightedSum;
	instruction.target = target;
	instruction.firstArgument = static_cast<std::uint32_t>(arguments_.size());
	instruction.argumentCount = static_cast<std::uint32_t>(inputs.size());
	arguments_.insert(arguments_.end(), inputs.begin(), inputs.end());
	this->weights_.insert(this->weights_.end(), weights.begin(), weights.end());
	instructions_.push_back(instruction);
}

void Program::activate(std::uint32_t target, Activation function)
{
	Instruction instruction;
	instruction.opcode = NeuronOpcode::Activate;
	instruction.target = target;
	instruction.firstArgument = target;
	instruction.parameter = static_cast<float>(function);
	instructions_.push_back(instruction);
}

void Program::random(std::uint32_t target, Neuron minimum, Neuron maximum)
{
	Instruction instruction;
	instruction.opcode = NeuronOpcode::Random;
	instruction.target = target;
	instruction.parameter = minimum;
	instruction.parameter2 = maximum;
	instructions_.push_back(instruction);
}

void Program::clamp(std::uint32_t target, Neuron minimum, Neuron maximum)
{
	Instruction instruction;
	instruction.opcode = NeuronOpcode::Clamp;
	instruction.target = target;
	instruction.parameter = minimum;
	instruction.parameter2 = maximum;
	instructions_.push_back(instruction);
}

void Program::execute(std::span<Neuron> state, Elv::Util::Rng& rng) const
{
	if (state.size() < neuronCount_) {
		throw std::invalid_argument("Program::execute: the state buffer is too small");
	}
	std::uniform_real_distribution<float> uniform(0.0f, 1.0f);
	for (const Instruction& instruction : instructions_) {
		switch (instruction.opcode) {
			case NeuronOpcode::Assign:
				state[instruction.target] = instruction.parameter;
				break;
			case NeuronOpcode::WeightedSum: {
				Neuron sum = 0.0f;
				for (std::uint32_t index = 0; index < instruction.argumentCount; ++index) {
					sum += state[arguments_[instruction.firstArgument + index]] *
						   weights_[instruction.firstArgument + index];
				}
				state[instruction.target] = sum;
				break;
			}
			case NeuronOpcode::Activate:
				state[instruction.target] =
					Neural::activate(static_cast<Activation>(instruction.parameter),
							 state[instruction.firstArgument]);
				break;
			case NeuronOpcode::Random: {
				const float unit = uniform(rng);
				state[instruction.target] =
					instruction.parameter + (instruction.parameter2 - instruction.parameter) * unit;
				break;
			}
			case NeuronOpcode::Clamp:
				state[instruction.target] =
					std::clamp(state[instruction.target], instruction.parameter,
							   instruction.parameter2);
				break;
		}
	}
}

std::string Program::validate() const
{
	for (std::size_t index = 0; index < instructions_.size(); ++index) {
		const Instruction& instruction = instructions_[index];
		const std::string prefix = "instruction " + std::to_string(index) + ": ";
		if (instruction.target >= neuronCount_) {
			return prefix + "target is outside the state";
		}
		switch (instruction.opcode) {
			case NeuronOpcode::Assign:
			case NeuronOpcode::Random:
				break;
			case NeuronOpcode::Activate:
				if (instruction.firstArgument >= neuronCount_) {
					return prefix + "source is outside the state";
				}
				if (static_cast<unsigned>(instruction.parameter) >
					static_cast<unsigned>(Activation::Signed)) {
					return prefix + "unknown activation";
				}
				break;
			case NeuronOpcode::Clamp:
				if (instruction.parameter > instruction.parameter2) {
					return prefix + "lower bound exceeds the upper bound";
				}
				break;
			case NeuronOpcode::WeightedSum:
				if (static_cast<std::size_t>(instruction.firstArgument) +
						instruction.argumentCount >
					arguments_.size()) {
					return prefix + "argument slice is outside the table";
				}
				for (std::uint32_t argument = 0; argument < instruction.argumentCount;
					 ++argument) {
					if (arguments_[instruction.firstArgument + argument] >= neuronCount_) {
						return prefix + "an argument is outside the state";
					}
				}
				break;
		}
	}
	return {};
}

} // namespace Neural
} // namespace Util
} // namespace Euph
