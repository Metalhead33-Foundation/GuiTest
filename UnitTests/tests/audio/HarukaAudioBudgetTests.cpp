#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Asset/EuphAssetRuntime.hpp>
#include <Haruka/IO/HrAudioBudget.hpp>
#include <Haruka/IO/HrkRingBufferedStreamer.hpp>
#include <Haruka/IO/HrkSoundBuffer.hpp>
#include <Haruka/Core/HrkMixer.hpp>
#include <Haruka/Core/HrkMatrixPanner.hpp>
#include <Haruka/Core/HrkAmbisonicPanner.hpp>
#include <Haruka/FX/HrkReverb.hpp>
#include <Haruka/FX/HrkImpulseResponse.hpp>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace {

using Euph::Asset::BudgetKind;
using Euph::Asset::ResidencyManager;
using Euph::Asset::ResourceKind;
using Euph::Asset::ResourceRegistry;

class BudgetStreamer final : public Hrk::RingBufferedStreamer {
public:
	BudgetStreamer(Hrk::FrameCount capacity, Hrk::AudioMemoryBudget* budget)
		: Hrk::RingBufferedStreamer(capacity, budget) {
		getState().setPlayStatus(Hrk::PlayStatus::PLAYING);
	}

protected:
	void resolveOutputFormat(Hrk::Output& output, Hrk::ChannelCount& channels,
		Hrk::SampleRate& sampleRate) override {
		channels = Hrk::ChannelCount(2);
		sampleRate = Hrk::SampleRate(48000);
		output.samplerate = sampleRate;
	}

	Hrk::FrameCount decodeFrames(float* destination, Hrk::FrameCount frames,
		Hrk::ChannelCount channels, Hrk::SampleRate) override {
		for (std::uintptr_t frame = 0; frame < frames.var; ++frame) {
			for (std::uintptr_t channel = 0; channel < channels.var; ++channel) {
				destination[frame * channels.var + channel] = 0.25f;
			}
		}
		return frames;
	}

	bool seekDecoder(Hrk::FrameIndex, Hrk::ChannelCount, Hrk::SampleRate) override { return true; }
	bool rewindDecoder(Hrk::ChannelCount, Hrk::SampleRate) override { return true; }
};

} // namespace

TEST_CASE("AudioMemoryBudget accounts reservations and shared CPU usage",
		"[audio][budget]")
{
	ResourceRegistry registry;
	ResidencyManager residency(registry);
	Hrk::AudioMemoryBudget budget(registry, residency);
	budget.setBudgets(1000u, 1000u);
	CHECK(budget.budget(BudgetKind::CpuBytes) == 1000u);
	CHECK(budget.budget(BudgetKind::AudioBytes) == 1000u);
	CHECK(budget.withinBudgets());

	auto first = budget.reserve(400u, "sound-buffer");
	REQUIRE(first != nullptr);
	CHECK(first->valid());
	CHECK(first->bytes() == 400u);
	CHECK(budget.cpuUsage() == 400u);
	CHECK(budget.audioUsage() == 400u);
	CHECK(budget.withinBudgets());

	auto second = budget.reserve(500u, "stream-ring");
	REQUIRE(second != nullptr);
	CHECK(budget.cpuUsage() == 900u);
	CHECK(budget.audioUsage() == 900u);
	CHECK_FALSE(budget.reserve(200u));

	// `update` is atomic: an over-budget growth leaves the old cost in place.
	CHECK_FALSE(first->update(600u));
	CHECK(first->bytes() == 400u);
	CHECK(budget.audioUsage() == 900u);
	CHECK(first->update(500u));
	CHECK(budget.audioUsage() == 1000u);
	CHECK(budget.cpuUsage() == 1000u);
	CHECK(budget.withinBudgets());
	first->release();
	CHECK_FALSE(first->valid());
	CHECK(budget.audioUsage() == 500u);
	second.reset();
	CHECK(budget.audioUsage() == 0u);
	CHECK(budget.cpuUsage() == 0u);

	// Audio shares the CPU bucket with non-audio entries in the same Euphemy registry.
	const Euph::Asset::AssetId nonAudio = 4242u;
	registry.create(ResourceKind::Blob, nonAudio);
	registry.setCost(nonAudio, BudgetKind::CpuBytes, 700u);
	CHECK(budget.cpuUsage() == 700u);
	CHECK_FALSE(budget.reserve(400u));
	auto third = budget.reserve(300u);
	REQUIRE(third != nullptr);
	CHECK(budget.cpuUsage() == 1000u);
}

