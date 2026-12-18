/**
 * @file HarukaEffectsAndSpatialTests.cpp
 * @brief Tests for Haruka's filter, echo, reverb, effect-slot, advanced spatial and umbrella APIs.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Haruka/Haruka.hpp>
#include <algorithm>
#include <cmath>
#include <complex>
#include <memory_resource>
#include <numbers>
#include <vector>

namespace {

using namespace Hrk;

/** @brief Source that fills every requested frame with a constant value. */
class ConstantPlayable final : public Playable {
public:
	explicit ConstantPlayable(float constant) : constant(constant) {}
	FrameCount outputTo(Output& output) override
	{
		if (!output.dst || !output.frameCount.var) return FrameCount(0);
		const uintptr_t count = uintptr_t(framesToSamples(output.frameCount, output.channels).var);
		std::fill_n(output.dst, count, constant);
		return output.frameCount;
	}
private:
	float constant;
};

/** @brief Effect that multiplies every sample by a fixed scale. */
class ScaleEffect final : public Effect {
public:
	explicit ScaleEffect(float scale) : scale(scale) {}
	void process(const ModificationStream& stream) override
	{
		if (!stream.dst) return;
		const float* const source = stream.src ? stream.src : stream.dst;
		const uintptr_t count = uintptr_t(framesToSamples(stream.frameCount, stream.channels).var);
		for (uintptr_t i = 0; i < count; ++i) stream.dst[i] = source[i] * scale;
	}
	InterleavingType getRequiredInterleaving() const override { return InterleavingType::DONT_CARE; }
private:
	float scale;
};

/** @brief Magnitude response of a normalised biquad at @p frequency. */
double magnitudeAt(const FX::BiquadCoefficients& c, double sampleRate, double frequency)
{
	const double w = 2.0 * std::numbers::pi * frequency / sampleRate;
	const std::complex<double> z1 = std::polar(1.0, -w);
	const std::complex<double> z2 = z1 * z1;
	const std::complex<double> numerator = double(c.b0) + double(c.b1) * z1 + double(c.b2) * z2;
	const std::complex<double> denominator = 1.0 + double(c.a1) * z1 + double(c.a2) * z2;
	return std::abs(numerator / denominator);
}

/** @brief Builds a planar modification stream. */
ModificationStream makePlanarStream(float* destination, FrameCount frames, ChannelCount channels,
	SampleRate sampleRate, const float* source = nullptr)
{
	ModificationStream stream;
	stream.src = source ? source : destination;
	stream.dst = destination;
	stream.frameCount = frames;
	stream.samplerate = sampleRate;
	stream.channels = channels;
	stream.interleaving = InterleavingType::SEPARATE_CHANNELS;
	return stream;
}

} // namespace

TEST_CASE("The Haruka umbrella header exposes the complete public surface", "[haruka][audio]")
{
	FX::BiquadCoefficients coefficients = FX::makeBiquad(FX::BiquadType::Lowpass,
		SampleRate(48000), SampleRate(1000));
	CHECK(std::isfinite(coefficients.b0));
	CHECK(std::isfinite(coefficients.a2));
	AudioScene scene;
	CHECK(scene.voiceCount() == 0u);
	CHECK(scene.speedOfSound() == Catch::Approx(343.3f));
}

