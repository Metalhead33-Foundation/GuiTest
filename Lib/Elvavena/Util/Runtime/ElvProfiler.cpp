#include "ElvProfiler.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <iomanip>
#include <locale>
#include <sstream>
#include <thread>
#include <utility>

namespace Elv {
namespace Util {
namespace {

thread_local std::uint32_t gZoneDepth = 0;

void appendJsonEscaped(std::string& out, std::string_view text)
{
	for (const unsigned char ch : text) {
		switch (ch) {
		case '"':
			out += "\\\"";
			break;
		case '\\':
			out += "\\\\";
			break;
		case '\b':
			out += "\\b";
			break;
		case '\f':
			out += "\\f";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			out += "\\r";
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			if (ch < 0x20u) {
				char buf[8] {};
				std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(ch));
				out += buf;
			} else {
				out.push_back(static_cast<char>(ch));
			}
			break;
		}
	}
}

void appendDouble(std::ostringstream& out, double value)
{
	out << std::setprecision(6) << value;
}

} // namespace

Profiler::Profiler(std::size_t frameHistoryCapacity)
	: history_(std::max<std::size_t>(frameHistoryCapacity, 1u))
{
}

void Profiler::addSink(ProfileSink& sink)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (std::find(sinks_.begin(), sinks_.end(), &sink) == sinks_.end()) {
		sinks_.push_back(&sink);
	}
}

bool Profiler::removeSink(const ProfileSink& sink) noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	const auto it = std::find(sinks_.begin(), sinks_.end(), &sink);
	if (it == sinks_.end()) return false;
	sinks_.erase(it);
	return true;
}

void Profiler::beginFrame()
{
	beginFrameAt(steadyNowNs());
}

void Profiler::beginFrameAt(std::int64_t nowNs)
{
	if (!isEnabled()) return;
	std::lock_guard<std::mutex> lock(mutex_);
	activeFrame_ = ProfileFrame {};
	activeFrame_.frameIndex = nextFrameIndex_;
	activeFrame_.startNs = nowNs;
	activeCounters_.clear();
	frameActive_ = true;
}

void Profiler::endFrame()
{
	endFrameAt(steadyNowNs());
}

void Profiler::endFrameAt(std::int64_t nowNs)
{
	if (!isEnabled()) return;
	ProfileFrame finished;
	std::vector<ProfileSink*> sinksCopy;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (!frameActive_) {
			activeFrame_.frameIndex = nextFrameIndex_;
			activeFrame_.startNs = nowNs;
		}
		activeFrame_.durationNs = nowNs > activeFrame_.startNs ? nowNs - activeFrame_.startNs : 0;
		finished = std::move(activeFrame_);
		history_.pushOverwrite(finished);
		++nextFrameIndex_;
		completedFrames_.store(nextFrameIndex_, std::memory_order_relaxed);
		activeFrame_ = ProfileFrame {};
		activeCounters_.clear();
		frameActive_ = false;
		sinksCopy = sinks_;
	}
	for (ProfileSink* sink : sinksCopy) {
		if (sink != nullptr) sink->onFrameEnd(finished);
	}
}

void Profiler::recordZone(std::string name, std::string category, std::int64_t startNs,
						  std::int64_t durationNs, std::uint32_t depth, std::uint64_t threadId)
{
	if (!isEnabled()) return;
	ProfileSample sample;
	sample.name = std::move(name);
	sample.category = std::move(category);
	sample.threadId = threadId != 0 ? threadId : currentThreadId();
	sample.startNs = startNs;
	sample.durationNs = durationNs > 0 ? durationNs : 0;
	sample.depth = depth;

	std::vector<ProfileSink*> sinksCopy;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		activeFrame_.samples.push_back(sample);
		sinksCopy = sinks_;
	}
	for (ProfileSink* sink : sinksCopy) {
		if (sink != nullptr) sink->onZoneEnd(sample);
	}
}

void Profiler::notifyZoneBegin(std::string_view name, std::string_view category,
							   std::uint32_t depth)
{
	if (!isEnabled()) return;
	std::vector<ProfileSink*> sinksCopy;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (sinks_.empty()) return;
		sinksCopy = sinks_;
	}
	for (ProfileSink* sink : sinksCopy) {
		if (sink != nullptr) sink->onZoneBegin(name, category, depth);
	}
}

void Profiler::setCounter(std::string name, double value, std::string unit)
{
	setCounterAt(std::move(name), value, steadyNowNs(), std::move(unit));
}

void Profiler::setCounterAt(std::string name, double value, std::int64_t nowNs, std::string unit)
{
	if (!isEnabled()) return;
	ProfileCounter counter;
	counter.name = std::move(name);
	counter.unit = std::move(unit);
	counter.value = value;
	counter.timestampNs = nowNs;

	std::vector<ProfileSink*> sinksCopy;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		activeCounters_[counter.name] = value;
		activeFrame_.counters.push_back(counter);
		sinksCopy = sinks_;
	}
	for (ProfileSink* sink : sinksCopy) {
		if (sink != nullptr) sink->onCounter(counter);
	}
}

