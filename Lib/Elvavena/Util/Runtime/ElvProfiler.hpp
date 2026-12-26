#ifndef ELVPROFILER_HPP
#define ELVPROFILER_HPP
/**
 * @file ElvProfiler.hpp
 * @brief Lightweight CPU/frame zone profiler, counter bus and Chrome trace_event exporter.
 *
 * `LogBus` records discrete messages and progress; it is not meant for hierarchical
 * per-frame timing. `Profiler` keeps a bounded ring buffer of completed frames, records
 * scoped CPU zones and numeric counters across threads, fans live events to optional
 * `ProfileSink` listeners, and exports Chrome `trace_event` JSON through `Elv::Io::Device`.
 *
 * @section elv_profiler_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | bounded frame history | `RingBuffer<ProfileFrame>` (`ElvRingBuffer.hpp`) | a private circular vector |
 * | JSON stream output | `Elv::Io::Device` (`ElvIoDevice.hpp`) | a raw `FILE*` or `std::ofstream` |
 *
 * The global profiler starts disabled so `ELV_PROFILE_ZONE` pays only one relaxed atomic
 * load when telemetry is off.
 */
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Util/Containers/ElvRingBuffer.hpp>
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Elv {
namespace Util {

/** @brief One completed hierarchical timing zone. */
struct ProfileSample {
	/// @brief Human-readable zone name.
	std::string name;
	/// @brief Logical subsystem category (for example `"cpu"`, `"render"`, `"io"`).
	std::string category;
	/// @brief Hash-derived numeric identifier of the thread that executed the zone.
	std::uint64_t threadId = 0;
	/// @brief Start timestamp in nanoseconds on the profiler's monotonic clock.
	std::int64_t startNs = 0;
	/// @brief Elapsed duration in nanoseconds; clamped non-negative.
	std::int64_t durationNs = 0;
	/// @brief Per-thread nesting depth (`0` for top-level zones).
	std::uint32_t depth = 0;
};

/** @brief One numeric counter or gauge reading. */
struct ProfileCounter {
	/// @brief Counter name.
	std::string name;
	/// @brief Optional display unit (for example `"bytes"`, `"ms"`, `"draws"`).
	std::string unit;
	/// @brief Numeric counter value.
	double value = 0.0;
	/// @brief Timestamp in nanoseconds when the counter was recorded.
	std::int64_t timestampNs = 0;
};

/** @brief Completed profiling snapshot for a single frame. */
struct ProfileFrame {
	/// @brief Monotonic frame sequence index (starting at 0).
	std::uint64_t frameIndex = 0;
	/// @brief Frame start timestamp in nanoseconds.
	std::int64_t startNs = 0;
	/// @brief Frame duration in nanoseconds; clamped non-negative.
	std::int64_t durationNs = 0;
	/// @brief Zones recorded during this frame.
	std::vector<ProfileSample> samples;
	/// @brief Counters recorded during this frame.
	std::vector<ProfileCounter> counters;
};

/**
 * @brief Optional listener notified as profiling events occur.
 *
 * All callbacks have no-op defaults so callers override only the events they forward.
 * Callbacks are invoked outside the profiler's internal mutex, so sinks may safely
 * read profiler state, though they should avoid re-entrant unregister races.
 */
class ProfileSink {
public:
	virtual ~ProfileSink() = default;

	/**
	 * @brief Called when a scoped zone starts while profiling is enabled.
	 * @param name Zone name.
	 * @param category Zone category.
	 * @param depth Per-thread nesting depth.
	 */
	virtual void onZoneBegin(std::string_view name, std::string_view category,
							 std::uint32_t depth)
	{
		(void)name;
		(void)category;
		(void)depth;
	}

	/**
	 * @brief Called when a zone sample is recorded.
	 * @param sample Completed timing sample.
	 */
	virtual void onZoneEnd(const ProfileSample& sample) { (void)sample; }

	/**
	 * @brief Called when a counter sample is recorded.
	 * @param counter Counter reading.
	 */
	virtual void onCounter(const ProfileCounter& counter) { (void)counter; }

	/**
	 * @brief Called when a frame finishes and enters the history ring buffer.
	 * @param frame Completed frame snapshot.
	 */
	virtual void onFrameEnd(const ProfileFrame& frame) { (void)frame; }
};

/**
 * @brief Thread-safe frame profiler with bounded history and trace_event export.
 */
class MH_UTIL_API Profiler {
public:
	/**
	 * @brief Creates a profiler retaining at most @p frameHistoryCapacity completed frames.
	 * @param frameHistoryCapacity Maximum retained frames; clamped to at least one.
	 */
	explicit Profiler(std::size_t frameHistoryCapacity = 120);

	Profiler(const Profiler&) = delete;
	Profiler& operator=(const Profiler&) = delete;

	/**
	 * @brief Enables or disables recording.
	 * @param enabled When false, zones, counters and frames become cheap no-ops.
	 */
	void setEnabled(bool enabled) noexcept { enabled_.store(enabled, std::memory_order_relaxed); }

	/** @brief Reports whether recording is currently enabled. */
	[[nodiscard]] bool isEnabled() const noexcept
	{
		return enabled_.load(std::memory_order_relaxed);
	}

	/**
	 * @brief Registers a sink if not already present.
	 * @param sink Non-owning sink; must outlive the registration.
	 */
	void addSink(ProfileSink& sink);

	/**
	 * @brief Unregisters a sink.
	 * @param sink Previously registered sink.
	 * @return True when @p sink was found and removed.
	 */
	bool removeSink(const ProfileSink& sink) noexcept;

	/** @brief Opens a new frame using @ref steadyNowNs. */
	void beginFrame();

	/**
	 * @brief Opens a new frame using an explicit monotonic timestamp.
	 * @param nowNs Start timestamp in nanoseconds.
	 */
	void beginFrameAt(std::int64_t nowNs);

	/** @brief Closes the current frame using @ref steadyNowNs and stores it in history. */
	void endFrame();

	/**
	 * @brief Closes the current frame using an explicit monotonic timestamp.
	 * @param nowNs End timestamp in nanoseconds.
	 */
	void endFrameAt(std::int64_t nowNs);

	/**
	 * @brief Records one completed timing zone into the active frame and notifies sinks.
	 * @param name Zone name.
	 * @param category Zone category.
	 * @param startNs Start timestamp in nanoseconds.
	 * @param durationNs Duration in nanoseconds (negative values clamp to zero).
	 * @param depth Per-thread nesting depth.
	 * @param threadId Thread id; zero fills in @ref currentThreadId.
	 */
	void recordZone(std::string name, std::string category, std::int64_t startNs,
					std::int64_t durationNs, std::uint32_t depth, std::uint64_t threadId = 0);

	/**
	 * @brief Notifies registered sinks that a zone has started.
	 * @param name Zone name.
	 * @param category Zone category.
	 * @param depth Per-thread nesting depth.
	 */
	void notifyZoneBegin(std::string_view name, std::string_view category, std::uint32_t depth);

	/**
	 * @brief Records a counter value at @ref steadyNowNs.
	 * @param name Counter name.
	 * @param value Numeric value.
	 * @param unit Optional display unit.
	 */
	void setCounter(std::string name, double value, std::string unit = {});

	/**
	 * @brief Records a counter value at an explicit timestamp.
	 * @param name Counter name.
	 * @param value Numeric value.
	 * @param nowNs Timestamp in nanoseconds.
	 * @param unit Optional display unit.
	 */
	void setCounterAt(std::string name, double value, std::int64_t nowNs, std::string unit = {});

	/**
	 * @brief Adds @p delta to the active frame's running value for @p name and records the result.
	 * @param name Counter name.
	 * @param delta Increment (or decrement) to apply.
	 * @param unit Optional display unit (kept when non-empty).
	 */
	void addCounter(std::string name, double delta, std::string unit = {});

	/** @brief Returns a copy of the most recently completed frame, if any. */
	[[nodiscard]] std::optional<ProfileFrame> latestFrame() const;

	/** @brief Returns all retained completed frames, oldest first. */
	[[nodiscard]] std::vector<ProfileFrame> frames() const;

	/** @brief Total number of completed frames recorded since construction or @ref clear. */
	[[nodiscard]] std::uint64_t frameCount() const noexcept
	{
		return completedFrames_.load(std::memory_order_relaxed);
	}

	/** @brief Clears the active frame state and all retained history. */
	void clear();

	/**
	 * @brief Serialises retained frames into Chrome `trace_event` JSON.
	 * @return UTF-8 JSON document (`{"traceEvents":[...]}`).
	 */
	[[nodiscard]] std::string exportTraceJson() const;

	/**
	 * @brief Writes @ref exportTraceJson bytes through @p device.
	 * @param device Writable destination device.
	 * @return True when the entire JSON document was written cleanly.
	 */
	[[nodiscard]] bool writeTraceJson(Elv::Io::Device& device) const;

	/** @brief Current steady-clock timestamp in nanoseconds. */
	[[nodiscard]] static std::int64_t steadyNowNs() noexcept;

	/** @brief Stable hash-derived identifier of the calling thread. */
	[[nodiscard]] static std::uint64_t currentThreadId() noexcept;

	/** @brief Process-wide default profiler (starts disabled). */
	[[nodiscard]] static Profiler& global() noexcept;

private:
	mutable std::mutex mutex_;
	std::atomic<bool> enabled_ { false };
	std::atomic<std::uint64_t> completedFrames_ { 0 };
	std::vector<ProfileSink*> sinks_;
	RingBuffer<ProfileFrame> history_;
	ProfileFrame activeFrame_ {};
	std::unordered_map<std::string, double> activeCounters_;
	std::uint64_t nextFrameIndex_ = 0;
	bool frameActive_ = false;
};

/**
 * @brief RAII scope timer that records a hierarchical zone on destruction.
 */
class MH_UTIL_API ProfileZone {
public:
	/**
	 * @brief Opens a profiling zone if @p profiler is enabled.
	 * @param profiler Target profiler; must outlive this guard.
	 * @param name Zone name.
	 * @param category Subsystem category.
	 */
	ProfileZone(Profiler& profiler, std::string name, std::string category = "cpu");

	/** @brief Closes the zone and submits the completed sample when active. */
	~ProfileZone();

	ProfileZone(const ProfileZone&) = delete;
	ProfileZone& operator=(const ProfileZone&) = delete;
	ProfileZone(ProfileZone&&) = delete;
	ProfileZone& operator=(ProfileZone&&) = delete;

private:
	Profiler& profiler_;
	std::string name_;
	std::string category_;
	std::int64_t startNs_ = 0;
	std::uint32_t depth_ = 0;
	bool active_ = false;
};

} // namespace Util
} // namespace Elv

#define ELV_PROFILE_CONCAT_IMPL(a, b) a##b
#define ELV_PROFILE_CONCAT(a, b) ELV_PROFILE_CONCAT_IMPL(a, b)

/** @brief Profiles the enclosing scope under category `"cpu"` on @ref Elv::Util::Profiler::global. */
#define ELV_PROFILE_ZONE(name) \
	::Elv::Util::ProfileZone ELV_PROFILE_CONCAT(_elvProfileZone_, __LINE__)( \
		::Elv::Util::Profiler::global(), (name), "cpu")

/** @brief Profiles the enclosing scope under @p category on @ref Elv::Util::Profiler::global. */
#define ELV_PROFILE_ZONE_CAT(name, category) \
	::Elv::Util::ProfileZone ELV_PROFILE_CONCAT(_elvProfileZone_, __LINE__)( \
		::Elv::Util::Profiler::global(), (name), (category))

#endif // ELVPROFILER_HPP