TEST_CASE("Biquad filter designs the expected frequency responses", "[haruka][audio][filter]")
{
	const double rate = 48000.0;
	const double cutoff = 1000.0;
	const FX::BiquadCoefficients lowpass = FX::makeBiquad(FX::BiquadType::Lowpass,
		SampleRate(48000), SampleRate(1000), 0.70710678f);
	CHECK(magnitudeAt(lowpass, rate, 10.0) == Catch::Approx(1.0).margin(0.02));
	CHECK(magnitudeAt(lowpass, rate, 10000.0) < 0.05);

	const FX::BiquadCoefficients highpass = FX::makeBiquad(FX::BiquadType::Highpass,
		SampleRate(48000), SampleRate(1000), 0.70710678f);
	CHECK(magnitudeAt(highpass, rate, 10.0) < 0.05);
	CHECK(magnitudeAt(highpass, rate, 10000.0) == Catch::Approx(1.0).margin(0.05));

	const FX::BiquadCoefficients bandpass = FX::makeBiquad(FX::BiquadType::Bandpass,
		SampleRate(48000), SampleRate(1000), 2.0f);
	CHECK(magnitudeAt(bandpass, rate, cutoff) == Catch::Approx(1.0).margin(0.05));
	CHECK(magnitudeAt(bandpass, rate, 100.0) < 0.2);

	const FX::BiquadCoefficients notch = FX::makeBiquad(FX::BiquadType::Bandreject,
		SampleRate(48000), SampleRate(1000), 0.70710678f);
	CHECK(magnitudeAt(notch, rate, cutoff) < 0.05);
	CHECK(magnitudeAt(notch, rate, 10.0) == Catch::Approx(1.0).margin(0.02));

	const FX::BiquadCoefficients allpass = FX::makeBiquad(FX::BiquadType::Allpass,
		SampleRate(48000), SampleRate(1000), 0.70710678f);
	CHECK(magnitudeAt(allpass, rate, 100.0) == Catch::Approx(1.0).margin(0.02));
	CHECK(magnitudeAt(allpass, rate, cutoff) == Catch::Approx(1.0).margin(0.02));

	const FX::BiquadCoefficients peak = FX::makeBiquad(FX::BiquadType::Peak,
		SampleRate(48000), SampleRate(1000), 1.0f, 6.0f);
	CHECK(magnitudeAt(peak, rate, cutoff) == Catch::Approx(std::pow(10.0, 6.0 / 20.0)).margin(0.1));

	const FX::BiquadCoefficients lowShelf = FX::makeBiquad(FX::BiquadType::LowShelf,
		SampleRate(48000), SampleRate(200), 0.70710678f, 6.0f);
	CHECK(magnitudeAt(lowShelf, rate, 20.0) > magnitudeAt(lowShelf, rate, 10000.0));

	const FX::BiquadCoefficients highShelf = FX::makeBiquad(FX::BiquadType::HighShelf,
		SampleRate(48000), SampleRate(4000), 0.70710678f, -6.0f);
	CHECK(magnitudeAt(highShelf, rate, 10000.0) < magnitudeAt(highShelf, rate, 50.0));

	const FX::BiquadCoefficients identity = FX::makeBiquad(FX::BiquadType::Lowpass,
		SampleRate(0), SampleRate(1000));
	CHECK(identity.b0 == 1.0f);
	CHECK(identity.b1 == 0.0f);
	CHECK(identity.a2 == 0.0f);
}

TEST_CASE("BiquadFilter processes planar channels independently and validates layout",
	"[haruka][audio][filter]")
{
	FX::BiquadFilter filter(ChannelCount(2), SampleRate(1000), FX::BiquadType::Lowpass,
		SampleRate(100));
	const FrameCount frames(8);
	std::vector<float> block(16, 0.0f);
	// Left is a unit impulse, right a constant; both channels must have their own state.
	block[0] = 1.0f;
	for (uintptr_t frame = 0; frame < 8; ++frame) block[8 + frame] = 1.0f;
	ModificationStream stream = makePlanarStream(block.data(), frames, ChannelCount(2), SampleRate(1000));
	CHECK_NOTHROW(filter.process(stream));
	for (float sample : block) CHECK(std::isfinite(sample));
	CHECK(block[8] != 0.0f);
	CHECK(std::abs(block[9]) > std::abs(block[8]));

	filter.reset();
	std::vector<float> repeated(16, 0.0f);
	repeated[0] = 1.0f;
	for (uintptr_t frame = 0; frame < 8; ++frame) repeated[8 + frame] = 1.0f;
	ModificationStream repeatedStream = makePlanarStream(repeated.data(), frames,
		ChannelCount(2), SampleRate(1000));
	CHECK_NOTHROW(filter.process(repeatedStream));
	for (std::size_t i = 0; i < block.size(); ++i) {
		CHECK(repeated[i] == Catch::Approx(block[i]).margin(1e-6f));
	}

	ModificationStream wrongChannels = stream;
	wrongChannels.channels = ChannelCount(1);
	CHECK_THROWS_AS(filter.process(wrongChannels), ChannelCountMismatchError);
	ModificationStream wrongRate = stream;
	wrongRate.samplerate = SampleRate(48000);
	CHECK_THROWS_AS(filter.process(wrongRate), SamplerateMismatchError);
	ModificationStream wrongInterleaving = stream;
	wrongInterleaving.interleaving = InterleavingType::INTERLEAVED;
	CHECK_THROWS_AS(filter.process(wrongInterleaving), InterleavingMismatchError);
}

