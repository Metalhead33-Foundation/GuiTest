/**
 * @file ProfilerTests.cpp
 * @brief Unit tests for the Elvavena CPU/frame zone profiler and trace_event exporter.
 */
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <Elvavena/Util/Runtime/ElvProfiler.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <nlohmann/json.hpp>
#include <atomic>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

using Catch::Approx;
using Elv::Util::ProfileCounter;
using Elv::Util::ProfileFrame;
using Elv::Util::Profiler;
using Elv::Util::ProfileSample;
using Elv::Util::ProfileSink;
using Elv::Util::ProfileZone;

struct RecordingSink final : ProfileSink {
	std::atomic<int> begins { 0 };
	std::atomic<int> ends { 0 };
	std::atomic<int> counters { 0 };
	std::atomic<int> frames { 0 };

	void onZoneBegin(std::string_view, std::string_view, std::uint32_t) override { ++begins; }
	void onZoneEnd(const ProfileSample&) override { ++ends; }
	void onCounter(const ProfileCounter&) override { ++counters; }
	void onFrameEnd(const ProfileFrame&) override { ++frames; }
};

} // namespace

TEST_CASE("profiler: disabled profiler is a no-op", "[elvavena][profiler]")
{
	Profiler profiler(4);
	REQUIRE_FALSE(profiler.isEnabled());
	RecordingSink sink;
	profiler.addSink(sink);

	profiler.beginFrameAt(0);
	{
		ProfileZone zone(profiler, "ignored", "cpu");
		profiler.setCounterAt("draws", 12.0, 1000, "count");
		profiler.addCounter("bytes", 512.0, "bytes");
	}
	profiler.endFrameAt(10000);

	REQUIRE(profiler.frameCount() == 0u);
	REQUIRE_FALSE(profiler.latestFrame().has_value());
	REQUIRE(sink.begins.load() == 0);
	REQUIRE(sink.ends.load() == 0);
	REQUIRE(sink.counters.load() == 0);
	REQUIRE(sink.frames.load() == 0);
}

TEST_CASE("profiler: nested ProfileZone depth and frame ring-buffer wrap", "[elvavena][profiler]")
{
	Profiler profiler(3);
	profiler.setEnabled(true);

	profiler.beginFrameAt(1000);
	{
		ProfileZone outer(profiler, "Frame", "cpu");
		{
			ProfileZone middle(profiler, "Cull", "render");
			{
				ProfileZone inner(profiler, "BvhQuery", "math");
			}
		}
	}
	profiler.setCounterAt("draws", 42.0, 5000, "count");
	profiler.addCounter("bytes", 100.0, "B");
	profiler.addCounter("bytes", 50.0, "B");
	profiler.endFrameAt(11000);

	const auto latest = profiler.latestFrame();
	REQUIRE(latest.has_value());
	REQUIRE(latest->frameIndex == 0u);
	REQUIRE(latest->durationNs == 10000);
	REQUIRE(latest->samples.size() == 3u);
	REQUIRE(latest->samples[0].name == "BvhQuery");
	REQUIRE(latest->samples[0].depth == 2u);
	REQUIRE(latest->samples[1].name == "Cull");
	REQUIRE(latest->samples[1].depth == 1u);
	REQUIRE(latest->samples[2].name == "Frame");
	REQUIRE(latest->samples[2].depth == 0u);
	REQUIRE(latest->counters.size() == 3u);
	REQUIRE(latest->counters[2].name == "bytes");
	REQUIRE(latest->counters[2].value == Approx(150.0));

	// Push 4 more frames into capacity-3 ring buffer -> frames 2, 3, 4 survive.
	for (std::int64_t i = 1; i <= 4; ++i) {
		profiler.beginFrameAt(i * 10000);
		profiler.endFrameAt(i * 10000 + 5000);
	}
	const std::vector<ProfileFrame> retained = profiler.frames();
	REQUIRE(profiler.frameCount() == 5u);
	REQUIRE(retained.size() == 3u);
	REQUIRE(retained[0].frameIndex == 2u);
	REQUIRE(retained[1].frameIndex == 3u);
	REQUIRE(retained[2].frameIndex == 4u);

	profiler.clear();
	REQUIRE(profiler.frameCount() == 0u);
	REQUIRE(profiler.frames().empty());
}