TEST_CASE("Sound buffers reserve sample bytes and return them with the last handle",
		"[audio][buffer][budget]")
{
	ResourceRegistry registry;
	ResidencyManager residency(registry);
	Hrk::AudioMemoryBudget budget(registry, residency);
	budget.setBudgets(1024u, 1024u);
	const std::vector<float> frames(16u, 0.5f);
	Hrk::SoundBufferHandle buffer = Hrk::makeSoundBuffer(frames.data(),
		Hrk::FrameCount(8u), Hrk::ChannelCount(2u), Hrk::SampleRate(44100u),
		Hrk::InterleavingType::INTERLEAVED, &budget);
	REQUIRE(buffer.valid());
	const std::uint64_t slabBytes = budget.audioUsage();
	CHECK(slabBytes > 64u);
	CHECK(budget.cpuUsage() == slabBytes);
	Hrk::SoundBufferHandle copy = buffer;
	buffer = Hrk::SoundBufferHandle();
	CHECK(budget.audioUsage() == slabBytes);
	copy = Hrk::SoundBufferHandle();
	CHECK(budget.audioUsage() == 0u);

	budget.setBudgets(32u, 32u);
	CHECK_FALSE(Hrk::makeSoundBuffer(frames.data(), Hrk::FrameCount(8u),
		Hrk::ChannelCount(2u), Hrk::SampleRate(44100u),
		Hrk::InterleavingType::INTERLEAVED, &budget).valid());
	CHECK(budget.withinBudgets());
}

TEST_CASE("Streamer ring buffers track configure and resize against the budget",
		"[audio][budget][ringbuffer]")
{
	ResourceRegistry registry;
	ResidencyManager residency(registry);
	Hrk::AudioMemoryBudget budget(registry, residency);
	budget.setBudgets(384u, 384u);
	{
		BudgetStreamer streamer(Hrk::FrameCount(8u), &budget);
		// The constructor allocates one channel's worth before the stream format is known.
		CHECK(budget.audioUsage() == 32u);
		std::vector<float> output(16u, 0.0f);
		Hrk::Output packet { output.data(), Hrk::FrameCount(4u), Hrk::SampleRate(0),
			Hrk::ChannelCount(2u), Hrk::InterleavingType::INTERLEAVED };
		CHECK(streamer.outputTo(packet) == Hrk::FrameCount(4u));
		CHECK(budget.audioUsage() == 64u);

		streamer.setRingBufferFrameCapacity(Hrk::FrameCount(32u));
		CHECK(budget.audioUsage() == 256u);
		CHECK(streamer.getRingBufferFrameCapacity() == Hrk::FrameCount(32u));
		CHECK_THROWS_AS(streamer.setRingBufferFrameCapacity(Hrk::FrameCount(64u)),
			std::bad_alloc);
		CHECK(budget.audioUsage() == 256u);
		CHECK(streamer.getRingBufferFrameCapacity() == Hrk::FrameCount(32u));
	}
	CHECK(budget.audioUsage() == 0u);
	CHECK(budget.cpuUsage() == 0u);

	budget.setBudgets(16u, 16u);
	CHECK_THROWS_AS(BudgetStreamer(Hrk::FrameCount(8u), &budget), std::bad_alloc);
}

TEST_CASE("Mixers, panners, effects and impulse responses allocate through the budget",
		"[audio][budget][alloc]")
{
	ResourceRegistry registry;
	ResidencyManager residency(registry);
	Hrk::AudioMemoryBudget budget(registry, residency);
	budget.setBudgets(8u << 20, 8u << 20);
	std::uint64_t allocated = 0u;
	{
		Hrk::Mixer mixer(Hrk::ChannelCount(2), Hrk::InterleavingType::INTERLEAVED,
			Hrk::SampleRate(48000), Hrk::FrameCount(64), &budget);
		Hrk::MatrixPanner panner(Hrk::ChannelCount(2), Hrk::ChannelCount(2),
			Hrk::InterleavingType::INTERLEAVED, Hrk::FrameCount(64), &budget);
		Hrk::AmbisonicPanner ambisonic(Hrk::InterleavingType::INTERLEAVED,
			Hrk::FrameCount(64), &budget);
		Hrk::FX::Reverb reverb(Hrk::ChannelCount(2), Hrk::SampleRate(48000),
			Hrk::FX::ReverbPreset::Room, &budget);
		Hrk::ImpulseResponse impulse(Hrk::FrameCount(256), Hrk::SampleRate(48000), &budget);
		allocated = budget.audioUsage();
		CHECK(allocated > 0u);
		CHECK(budget.cpuUsage() == allocated);
		CHECK(budget.withinBudgets());
		(void)mixer;
		(void)panner;
		(void)ambisonic;
		(void)reverb;
		(void)impulse;
	}
	CHECK(budget.audioUsage() == 0u);
	CHECK(budget.cpuUsage() == 0u);
}