TEST_CASE("Echo repeats an impulse through its feedback path", "[haruka][audio][echo]")
{
	FX::Echo echo(ChannelCount(1), SampleRate(1000), 1.0f);
	echo.setDelaySeconds(0.01f);
	echo.setFeedback(0.5f);
	echo.setDamping(0.0f);
	std::vector<float> block(64, 0.0f);
	block[0] = 1.0f;
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(64), ChannelCount(1),
		SampleRate(1000));
	CHECK_NOTHROW(echo.process(stream));
	CHECK(block[10] == Catch::Approx(1.0f).margin(1e-4f));
	CHECK(block[20] == Catch::Approx(0.5f).margin(1e-4f));
	CHECK(block[30] == Catch::Approx(0.25f).margin(1e-4f));
	CHECK(block[0] == Catch::Approx(0.0f));
	for (float sample : block) CHECK(std::isfinite(sample));

	echo.setFeedback(0.0f);
	echo.reset();
	std::vector<float> second(64, 0.0f);
	second[0] = 1.0f;
	ModificationStream secondStream = makePlanarStream(second.data(), FrameCount(64),
		ChannelCount(1), SampleRate(1000));
	CHECK_NOTHROW(echo.process(secondStream));
	CHECK(second[10] == Catch::Approx(1.0f).margin(1e-4f));
	CHECK(second[20] == Catch::Approx(0.0f).margin(1e-4f));

	ModificationStream wrongChannels = stream;
	wrongChannels.channels = ChannelCount(2);
	CHECK_THROWS_AS(echo.process(wrongChannels), ChannelCountMismatchError);
}


TEST_CASE("Reverb impulse presets synthesize deterministic decaying responses",
	"[haruka][audio][reverb]")
{
	const auto room = FX::createReverbImpulseResponse(SampleRate(1000), FX::ReverbPreset::Room,
		ChannelCount(1), 123u);
	REQUIRE(room != nullptr);
	CHECK(room->getChannelCount() == ChannelCount(1));
	CHECK(room->getSampleRate() == SampleRate(1000));
	REQUIRE(room->getFrameCount().var > 1000u);
	const auto same = FX::createReverbImpulseResponse(SampleRate(1000), FX::ReverbPreset::Room,
		ChannelCount(1), 123u);
	REQUIRE(same != nullptr);
	for (std::size_t i = 0; i < room->getFrameCount().var; ++i) {
		CHECK(room->getChannel(ChannelIndex(0))[i] == Catch::Approx(same->getChannel(ChannelIndex(0))[i]));
	}
	const auto stereo = FX::createReverbImpulseResponse(SampleRate(1000), FX::ReverbPreset::Hall,
		ChannelCount(2), 123u);
	REQUIRE(stereo != nullptr);
	REQUIRE(stereo->getChannelCount() == ChannelCount(2));
	bool differs = false;
	for (std::size_t i = 0; i < stereo->getFrameCount().var; ++i) {
		if (stereo->getChannel(ChannelIndex(0))[i] != stereo->getChannel(ChannelIndex(1))[i]) {
			differs = true;
			break;
		}
	}
	CHECK(differs);
	CHECK(FX::createReverbImpulseResponse(SampleRate(0), FX::ReverbPreset::Room) == nullptr);
	CHECK(FX::createReverbImpulseResponse(SampleRate(1000), FX::ReverbPreset::Room,
		ChannelCount(0)) == nullptr);

	FX::Convolver convolver(ChannelCount(1), SampleCount(64));
	REQUIRE(convolver.setImpulseResponse(ChannelIndex(0), room));
	REQUIRE(convolver.isReady());
	std::vector<float> block(2048, 0.0f);
	block[0] = 1.0f;
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(2048), ChannelCount(1),
		SampleRate(1000));
	CHECK_NOTHROW(convolver.process(stream));
	float energy = 0.0f;
	for (float sample : block) energy += std::abs(sample);
	CHECK(energy > 0.0f);
}

