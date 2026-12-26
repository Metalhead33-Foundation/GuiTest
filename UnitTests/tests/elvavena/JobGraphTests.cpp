#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Util/Concurrency/ElvJobGraph.hpp>
#include <Elvavena/Util/Concurrency/ElvThreadPool.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace Elv::Util;

TEST_CASE("JobCounter tracks increments, clamped decrements, and wait", "[elvavena][jobs]")
{
	JobCounter counter(2);
	REQUIRE(counter.value() == 2);
	REQUIRE_FALSE(counter.isComplete());

	counter.increment(1);
	REQUIRE(counter.value() == 3);

	std::atomic<bool> waiterFinished{false};
	std::thread waiter([&counter, &waiterFinished]() {
		counter.wait();
		waiterFinished.store(true);
	});

	counter.decrement();
	REQUIRE(counter.value() == 2);
	counter.decrement(5); // saturates at 0
	waiter.join();

	REQUIRE(waiterFinished.load());
	REQUIRE(counter.value() == 0);
	REQUIRE(counter.isComplete());

	// Extra decrements remain safely clamped at zero.
	counter.decrement(1);
	REQUIRE(counter.value() == 0);
}

TEST_CASE("JobGraph enforces diamond DAG ordering across ThreadPool", "[elvavena][jobs]")
{
	ThreadPool pool(4);
	JobGraph graph;

	std::mutex logMutex;
	std::vector<std::string> log;
	auto record = [&logMutex, &log](const char* name) {
		std::lock_guard<std::mutex> lock(logMutex);
		log.emplace_back(name);
	};

	const JobId root = graph.addJob("root", [&]() { record("root"); });
	const JobId left = graph.addJob("left", [&]() { record("left"); }, JobAffinity::AnyWorker, std::span{&root, 1});
	const JobId right = graph.addJob("right", [&]() { record("right"); }, JobAffinity::AnyWorker, std::span{&root, 1});
	const JobId branches[] = {left, right};
	const JobId join = graph.addBarrier("join", branches);
	const JobId finish = graph.addJob("finish", [&]() { record("finish"); }, JobAffinity::AnyWorker, std::span{&join, 1});
	REQUIRE(finish.valid());

	REQUIRE(graph.jobCount() == 5);
	REQUIRE_FALSE(graph.empty());
	REQUIRE(graph.validate());
	REQUIRE(graph.execute(pool));

	REQUIRE(log.size() == 4);
	REQUIRE(log.front() == "root");
	REQUIRE(log.back() == "finish");
	REQUIRE(((log[1] == "left" && log[2] == "right") || (log[1] == "right" && log[2] == "left")));

	// Re-executing the same graph produces another valid run.
	log.clear();
	REQUIRE(graph.execute(pool));
	REQUIRE(log.size() == 4);
	REQUIRE(log.front() == "root");
	REQUIRE(log.back() == "finish");

	graph.clear();
	REQUIRE(graph.empty());
	REQUIRE(graph.execute(pool));
}

TEST_CASE("JobGraph rejects invalid edges and cycles without running callbacks", "[elvavena][jobs]")
{
	ThreadPool pool(2);
	JobGraph graph;

	std::atomic<int> runs{0};
	const JobId a = graph.addJob("a", [&]() { ++runs; });
	const JobId b = graph.addJob("b", [&]() { ++runs; });

	REQUIRE_FALSE(graph.addDependency(JobId{}, a));
	REQUIRE_FALSE(graph.addDependency(a, a));
	REQUIRE_FALSE(graph.addDependency(a, JobId{99}));

	// 2-node cycle: a -> b -> a
	REQUIRE(graph.addDependency(a, b));
	REQUIRE(graph.addDependency(b, a));
	// Duplicate edge is a no-op and does not corrupt in-degree.
	REQUIRE(graph.addDependency(a, b));

	std::string error;
	REQUIRE_FALSE(graph.validate(&error));
	REQUIRE_FALSE(error.empty());
	REQUIRE_FALSE(graph.execute(pool));
	REQUIRE(runs.load() == 0);

	// 3-node cycle: x -> y -> z -> x
	graph.clear();
	const JobId x = graph.addJob("x", [&]() { ++runs; });
	const JobId y = graph.addJob("y", [&]() { ++runs; });
	const JobId z = graph.addJob("z", [&]() { ++runs; });
	REQUIRE(graph.addDependency(x, y));
	REQUIRE(graph.addDependency(y, z));
	REQUIRE(graph.addDependency(z, x));

	error.clear();
	REQUIRE_FALSE(graph.validate(&error));
	REQUIRE_FALSE(error.empty());
	REQUIRE_FALSE(graph.execute(pool));
	REQUIRE(runs.load() == 0);
}

