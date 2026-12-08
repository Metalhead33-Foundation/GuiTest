/**
 * @file HarukaAudioDeviceTests.cpp
 * @brief Pins the PortAudio device's contract on hosts with *and* without audio.
 *
 * The device is deliberately never asserted to be *valid*: a CI container has no sound
 * card and a developer's machine does, and PortAudio can refuse a device that is already
 * busy. What is pinned instead is the contract that makes both cases usable - construction
 * never throws, an unusable device always explains itself, and the graph API survives on a
 * device that has no stream.
 */
#include <catch2/catch_test_macros.hpp>
#include <Haruka/IO/HrkPortAudioDevice.hpp>
#include <cstring>
#include <memory>

TEST_CASE("PortAudio availability is a stable, process-wide answer", "[haruka][audio]")
{
	// The answer is computed once (PortAudio is initialized on first use), so two calls
	// cannot disagree - a caller may branch on it as often as it likes.
	const bool first = Hrk::portAudioAvailable();
	CHECK(Hrk::portAudioAvailable() == first);
}

TEST_CASE("A PortAudio device never throws, and explains itself when it cannot open", "[haruka][audio]")
{
	std::unique_ptr<Hrk::PortAudioDevice> device;
	CHECK_NOTHROW(device = std::make_unique<Hrk::PortAudioDevice>(48000, 2, 512));
	REQUIRE(device != nullptr);

	// One direction only: a build without PortAudio must never produce a valid device.
	// The other direction is the host's business (a busy sound card fails to open too).
	if (!Hrk::portAudioAvailable()) {
		CHECK_FALSE(device->isValid());
	}
	// Whatever happened, the caller can tell: either there is a stream, or there is a
	// reason. A silent failure here would be a host with no audio and no explanation.
	const bool openedOrExplained = device->isValid() || std::strlen(device->errorMessage()) > 0;
	CHECK(openedOrExplained);

	if (device->isValid()) {
		CHECK(device->getFreq() == 48000);
		CHECK(device->getChannels() == 2);
		CHECK(device->getSamples() == 512);
		// A stream is opened paused: the graph has to be wired before it is pulled from.
		CHECK(device->isPaused());
		CHECK(std::strlen(device->errorMessage()) == 0);
	}
}

TEST_CASE("The graph API survives a device that has no stream", "[haruka][audio]")
{
	Hrk::PortAudioDevice device(44100, 1, 256);

	// A host that runs without audio must not need a branch around any of these.
	CHECK_NOTHROW(device.lock());
	CHECK_NOTHROW(device.unlock());
	CHECK_NOTHROW(device.setPlayable(Hrk::sPlayable {}));
	CHECK(device.getPlayable() == nullptr);
	// Starting and stopping are no-ops on an unusable device; on a usable one they run
	// the callback over an empty graph, which must produce silence rather than trip.
	CHECK_NOTHROW(device.pause(false));
	CHECK_NOTHROW(device.pause(true));
	CHECK(device.isPaused());
}