TEST_CASE("Algorithmic Reverb produces a decaying wet tail and honours reset and gain",
	"[haruka][audio][reverb]")
{
	FX::Reverb reverb(ChannelCount(1), SampleRate(1000), FX::ReverbPreset::Room);
	std::vector<float> block(2000, 0.0f);
	block[0] = 1.0f;
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(2000), ChannelCount(1),
		SampleRate(1000));
	CHECK_NOTHROW(reverb.process(stream));
	float tail = 0.0f;
	for (std::size_t i = 50; i < block.size(); ++i) {
		CHECK(std::isfinite(block[i]));
		tail += std::abs(block[i]);
	}
	CHECK(tail > 0.0f);

	reverb.reset();
	std::vector<float> silence(512, 0.0f);
	ModificationStream silentStream = makePlanarStream(silence.data(), FrameCount(512),
		ChannelCount(1), SampleRate(1000));
	CHECK_NOTHROW(reverb.process(silentStream));
	for (float sample : silence) CHECK(sample == Catch::Approx(0.0f).margin(1e-7f));

	FX::ReverbParameters parameters = reverb.getParameters();
	parameters.gain = 0.0f;
	reverb.setParameters(parameters);
	std::vector<float> muted(512, 0.0f);
	muted[0] = 1.0f;
	ModificationStream mutedStream = makePlanarStream(muted.data(), FrameCount(512),
		ChannelCount(1), SampleRate(1000));
	CHECK_NOTHROW(reverb.process(mutedStream));
	for (float sample : muted) CHECK(sample == Catch::Approx(0.0f).margin(1e-7f));

	CHECK(FX::reverbPresetParameters(FX::ReverbPreset::Cathedral).decaySeconds
		> FX::reverbPresetParameters(FX::ReverbPreset::SmallRoom).decaySeconds);
	reverb.applyPreset(FX::ReverbPreset::Plate);
	CHECK(reverb.getParameters().decaySeconds
		== Catch::Approx(FX::reverbPresetParameters(FX::ReverbPreset::Plate).decaySeconds));

	ModificationStream wrongChannels = stream;
	wrongChannels.channels = ChannelCount(2);
	CHECK_THROWS_AS(reverb.process(wrongChannels), ChannelCountMismatchError);
}


TEST_CASE("EffectSlot applies manual makeup gain and ramps wet changes", "[haruka][audio][slot]")
{
	{
		ConstantPlayable source(0.5f);
		EffectSlot slot(ChannelCount(1), SampleRate(1000), FrameCount(4));
		slot.setPlayable(&source);
		ScaleEffect scale(0.5f);
		slot.addEffect(&scale, 1.0f, 2.0f);
		std::vector<float> output(4, 0.0f);
		Output packet { output.data(), FrameCount(4), SampleRate(1000), ChannelCount(1),
			InterleavingType::INTERLEAVED };
		REQUIRE(slot.outputTo(packet).var == 4u);
		for (float sample : output) CHECK(sample == Catch::Approx(0.5f).margin(1e-5f));
	}
	{
		ConstantPlayable source(1.0f);
		EffectSlot slot(ChannelCount(1), SampleRate(1000), FrameCount(5));
		slot.setPlayable(&source);
		ScaleEffect mute(0.0f);
		slot.addEffect(&mute, 1.0f);
		auto pull = [&slot](std::vector<float>& output) {
			Output packet { output.data(), FrameCount(output.size()), SampleRate(1000),
				ChannelCount(1), InterleavingType::INTERLEAVED };
			REQUIRE(slot.outputTo(packet).var == output.size());
		};
		std::vector<float> output(5, 0.0f);
		pull(output);
		for (float sample : output) CHECK(sample == Catch::Approx(0.0f).margin(1e-6f));
		REQUIRE(slot.setWet(0, 0.0f, 0.01f));
		pull(output);
		CHECK(output[0] == Catch::Approx(0.0f).margin(1e-5f));
		CHECK(output[1] == Catch::Approx(0.1f).margin(1e-5f));
		CHECK(output[2] == Catch::Approx(0.2f).margin(1e-5f));
		CHECK(output[3] == Catch::Approx(0.3f).margin(1e-5f));
		CHECK(output[4] == Catch::Approx(0.4f).margin(1e-5f));
		pull(output);
		CHECK(output[0] == Catch::Approx(0.5f).margin(1e-5f));
		CHECK(output[4] == Catch::Approx(0.9f).margin(1e-5f));
		pull(output);
		for (float sample : output) CHECK(sample == Catch::Approx(1.0f).margin(1e-5f));
	}
	{
		ConstantPlayable source(1.0f);
		EffectSlot slot(ChannelCount(1), SampleRate(1000), FrameCount(16));
		slot.setPlayable(&source);
		ScaleEffect quarter(0.25f);
		slot.addEffect(&quarter, 1.0f, 1.0f, true);
		std::vector<float> output(16, 0.0f);
		for (int block = 0; block < 200; ++block) {
			Output packet { output.data(), FrameCount(16), SampleRate(1000), ChannelCount(1),
				InterleavingType::INTERLEAVED };
			REQUIRE(slot.outputTo(packet).var == 16u);
		}
		CHECK(slot.getEffect(0).automaticMakeupGain > 3.9f);
		CHECK(output.back() == Catch::Approx(1.0f).margin(0.01f));
	}
	{
		EffectSlot slot(ChannelCount(1), SampleRate(1000), FrameCount(4));
		CHECK_FALSE(slot.setMakeupGain(0, 2.0f));
		CHECK_FALSE(slot.setAutomaticMakeup(0, true));
		CHECK_FALSE(slot.setWet(0, 0.5f));
	}
}