TEST_CASE("JobGraph addParallelFor fans out and feeds a dependent reduction", "[elvavena][jobs]")
{
	ThreadPool pool(4);
	JobGraph graph;

	constexpr std::size_t kCount = 10000;
	std::vector<std::int64_t> values(kCount, 0);
	std::int64_t total = 0;

	const JobId fillJoin = graph.addParallelFor(
		"fill",
		kCount,
		256,
		[&values](std::size_t begin, std::size_t end) {
			for (std::size_t i = begin; i < end; ++i) {
				values[i] = static_cast<std::int64_t>(i + 1);
			}
		});

	// Zero-count parallel-for joins cleanly without invoking its callback.
	std::atomic<bool> emptyRan{false};
	const JobId emptyJoin = graph.addParallelFor(
		"empty",
		0,
		64,
		[&emptyRan](std::size_t, std::size_t) { emptyRan.store(true); },
		std::span{&fillJoin, 1});

	graph.addJob(
		"reduce",
		[&values, &total]() {
			total = std::accumulate(values.begin(), values.end(), std::int64_t{0});
		},
		JobAffinity::AnyWorker,
		std::span{&emptyJoin, 1});

	REQUIRE(graph.execute(pool));
	REQUIRE_FALSE(emptyRan.load());
	REQUIRE(total == static_cast<std::int64_t>(kCount) * static_cast<std::int64_t>(kCount + 1) / 2);
}

TEST_CASE("JobGraph affinity routes to runners or falls back inline without deadlock", "[elvavena][jobs]")
{
	ThreadPool pool(2);
	JobGraph graph;

	const std::thread::id callerId = std::this_thread::get_id();
	std::atomic<int> mainCalls{0};
	std::atomic<int> renderCalls{0};
	std::thread::id mainJobThread;
	std::thread::id renderJobThread;

	const JobId worker = graph.addJob("worker", []() {}, JobAffinity::AnyWorker);
	const JobId mainJob = graph.addJob(
		"main",
		[&]() {
			mainJobThread = std::this_thread::get_id();
			++mainCalls;
		},
		JobAffinity::MainThread,
		std::span{&worker, 1});
	graph.addJob(
		"render",
		[&]() {
			renderJobThread = std::this_thread::get_id();
			++renderCalls;
		},
		JobAffinity::RenderThread,
		std::span{&mainJob, 1});

	// Explicit runners receive the pinned jobs.
	int mainDispatches = 0;
	int renderDispatches = 0;
	JobAffinityRunners runners;
	runners.mainThread = [&mainDispatches](std::function<void()> fn) {
		++mainDispatches;
		fn();
	};
	runners.renderThread = [&renderDispatches](std::function<void()> fn) {
		++renderDispatches;
		fn();
	};

	REQUIRE(graph.execute(pool, std::move(runners)));
	REQUIRE(mainDispatches == 1);
	REQUIRE(renderDispatches == 1);
	REQUIRE(mainCalls.load() == 1);
	REQUIRE(renderCalls.load() == 1);

	// Empty runners execute inline on the calling thread and never deadlock.
	mainCalls.store(0);
	renderCalls.store(0);
	mainJobThread = {};
	renderJobThread = {};
	REQUIRE(graph.execute(pool));
	REQUIRE(mainCalls.load() == 1);
	REQUIRE(renderCalls.load() == 1);
	REQUIRE(mainJobThread == callerId);
	REQUIRE(renderJobThread == callerId);
}

TEST_CASE("JobGraph captures exception, skips dependents, drains in-flight work, and rethrows", "[elvavena][jobs]")
{
	ThreadPool pool(4);
	JobGraph graph;

	std::atomic<bool> siblingFinished{false};
	std::atomic<bool> childRan{false};

	const JobId failing = graph.addJob("failing", []() {
		throw std::runtime_error("boom");
	});
	graph.addJob("sibling", [&siblingFinished]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(15));
		siblingFinished.store(true);
	});
	graph.addJob(
		"child",
		[&childRan]() { childRan.store(true); },
		JobAffinity::AnyWorker,
		std::span{&failing, 1});

	REQUIRE_THROWS_AS(graph.execute(pool), std::runtime_error);
	REQUIRE(siblingFinished.load());
	REQUIRE_FALSE(childRan.load());
}

TEST_CASE("parallelFor handles empty, inline, parallel, and throwing ranges", "[elvavena][jobs]")
{
	ThreadPool pool(4);

	std::atomic<int> emptyCalls{0};
	parallelFor(pool, 0, 16, [&emptyCalls](std::size_t, std::size_t) { ++emptyCalls; });
	REQUIRE(emptyCalls.load() == 0);

	const std::thread::id callerId = std::this_thread::get_id();
	std::thread::id inlineThread;
	parallelFor(pool, 8, 16, [&inlineThread](std::size_t begin, std::size_t end) {
		REQUIRE(begin == 0);
		REQUIRE(end == 8);
		inlineThread = std::this_thread::get_id();
	});
	REQUIRE(inlineThread == callerId);

	constexpr std::size_t kCount = 4096;
	std::vector<int> out(kCount, 0);
	parallelFor(pool, kCount, 128, [&out](std::size_t begin, std::size_t end) {
		for (std::size_t i = begin; i < end; ++i) {
			out[i] = 1;
		}
	});
	REQUIRE(std::accumulate(out.begin(), out.end(), 0) == static_cast<int>(kCount));

	REQUIRE_THROWS_AS(
		parallelFor(pool, 256, 32, [](std::size_t begin, std::size_t) {
			if (begin == 0) {
				throw std::logic_error("range failure");
			}
		}),
		std::logic_error);
}
