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
#include <cctype>
#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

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
	// Reconnection policy is observable and adjustable even when there is no stream.
	CHECK(device.autoReconnect());
	device.setAutoReconnect(false);
	CHECK_FALSE(device.autoReconnect());
	device.setAutoReconnect(true);
	CHECK(device.autoReconnect());
	CHECK(device.stallTimeoutMilliseconds() == 1500u);
	device.setStallTimeoutMilliseconds(10u);
	CHECK(device.stallTimeoutMilliseconds() == 50u);
	device.setStallTimeoutMilliseconds(750u);
	CHECK(device.stallTimeoutMilliseconds() == 750u);
	CHECK(device.reconnects() == 0u);
}

TEST_CASE("A named device is used as asked, or refused with a reason", "[haruka][audio]")
{
	// The point of the whole selection path: a caller that names a sink must not be handed a
	// different one. What is pinned here is that the refusal is *reported*, not that a device
	// exists - a CI container has none.
	{
		Hrk::PortAudioDevice device(48000, 2, 512, -1, "no-such-sink-exists");
		CHECK_FALSE(device.isValid());
		CHECK(std::strstr(device.errorMessage(), "no-such-sink-exists") != nullptr);
	}
	{
		// An index beyond the enumeration is a different failure from a silent device, and it
		// names the index so the message can be acted on.
		Hrk::PortAudioDevice device(48000, 2, 512, 999999);
		CHECK_FALSE(device.isValid());
		CHECK(std::strstr(device.errorMessage(), "999999") != nullptr);
		// An explicit reconnect with nothing to reconnect to is a clean refusal.
		CHECK_FALSE(device.reconnect());
		CHECK_FALSE(device.isValid());
		CHECK(device.reconnects() == 0u);
	}
}

TEST_CASE("The device list is well formed, and empty only when there is no PortAudio", "[haruka][audio]")
{
	const std::vector<std::string> names = Hrk::outputDeviceNames();
	if (!Hrk::portAudioAvailable()) {
		CHECK(names.empty());
		return;
	}
	// Every line starts with its index, which is the number `[Audio] iDevice` takes.
	for (const std::string& line : names) {
		REQUIRE_FALSE(line.empty());
		CHECK(std::isdigit(static_cast<unsigned char>(line.front())) != 0);
		// And it carries a host API, because "default" exists under several of them.
		CHECK(line.find('(') != std::string::npos);
	}
}

TEST_CASE("A valid device is one that actually calls back", "[haruka][audio]")
{
	// The regression this pins: `Pa_GetDefaultOutputDevice()` can name an ALSA `default`
	// PCM that opens, starts, returns `paNoError` and reports itself active while never
	// invoking the callback. The application is then silent with nothing to log. The
	// constructor now verifies candidates, so a device that reports itself valid must have
	// produced a callback when started - that is the property, not "the default was opened".
	std::unique_ptr<Hrk::PortAudioDevice> device;
	CHECK_NOTHROW(device = std::make_unique<Hrk::PortAudioDevice>(48000, 2, 512));
	REQUIRE(device != nullptr);
	if (!device->isValid()) {
		// No usable device on this host: the constructor must still have said why.
		CHECK(std::strlen(device->errorMessage()) > 0);
		return;
	}
	// A device that was accepted has an index, a name, and an empty error message.
	CHECK(device->deviceIndex() >= 0);
	CHECK(std::strlen(device->deviceName()) > 0);
	CHECK(std::strlen(device->errorMessage()) == 0);
	// Paused after construction, and the verification left the counter at zero.
	REQUIRE(device->isPaused());

	device->pause(false);
	// One buffer's worth of time plus a wide margin: the callback runs on PortAudio's own
	// thread, so this is a wait for evidence, not a measurement of how fast it is.
	for (int waited = 0; waited < 1000 && device->callbacks() == 0; waited += 10) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	const unsigned long calls = device->callbacks();
	device->pause(true);
	CHECK(calls > 0);
}