TEST_CASE("Doppler shift follows source and listener velocities", "[haruka][audio][spatial]")
{
	const glm::vec3 listener { 0.0f };
	const glm::vec3 source { 10.0f, 0.0f, 0.0f };
	const float speed = 343.3f;
	const DopplerResult stationary = computeDopplerShift(source, glm::vec3 { 0.0f }, listener,
		glm::vec3 { 0.0f });
	CHECK(stationary.pitch == Catch::Approx(1.0f));
	const DopplerResult approaching = computeDopplerShift(source, glm::vec3 { -10.0f, 0.0f, 0.0f },
		listener, glm::vec3 { 0.0f });
	CHECK(approaching.pitch == Catch::Approx(speed / (speed - 10.0f)).margin(1e-4f));
	CHECK(approaching.sourceSpeed == Catch::Approx(10.0f));
	const DopplerResult receding = computeDopplerShift(source, glm::vec3 { 10.0f, 0.0f, 0.0f },
		listener, glm::vec3 { 0.0f });
	CHECK(receding.pitch == Catch::Approx(speed / (speed + 10.0f)).margin(1e-4f));
	const DopplerResult listenerApproaching = computeDopplerShift(source, glm::vec3 { 0.0f },
		listener, glm::vec3 { 10.0f, 0.0f, 0.0f });
	CHECK(listenerApproaching.pitch == Catch::Approx((speed + 10.0f) / speed).margin(1e-4f));
	const DopplerResult disabled = computeDopplerShift(source, glm::vec3 { -10.0f, 0.0f, 0.0f },
		listener, glm::vec3 { 0.0f }, DopplerConfig { speed, 0.0f });
	CHECK(disabled.pitch == Catch::Approx(1.0f));
	const DopplerResult degenerate = computeDopplerShift(listener, glm::vec3 { -10.0f, 0.0f, 0.0f },
		listener, glm::vec3 { 0.0f });
	CHECK(degenerate.pitch == Catch::Approx(1.0f));
}

