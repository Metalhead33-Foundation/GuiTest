#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Io/ElvPackageManifest.hpp>
#include <Elvavena/Util/Runtime/ElvCrashReport.hpp>
#include <Elvavena/Util/Runtime/ElvLogging.hpp>
#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>

#include <string>
#include <vector>

using namespace Elv::Util;

TEST_CASE("CrashReporter captureStackTrace respects maxFrames and skipFrames", "[elvavena][crash]")
{
	REQUIRE(CrashReporter::captureStackTrace(0, 0).empty());

	const auto frames = CrashReporter::captureStackTrace(4, 0);
#if defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(_WIN32)
	REQUIRE_FALSE(frames.empty());
	REQUIRE(frames.size() <= 4);
#endif

	const auto skipped = CrashReporter::captureStackTrace(4, 1000);
	REQUIRE(skipped.empty());
}

TEST_CASE("CrashReporter buildReport and formatReport capture settings, manifests, metadata, and log tail", "[elvavena][crash]")
{
	LogBus bus;
	MemoryLogSink sink;
	bus.addSink(sink);

	for (int i = 0; i < 10; ++i) {
		bus.log(LogSeverity::Info, "core", "msg-" + std::to_string(i));
	}

	RuntimeSettings settings;
	REQUIRE(settings.declare("r.vsync", true, settingFlag(SettingFlag::Archive), "Vertical sync"));
	REQUIRE(settings.declare("r.width", std::int64_t{1920}, 0, "Viewport width"));

	Elv::Io::PackageManifest pkg;
	pkg.name = "base_assets";
	pkg.version = Elv::Io::PackageVersion{1, 2, 3};

	CrashReporter reporter;
	reporter.setRecentLogSink(&sink, 3);
	reporter.setSettings(&settings);
	reporter.setPackages({pkg});
	reporter.setMetadata("backend", "KaldiVK");
	reporter.setMetadata("platform", "linux");
	reporter.setMetadata("backend", "KaldiGL"); // overwrite existing key

	const CrashContext ctx = reporter.buildReport("Out of device memory", 11);
	REQUIRE(ctx.reason == "Out of device memory");
	REQUIRE(ctx.signalNumber == 11);
	REQUIRE(ctx.recentLogs.size() == 3);
	REQUIRE(ctx.recentLogs[0].message == "msg-7");
	REQUIRE(ctx.recentLogs[2].message == "msg-9");
	REQUIRE(ctx.metadata.size() == 2);
	REQUIRE(ctx.metadata[0].first == "backend");
	REQUIRE(ctx.metadata[0].second == "KaldiGL");
	REQUIRE(ctx.settingsDump.find("r.vsync = true") != std::string::npos);
	REQUIRE(ctx.settingsDump.find("r.width = 1920") != std::string::npos);
	REQUIRE(ctx.packagesDump.find("base_assets 1.2.3") != std::string::npos);

	const std::string text = CrashReporter::formatReport(ctx);
	REQUIRE(text.find("Reason: Out of device memory") != std::string::npos);
	REQUIRE(text.find("Signal: 11") != std::string::npos);
	REQUIRE(text.find("backend: KaldiGL") != std::string::npos);
	REQUIRE(text.find("r.width = 1920") != std::string::npos);
	REQUIRE(text.find("base_assets 1.2.3") != std::string::npos);
	REQUIRE(text.find("msg-9") != std::string::npos);

	reporter.clearMetadata();
	const CrashContext cleared = reporter.buildReport("after clear");
	REQUIRE(cleared.metadata.empty());
}

TEST_CASE("CrashReporter reportFatal logs Fatal record and invokes callback", "[elvavena][crash]")
{
	LogBus bus;
	MemoryLogSink sink;
	bus.addSink(sink);

	CrashReporter reporter;
	reporter.setLogBus(&bus);

	bool called = false;
	std::string seenReason;
	int seenSignal = -1;
	reporter.setCallback([&](const CrashContext& ctx) {
		called = true;
		seenReason = ctx.reason;
		seenSignal = ctx.signalNumber;
	});

	reporter.reportFatal("Assertion failed", 6);
	REQUIRE(called);
	REQUIRE(seenReason == "Assertion failed");
	REQUIRE(seenSignal == 6);
	REQUIRE(sink.count(LogSeverity::Fatal) == 1);
	REQUIRE(sink.count("crash") == 1);
}

TEST_CASE("CrashReporter writeReport writes formatted output to MemoryDevice", "[elvavena][crash]")
{
	CrashReporter reporter;
	reporter.setMetadata("gpu", "Null");
	const CrashContext ctx = reporter.buildReport("manual snapshot");

	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	REQUIRE(CrashReporter::writeReport(device, ctx));

	const std::string expected = CrashReporter::formatReport(ctx);
	REQUIRE(device.size() == expected.size());
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	std::string actual(expected.size(), '\0');
	REQUIRE(device.read(actual.data(), 1u, actual.size()) == actual.size());
	REQUIRE(actual == expected);
}

TEST_CASE("CrashReporter signal handler install and uninstall lifecycle", "[elvavena][crash]")
{
	CrashReporter::uninstallSignalHandlers();
	REQUIRE_FALSE(CrashReporter::signalHandlersInstalled());

	{
		CrashReporter local;
		local.setEmergencyReportPath("/tmp/elv_crash_unused_test.log");
		REQUIRE(CrashReporter::installSignalHandlers(&local));
		REQUIRE(CrashReporter::signalHandlersInstalled());
	}

	// Destructor of the active reporter cleanly uninstalls its handlers.
	REQUIRE_FALSE(CrashReporter::signalHandlersInstalled());

	REQUIRE(CrashReporter::installSignalHandlers());
	REQUIRE(CrashReporter::signalHandlersInstalled());
	CrashReporter::uninstallSignalHandlers();
	REQUIRE_FALSE(CrashReporter::signalHandlersInstalled());
}
