#include <Haruka/Advanced/HrkHrtfRenderer.hpp>
#include <Haruka/IO/HrAudioBudget.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <glm/glm.hpp>

namespace Hrk {

namespace {

constexpr float pi = 3.14159265358979323846f;
constexpr std::size_t delayLineSize = 66;

/** @brief Returns the HRIR offset of an elevation row inside one field. */
std::size_t rowOffset(const HrtfField& field, std::size_t elevation) noexcept
{
	std::size_t offset = field.hrirOffset;
	for (std::size_t row = 0; row < elevation && row < field.azimuthCounts.size(); ++row) {
		offset += field.azimuthCounts[row];
	}
	return offset;
}

/** @brief Samples one elevation row by interpolating its nearest azimuth HRIRs. */
void sampleRow(const HrtfDataset& dataset, const HrtfField& field, std::size_t elevation,
	float azimuthDegrees, float* left, float* right, float& leftDelay, float& rightDelay) noexcept
{
	const std::size_t azimuthCount = field.azimuthCount(elevation);
	if (azimuthCount == 0) return;
	const std::size_t base = rowOffset(field, elevation);
	const std::size_t hrirSize = dataset.hrirSize;
	for (std::size_t ear = 0; ear < 2; ++ear) {
		float angle = azimuthDegrees;
		if (dataset.channelLayout == HrtfChannelLayout::Mono && ear == 1) {
			angle = 360.0f - angle;
			if (angle >= 360.0f) angle -= 360.0f;
		}
		const double position = double(angle) / 360.0 * double(azimuthCount);
		const double floored = std::floor(position);
		const std::size_t first = std::size_t(floored) % azimuthCount;
		const std::size_t second = (first + 1) % azimuthCount;
		const float blend = float(position - floored);
		const std::size_t channel = dataset.channelLayout == HrtfChannelLayout::Stereo ? ear : 0;
		const float* const firstHrir = dataset.getHrir(base + first, channel);
		const float* const secondHrir = dataset.getHrir(base + second, channel);
		float* const destination = ear == 0 ? left : right;
		if (firstHrir == nullptr || secondHrir == nullptr) {
			std::fill(destination, destination + hrirSize, 0.0f);
			(ear == 0 ? leftDelay : rightDelay) = 0.0f;
			continue;
		}
		for (std::size_t tap = 0; tap < hrirSize; ++tap) {
			destination[tap] = firstHrir[tap] * (1.0f - blend) + secondHrir[tap] * blend;
		}
		const float firstDelay = dataset.getDelay(base + first, channel);
		const float secondDelay = dataset.getDelay(base + second, channel);
		(ear == 0 ? leftDelay : rightDelay) = firstDelay * (1.0f - blend) + secondDelay * blend;
	}
}

/** @brief Returns the normalized listener basis used for direction mapping. */
void listenerBasis(const ListenerPose& listener, glm::vec3& right, glm::vec3& up,
	glm::vec3& forward) noexcept
{
	forward = listener.forward;
	if (glm::length(forward) <= 1e-6f) forward = glm::vec3 { 0.0f, 0.0f, -1.0f };
	forward = glm::normalize(forward);
	up = listener.up;
	if (glm::length(up) <= 1e-6f) up = glm::vec3 { 0.0f, 1.0f, 0.0f };
	up = glm::normalize(up);
	right = glm::cross(forward, up);
	if (glm::length(right) <= 1e-6f) {
		right = glm::vec3 { 1.0f, 0.0f, 0.0f };
	} else {
		right = glm::normalize(right);
	}
	up = glm::cross(right, forward);
	if (glm::length(up) <= 1e-6f) up = glm::vec3 { 0.0f, 1.0f, 0.0f };
	else up = glm::normalize(up);
}

} // namespace

HrtfRenderer::HrtfRenderer(std::shared_ptr<const HrtfDataset> sourceDataset,
	AudioMemoryBudget* budget) noexcept
	: dataset(std::move(sourceDataset)), memoryResource(audioMemoryResource(budget)),
	  leftHistory(audioMemoryResource(budget)), rightHistory(audioMemoryResource(budget)), leftDelayLine(audioMemoryResource(budget)),
	  rightDelayLine(audioMemoryResource(budget)), leftHrir(audioMemoryResource(budget)), rightHrir(audioMemoryResource(budget))
{
}

bool HrtfRenderer::configure(SampleRate sampleRate, ChannelCount inputChannels,
	FrameCount maxBlockFrames)
{
	configured = false;
	if (!dataset || !dataset->valid() || !(sampleRate.var > 0)
		|| sampleRate != dataset->sampleRate || !(inputChannels.var > 0)
		|| !(maxBlockFrames.var > 0)) {
		return false;
	}
	configuredRate = sampleRate;
	configuredInputChannels = inputChannels;
	configuredMaxBlockFrames = maxBlockFrames;
	const std::size_t hrirSize = dataset->hrirSize;
	leftHistory.assign(hrirSize, 0.0f);
	rightHistory.assign(hrirSize, 0.0f);
	leftDelayLine.assign(delayLineSize, 0.0f);
	rightDelayLine.assign(delayLineSize, 0.0f);
	leftHrir.assign(hrirSize, 0.0f);
	rightHrir.assign(hrirSize, 0.0f);
	reset();
	configured = true;
	return true;
}

void HrtfRenderer::reset()
{
	std::fill(leftHistory.begin(), leftHistory.end(), 0.0f);
	std::fill(rightHistory.begin(), rightHistory.end(), 0.0f);
	std::fill(leftDelayLine.begin(), leftDelayLine.end(), 0.0f);
	std::fill(rightDelayLine.begin(), rightDelayLine.end(), 0.0f);
	leftHistoryPosition = 0;
	rightHistoryPosition = 0;
	leftDelayPosition = 0;
	rightDelayPosition = 0;
}

float HrtfRenderer::convolveEar(float* history, std::size_t& position,
	const float* hrir, std::size_t hrirSize, float sample) noexcept
{
	if (hrirSize == 0 || history == nullptr || hrir == nullptr) return 0.0f;
	history[position] = sample;
	float sum = 0.0f;
	std::size_t read = position;
	for (std::size_t tap = 0; tap < hrirSize; ++tap) {
		sum += hrir[tap] * history[read];
		read = read == 0 ? hrirSize - 1 : read - 1;
	}
	position = (position + 1) % hrirSize;
	return sum;
}

float HrtfRenderer::delayedEar(float* line, std::size_t& position,
	float delaySamples, float sample) noexcept
{
	if (line == nullptr) return sample;
	const float delay = std::isfinite(delaySamples)
		? std::clamp(delaySamples, 0.0f, float(delayLineSize - 2)) : 0.0f;
	line[position] = sample;
	float read = float(position) - delay;
	if (read < 0.0f) read += float(delayLineSize);
	const float floored = std::floor(read);
	const std::size_t first = std::size_t(floored) % delayLineSize;
	const std::size_t second = (first + 1) % delayLineSize;
	const float blend = read - floored;
	const float result = line[first] * (1.0f - blend) + line[second] * blend;
	position = (position + 1) % delayLineSize;
	return result;
}

void HrtfRenderer::sampleDirection(const SpatialRenderRequest& request, float& leftDelay,
	float& rightDelay) noexcept
{
	if (!dataset || !dataset->valid()) return;
	const HrtfDataset& data = *dataset;
	const std::size_t hrirSize = data.hrirSize;
	glm::vec3 offset = request.source.position - request.listener.position;
	const float distance = glm::length(offset);
	glm::vec3 rightAxis { 1.0f, 0.0f, 0.0f };
	glm::vec3 upAxis { 0.0f, 1.0f, 0.0f };
	glm::vec3 forwardAxis { 0.0f, 0.0f, -1.0f };
	listenerBasis(request.listener, rightAxis, upAxis, forwardAxis);
	if (distance > 1e-6f) offset /= distance;
	else offset = glm::vec3 { 0.0f, 0.0f, 1.0f };
	const float x = glm::dot(offset, rightAxis);
	const float y = glm::dot(offset, upAxis);
	const float z = glm::dot(offset, forwardAxis);
	float azimuth = std::atan2(x, z) * (180.0f / pi);
	if (azimuth < 0.0f) azimuth += 360.0f;
	const float elevation = std::asin(std::clamp(y, -1.0f, 1.0f)) * (180.0f / pi);

	std::size_t fieldIndex = 0;
	float bestDistance = std::numeric_limits<float>::max();
	for (std::size_t index = 0; index < data.fields.size(); ++index) {
		const float difference = std::abs(distance * 1000.0f
			- float(data.fields[index].distanceMillimetres));
		if (difference < bestDistance) {
			bestDistance = difference;
			fieldIndex = index;
		}
	}
	const HrtfField& field = data.fields[fieldIndex];
	const std::size_t elevations = field.elevationCount();
	if (elevations == 0) return;
	const double elevationPosition = (double(std::clamp(elevation, -90.0f, 90.0f)) + 90.0)
		/ 180.0 * double(elevations - 1);
	const std::size_t lowerElevation = std::min(
		std::size_t(std::floor(elevationPosition)), elevations - 1);
	const std::size_t upperElevation = std::min(lowerElevation + 1, elevations - 1);
	const float elevationBlend = float(elevationPosition - double(lowerElevation));

	float lowerLeft[128] = {};
	float upperLeft[128] = {};
	float lowerRight[128] = {};
	float upperRight[128] = {};
	float lowerLeftDelay = 0.0f;
	float upperLeftDelay = 0.0f;
	float lowerRightDelay = 0.0f;
	float upperRightDelay = 0.0f;
	sampleRow(data, field, lowerElevation, azimuth, lowerLeft, lowerRight,
		lowerLeftDelay, lowerRightDelay);
	sampleRow(data, field, upperElevation, azimuth, upperLeft, upperRight,
		upperLeftDelay, upperRightDelay);
	for (std::size_t tap = 0; tap < hrirSize; ++tap) {
		leftHrir[tap] = lowerLeft[tap] * (1.0f - elevationBlend)
			+ upperLeft[tap] * elevationBlend;
		rightHrir[tap] = lowerRight[tap] * (1.0f - elevationBlend)
			+ upperRight[tap] * elevationBlend;
	}
	leftDelay = lowerLeftDelay * (1.0f - elevationBlend) + upperLeftDelay * elevationBlend;
	rightDelay = lowerRightDelay * (1.0f - elevationBlend) + upperRightDelay * elevationBlend;
}

FrameCount HrtfRenderer::render(const SpatialRenderRequest& request, const float* input,
	float* left, float* right, FrameCount frames)
{
	if (!configured || !dataset || input == nullptr || left == nullptr || right == nullptr
		|| !(frames.var > 0)) {
		return FrameCount(0);
	}
	float leftDelay = 0.0f;
	float rightDelay = 0.0f;
	sampleDirection(request, leftDelay, rightDelay);
	const std::size_t hrirSize = dataset->hrirSize;
	const std::size_t channels = std::size_t(configuredInputChannels.var);
	const float gain = std::isfinite(request.source.gain) ? request.source.gain : 0.0f;
	const float channelScale = 1.0f / float(channels);
	const uintptr_t frameCount = uintptr_t(frames.var);
	for (uintptr_t frame = 0; frame < frameCount; ++frame) {
		float mono = 0.0f;
		for (std::size_t channel = 0; channel < channels; ++channel) {
			mono += input[frame * channels + channel];
		}
		mono *= channelScale;
		const float leftConvolved = convolveEar(leftHistory.data(), leftHistoryPosition,
			leftHrir.data(), hrirSize, mono);
		const float rightConvolved = convolveEar(rightHistory.data(), rightHistoryPosition,
			rightHrir.data(), hrirSize, mono);
		const float leftSample = delayedEar(leftDelayLine.data(), leftDelayPosition,
			leftDelay, leftConvolved);
		const float rightSample = delayedEar(rightDelayLine.data(), rightDelayPosition,
			rightDelay, rightConvolved);
		left[frame] = leftSample * gain;
		right[frame] = rightSample * gain;
	}
	return frames;
}

} // namespace Hrk