TEST_CASE("AudioScene supports distance models, cones, Doppler and velocity integration",
	"[haruka][audio][spatial]")
{
	using namespace Hrk;
	AudioScene scene;
	ListenerPose pose;
	pose.position = glm::vec3 { 0.0f };
	scene.setListener(pose);

	VoiceParameters inverse;
	inverse.distanceModel = DistanceModel::InverseClamped;
	inverse.referenceDistance = 1.0f;
	inverse.maxDistance = 100.0f;
	inverse.rolloffFactor = 1.0f;
	const std::uint64_t inverseSerial = scene.playActorVoice(1u, 1u, glm::vec3 { 5.0f, 0.0f, 0.0f }, inverse);
	CHECK(scene.gainOf(inverseSerial) == Catch::Approx(0.2f));

	VoiceParameters linear;
	linear.distanceModel = DistanceModel::LinearClamped;
	linear.referenceDistance = 1.0f;
	linear.maxDistance = 11.0f;
	linear.rolloffFactor = 1.0f;
	const std::uint64_t linearSerial = scene.playActorVoice(2u, 1u, glm::vec3 { 5.0f, 0.0f, 0.0f }, linear);
	CHECK(scene.gainOf(linearSerial) == Catch::Approx(0.6f));

	VoiceParameters exponent;
	exponent.distanceModel = DistanceModel::Exponent;
	exponent.referenceDistance = 1.0f;
	exponent.rolloffFactor = 1.0f;
	const std::uint64_t exponentSerial = scene.playActorVoice(3u, 1u, glm::vec3 { 2.0f, 0.0f, 0.0f }, exponent);
	CHECK(scene.gainOf(exponentSerial) == Catch::Approx(0.5f));

	CHECK(distanceGain(5.0f, VoiceParameters {}) == Catch::Approx(0.5f));

	VoiceParameters cone = inverse;
	cone.distanceModel = DistanceModel::None;
	cone.direction = glm::vec3 { 1.0f, 0.0f, 0.0f };
	cone.coneInnerAngle = 60.0f;
	cone.coneOuterAngle = 120.0f;
	cone.coneOuterGain = 0.1f;
	const std::uint64_t coneSerial = scene.playActorVoice(4u, 1u, glm::vec3 { 0.0f }, cone);
	pose.position = glm::vec3 { 10.0f, 0.0f, 0.0f };
	scene.setListener(pose);
	CHECK(scene.coneGainOf(coneSerial) == Catch::Approx(1.0f));
	pose.position = glm::vec3 { 10.0f, 10.0f, 0.0f };
	scene.setListener(pose);
	CHECK(scene.coneGainOf(coneSerial) == Catch::Approx(0.55f).margin(0.01f));
	pose.position = glm::vec3 { -10.0f, 0.0f, 0.0f };
	scene.setListener(pose);
	CHECK(scene.coneGainOf(coneSerial) == Catch::Approx(0.1f));

	AudioScene dopplerScene;
	ListenerPose listener;
	listener.position = glm::vec3 { 0.0f };
	dopplerScene.setListener(listener);
	VoiceParameters moving;
	moving.distanceModel = DistanceModel::None;
	moving.pitch = 1.5f;
	const std::uint64_t movingSerial = dopplerScene.playActorVoice(5u, 1u,
		glm::vec3 { 10.0f, 0.0f, 0.0f }, glm::vec3 { -10.0f, 0.0f, 0.0f }, moving);
	CHECK(dopplerScene.dopplerPitchOf(movingSerial) == Catch::Approx(343.3f / (343.3f - 10.0f)).margin(1e-4f));
	CHECK(dopplerScene.pitchOf(movingSerial) == Catch::Approx(1.5f * 343.3f / (343.3f - 10.0f)).margin(1e-4f));
	dopplerScene.setDopplerFactor(0.0f);
	CHECK(dopplerScene.dopplerPitchOf(movingSerial) == Catch::Approx(1.0f));
	dopplerScene.setDopplerFactor(1.0f);
	CHECK(dopplerScene.setActorVelocity(5u, glm::vec3 { -20.0f, 0.0f, 0.0f }));
	dopplerScene.advance(2.0f);
	CHECK(dopplerScene.voices().front().position.x == Catch::Approx(-30.0f));
	CHECK(dopplerScene.distanceOf(movingSerial) == Catch::Approx(30.0f));

	ListenerPose movingListener;
	movingListener.velocity = glm::vec3 { 1.5f, 0.0f, 0.0f };
	AudioScene listenerScene;
	listenerScene.setListener(movingListener);
	listenerScene.advance(2.0f);
	CHECK(listenerScene.listener().position.x == Catch::Approx(3.0f));
	CHECK_FALSE(listenerScene.moveActor(99u, glm::vec3 {}));
}