TEST_CASE("profiler: sinks receive live events and stop after removal", "[elvavena][profiler]")
{
	Profiler profiler(4);
	profiler.setEnabled(true);
	RecordingSink sink;
	profiler.addSink(sink);

	profiler.beginFrameAt(0);
	{
		ProfileZone zone(profiler, "Work", "cpu");
	}
	profiler.setCounterAt("fps", 60.0, 1000, "Hz");
	profiler.endFrameAt(16666);

	REQUIRE(sink.begins.load() == 1);
	REQUIRE(sink.ends.load() == 1);
	REQUIRE(sink.counters.load() == 1);
	REQUIRE(sink.frames.load() == 1);

	REQUIRE(profiler.removeSink(sink));
	REQUIRE_FALSE(profiler.removeSink(sink));

	profiler.beginFrameAt(20000);
	{
		ProfileZone zone(profiler, "Work2", "cpu");
	}
	profiler.endFrameAt(30000);

	REQUIRE(sink.begins.load() == 1);
	REQUIRE(sink.ends.load() == 1);
	REQUIRE(sink.frames.load() == 1);
}

TEST_CASE("profiler: concurrent multi-thread zone recording", "[elvavena][profiler]")
{
	Profiler profiler(4);
	profiler.setEnabled(true);
	profiler.beginFrame();

	std::vector<std::thread> threads;
	for (int t = 0; t < 4; ++t) {
		threads.emplace_back([&profiler, t]() {
			for (int i = 0; i < 8; ++i) {
				ProfileZone zone(profiler, "Worker_" + std::to_string(t), "job");
			}
		});
	}
	for (std::thread& thread : threads) thread.join();
	profiler.endFrame();

	const auto frame = profiler.latestFrame();
	REQUIRE(frame.has_value());
	REQUIRE(frame->samples.size() == 32u);
	std::set<std::uint64_t> threadIds;
	for (const ProfileSample& sample : frame->samples) {
		REQUIRE(sample.depth == 0u);
		REQUIRE(sample.durationNs >= 0);
		threadIds.insert(sample.threadId);
	}
	REQUIRE(threadIds.size() == 4u);
}

TEST_CASE("profiler: Chrome trace_event JSON export and Device write", "[elvavena][profiler]")
{
	Profiler profiler(4);
	profiler.setEnabled(true);

	profiler.beginFrameAt(1000000);
	profiler.recordZone("Draw \"World\"\\Main", "render", 1001000, 2500, 0, 77);
	profiler.setCounterAt("vram\tused", 128.5, 1002000, "MiB");
	profiler.endFrameAt(1016000);

	const std::string jsonText = profiler.exportTraceJson();
	const nlohmann::json parsed = nlohmann::json::parse(jsonText);
	REQUIRE(parsed.contains("traceEvents"));
	REQUIRE(parsed["traceEvents"].is_array());
	REQUIRE(parsed["traceEvents"].size() == 3u);

	const auto& frameEvent = parsed["traceEvents"][0];
	REQUIRE(frameEvent["ph"] == "i");

	const auto& zoneEvent = parsed["traceEvents"][1];
	REQUIRE(zoneEvent["ph"] == "X");
	REQUIRE(zoneEvent["name"] == "Draw \"World\"\\Main");
	REQUIRE(zoneEvent["cat"] == "render");
	REQUIRE(zoneEvent["tid"] == 77);
	REQUIRE(zoneEvent["dur"].get<double>() == Approx(2.5));

	const auto& counterEvent = parsed["traceEvents"][2];
	REQUIRE(counterEvent["ph"] == "C");
	REQUIRE(counterEvent["name"] == "vram\tused");
	REQUIRE(counterEvent["args"]["value"].get<double>() == Approx(128.5));
	REQUIRE(counterEvent["args"]["unit"] == "MiB");

	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	REQUIRE(profiler.writeTraceJson(device));
	REQUIRE(device.size() == jsonText.size());
	std::string readBack(jsonText.size(), '\0');
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	REQUIRE(device.read(readBack.data(), 1u, readBack.size()) == readBack.size());
	REQUIRE(readBack == jsonText);
}