void Profiler::addCounter(std::string name, double delta, std::string unit)
{
	if (!isEnabled()) return;
	const std::int64_t nowNs = steadyNowNs();
	ProfileCounter counter;
	counter.name = std::move(name);
	counter.unit = std::move(unit);
	counter.timestampNs = nowNs;

	std::vector<ProfileSink*> sinksCopy;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		double& total = activeCounters_[counter.name];
		total += delta;
		counter.value = total;
		activeFrame_.counters.push_back(counter);
		sinksCopy = sinks_;
	}
	for (ProfileSink* sink : sinksCopy) {
		if (sink != nullptr) sink->onCounter(counter);
	}
}

std::optional<ProfileFrame> Profiler::latestFrame() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (history_.empty()) return std::nullopt;
	return history_[history_.size() - 1u];
}

std::vector<ProfileFrame> Profiler::frames() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	std::vector<ProfileFrame> out;
	out.reserve(history_.size());
	for (std::size_t i = 0; i < history_.size(); ++i) {
		out.push_back(history_[i]);
	}
	return out;
}

void Profiler::clear()
{
	std::lock_guard<std::mutex> lock(mutex_);
	history_.clear();
	activeFrame_ = ProfileFrame {};
	activeCounters_.clear();
	nextFrameIndex_ = 0;
	completedFrames_.store(0, std::memory_order_relaxed);
	frameActive_ = false;
}

std::string Profiler::exportTraceJson() const
{
	const std::vector<ProfileFrame> snapshot = frames();
	std::string json;
	json.reserve(1024u + snapshot.size() * 256u);
	json += "{\"traceEvents\":[";
	bool first = true;

	std::ostringstream num;
	num.imbue(std::locale::classic());
	num << std::fixed;

	const auto comma = [&]() {
		if (!first) json.push_back(',');
		first = false;
	};

	for (const ProfileFrame& frame : snapshot) {
		comma();
		num.str({});
		num.clear();
		appendDouble(num, double(frame.startNs) * 0.001);
		json += "{\"name\":\"Frame ";
		json += std::to_string(frame.frameIndex);
		json += "\",\"cat\":\"frame\",\"ph\":\"i\",\"s\":\"g\",\"pid\":1,\"tid\":0,\"ts\":";
		json += num.str();
		json += '}';

		for (const ProfileSample& sample : frame.samples) {
			comma();
			json += "{\"name\":\"";
			appendJsonEscaped(json, sample.name);
			json += "\",\"cat\":\"";
			appendJsonEscaped(json, sample.category);
			json += "\",\"ph\":\"X\",\"pid\":1,\"tid\":";
			json += std::to_string(sample.threadId);
			json += ",\"ts\":";
			num.str({});
			num.clear();
			appendDouble(num, double(sample.startNs) * 0.001);
			json += num.str();
			json += ",\"dur\":";
			num.str({});
			num.clear();
			appendDouble(num, double(sample.durationNs) * 0.001);
			json += num.str();
			json += ",\"args\":{\"frame\":";
			json += std::to_string(frame.frameIndex);
			json += ",\"depth\":";
			json += std::to_string(sample.depth);
			json += "}}";
		}

		for (const ProfileCounter& counter : frame.counters) {
			comma();
			json += "{\"name\":\"";
			appendJsonEscaped(json, counter.name);
			json += "\",\"cat\":\"counter\",\"ph\":\"C\",\"pid\":1,\"tid\":0,\"ts\":";
			num.str({});
			num.clear();
			appendDouble(num, double(counter.timestampNs) * 0.001);
			json += num.str();
			json += ",\"args\":{\"value\":";
			num.str({});
			num.clear();
			appendDouble(num, counter.value);
			json += num.str();
			if (!counter.unit.empty()) {
				json += ",\"unit\":\"";
				appendJsonEscaped(json, counter.unit);
				json.push_back('"');
			}
			json += "}}";
		}
	}

	json += "]}";
	return json;
}

bool Profiler::writeTraceJson(Elv::Io::Device& device) const
{
	if (!device.isValid()) return false;
	const std::string json = exportTraceJson();
	const std::size_t written = device.write(json.data(), 1u, json.size());
	return written == json.size();
}

std::int64_t Profiler::steadyNowNs() noexcept
{
	const auto now = std::chrono::steady_clock::now().time_since_epoch();
	return std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
}

std::uint64_t Profiler::currentThreadId() noexcept
{
	const std::size_t hashed = std::hash<std::thread::id> {}(std::this_thread::get_id());
	return hashed != 0 ? static_cast<std::uint64_t>(hashed) : 1u;
}

Profiler& Profiler::global() noexcept
{
	static Profiler instance(120);
	return instance;
}

ProfileZone::ProfileZone(Profiler& profiler, std::string name, std::string category)
	: profiler_(profiler),
	  name_(std::move(name)),
	  category_(std::move(category)),
	  active_(profiler.isEnabled())
{
	if (!active_) return;
	depth_ = gZoneDepth++;
	startNs_ = Profiler::steadyNowNs();
	profiler_.notifyZoneBegin(name_, category_, depth_);
}

ProfileZone::~ProfileZone()
{
	if (!active_) return;
	const std::int64_t endNs = Profiler::steadyNowNs();
	if (gZoneDepth > 0) --gZoneDepth;
	profiler_.recordZone(std::move(name_), std::move(category_), startNs_, endNs - startNs_,
						 depth_);
}

} // namespace Util
} // namespace Elv