namespace {

/** @brief Minimal HRTF renderer used to pin the BinauralRenderer/BinauralPanner seam. */
class TestBinauralRenderer final : public BinauralRenderer {
public:
	bool configure(SampleRate rate, ChannelCount channels, FrameCount frames) override
	{
		sampleRate = rate;
		inputChannels = channels;
		maxBlockFrames = frames;
		return acceptConfiguration;
	}
	void reset() override { ++resets; }
	FrameCount render(const SpatialRenderRequest& request, const float* input, float* left,
		float* right, FrameCount frames) override
	{
		lastRequest = request;
		++renderCalls;
		for (uintptr_t frame = 0; frame < uintptr_t(frames.var); ++frame) {
			const float sample = input[frame * uintptr_t(inputChannels.var)];
			left[frame] = sample * request.source.gain;
			right[frame] = -sample * request.source.gain;
		}
		return frames;
	}
	SampleRate sampleRate { 0 };
	ChannelCount inputChannels { 0 };
	FrameCount maxBlockFrames { 0 };
	SpatialRenderRequest lastRequest;
	int renderCalls = 0;
	int resets = 0;
	bool acceptConfiguration = true;
};

/** @brief Minimal acoustic solver used to pin the GeometricAcoustics seam. */
class TestAcousticSolver final : public GeometricAcoustics {
public:
	AcousticResponse evaluate(const AcousticQuery& query) override
	{
		lastQuery = query;
		++calls;
		AcousticResponse response;
		response.directGain = 0.25f;
		response.directLowpassHz = 800.0f;
		response.directHighpassHz = 120.0f;
		response.reverbSend = 0.3f;
		response.reflectionImpulseResponse = reflection;
		return response;
	}
	AcousticQuery lastQuery;
	int calls = 0;
	scImpulseResponse reflection;
};

} // namespace

TEST_CASE("BinauralPanner renders through a host-supplied BinauralRenderer seam",
	"[haruka][audio][spatial]")
{
	AudioScene scene;
	ListenerPose listener;
	listener.position = glm::vec3 { 0.0f };
	scene.setListener(listener);
	VoiceParameters params;
	params.radius = 10.0f;
	const std::uint64_t serial = scene.playActorVoice(7u, 2u, glm::vec3 { 5.0f, 0.0f, 0.0f }, params);
	REQUIRE(serial != 0u);

	TestBinauralRenderer renderer;
	ConstantPlayable source(0.5f);
	BinauralPanner panner(ChannelCount(1), SampleRate(1000), FrameCount(8));
	panner.setPlayable(&source);
	REQUIRE(panner.setRenderer(&renderer));
	CHECK(panner.isRendererReady());
	CHECK(renderer.sampleRate == SampleRate(1000));
	CHECK(renderer.inputChannels == ChannelCount(1));
	CHECK(renderer.maxBlockFrames == FrameCount(8));

	const SpatialRenderRequest request = makeSpatialRenderRequest(scene, serial);
	CHECK(request.listener.position == glm::vec3 { 0.0f });
	CHECK(request.source.actor == 7u);
	CHECK(request.source.sound == 2u);
	CHECK(request.source.gain == Catch::Approx(0.5f));
	CHECK(request.source.dopplerPitch == Catch::Approx(1.0f));
	panner.setRequest(request);
	std::vector<float> interleaved(16, 0.0f);
	Output packet { interleaved.data(), FrameCount(8), SampleRate(1000), ChannelCount(2),
		InterleavingType::INTERLEAVED };
	REQUIRE(panner.outputTo(packet).var == 8u);
	CHECK(renderer.renderCalls == 1);
	CHECK(renderer.lastRequest.source.actor == 7u);
	for (uintptr_t frame = 0; frame < 8; ++frame) {
		CHECK(interleaved[frame * 2] == Catch::Approx(0.25f).margin(1e-5f));
		CHECK(interleaved[frame * 2 + 1] == Catch::Approx(-0.25f).margin(1e-5f));
	}

	std::vector<float> planar(16, 0.0f);
	Output planarPacket { planar.data(), FrameCount(8), SampleRate(1000), ChannelCount(2),
		InterleavingType::SEPARATE_CHANNELS };
	REQUIRE(panner.outputTo(planarPacket).var == 8u);
	for (uintptr_t frame = 0; frame < 8; ++frame) {
		CHECK(planar[frame] == Catch::Approx(0.25f).margin(1e-5f));
		CHECK(planar[8 + frame] == Catch::Approx(-0.25f).margin(1e-5f));
	}
	panner.reset();
	CHECK(renderer.resets == 1);

	Output wrongChannels { interleaved.data(), FrameCount(8), SampleRate(1000), ChannelCount(1),
		InterleavingType::INTERLEAVED };
	CHECK_THROWS_AS(panner.outputTo(wrongChannels), ChannelCountMismatchError);
	Output wrongRate { interleaved.data(), FrameCount(8), SampleRate(48000), ChannelCount(2),
		InterleavingType::INTERLEAVED };
	CHECK_THROWS_AS(panner.outputTo(wrongRate), SamplerateMismatchError);

	renderer.acceptConfiguration = false;
	CHECK_FALSE(panner.setRenderer(&renderer));
	CHECK_FALSE(panner.isRendererReady());
	CHECK(panner.setRenderer(nullptr));
	CHECK_FALSE(panner.isRendererReady());

	AudioScene empty;
	const SpatialRenderRequest missing = makeSpatialRenderRequest(empty, 123u);
	CHECK(missing.source.gain == 0.0f);
}


TEST_CASE("AudioScene exposes the GeometricAcoustics query seam", "[haruka][audio][spatial]")
{
	AudioScene scene;
	ListenerPose listener;
	listener.position = glm::vec3 { 0.0f };
	scene.setListener(listener);
	VoiceParameters params;
	params.radius = 10.0f;
	const std::uint64_t serial = scene.playActorVoice(9u, 4u, glm::vec3 { 5.0f, 0.0f, 0.0f }, params);
	REQUIRE(serial != 0u);

	TestAcousticSolver solver;
	solver.reflection = FX::createDelay(SampleRate(1000), FrameCount(2), 0.5f);
	REQUIRE(solver.reflection != nullptr);
	scene.setAcousticSolver(&solver);
	CHECK(scene.acousticSolver() == &solver);
	const AcousticQuery query = makeAcousticQuery(scene, serial);
	CHECK(query.actor == 9u);
	CHECK(query.sound == 4u);
	CHECK(query.distance == Catch::Approx(5.0f));
	CHECK(query.gain == Catch::Approx(0.5f));
	CHECK(query.listener.position == glm::vec3 { 0.0f });

	const AcousticResponse response = scene.acousticOf(serial);
	CHECK(solver.calls == 1);
	CHECK(solver.lastQuery.actor == 9u);
	CHECK(response.directGain == Catch::Approx(0.25f));
	CHECK(response.directLowpassHz == Catch::Approx(800.0f));
	CHECK(response.directHighpassHz == Catch::Approx(120.0f));
	CHECK(response.reverbSend == Catch::Approx(0.3f));
	CHECK(response.reflectionImpulseResponse == solver.reflection);

	const AcousticResponse missing = scene.acousticOf(999u);
	CHECK(solver.calls == 1);
	CHECK(missing.directGain == Catch::Approx(1.0f));
	CHECK(missing.directLowpassHz == Catch::Approx(0.0f));

	AudioScene noSolver;
	CHECK(noSolver.acousticSolver() == nullptr);
	const std::uint64_t other = noSolver.playActorVoice(1u, 1u, glm::vec3 { 1.0f, 0.0f, 0.0f });
	CHECK(noSolver.acousticOf(other).directGain == Catch::Approx(1.0f));
	NullGeometricAcoustics nullSolver;
	CHECK(nullSolver.evaluate(makeAcousticQuery(scene, serial)).directGain == Catch::Approx(1.0f));
	CHECK(makeAcousticQuery(noSolver, 999u).gain == Catch::Approx(0.0f));

	scene.setAcousticSolver(nullptr);
	CHECK(scene.acousticSolver() == nullptr);
	CHECK(scene.acousticOf(serial).directGain == Catch::Approx(1.0f));
}

