/**
 * @file HarukaAdvancedAudioTests.cpp
 * @brief Tests for `.mhr` HRTF loading/rendering, new FX nodes, reverb/echo
 *        extensions, scene/acoustic controls and filter-quality options.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Haruka/Haruka.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Elvavena/Util/Memory/ElvAllocatorBasic.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace {

using namespace Hrk;

void appendByte(std::vector<std::byte>& bytes, std::uint8_t value)
{
	bytes.push_back(static_cast<std::byte>(value));
}

void appendLe16(std::vector<std::byte>& bytes, std::uint16_t value)
{
	appendByte(bytes, std::uint8_t(value & 0xFFu));
	appendByte(bytes, std::uint8_t((value >> 8) & 0xFFu));
}

void appendLe32(std::vector<std::byte>& bytes, std::uint32_t value)
{
	for (int shift = 0; shift < 32; shift += 8) {
		appendByte(bytes, std::uint8_t((value >> shift) & 0xFFu));
	}
}

void appendTag(std::vector<std::byte>& bytes, const char* tag)
{
	for (int index = 0; index < 8; ++index) {
		appendByte(bytes, std::uint8_t(tag[index]));
	}
}

void appendSigned24(std::vector<std::byte>& bytes, std::int32_t value)
{
	const std::uint32_t raw = std::uint32_t(value);
	appendByte(bytes, std::uint8_t(raw & 0xFFu));
	appendByte(bytes, std::uint8_t((raw >> 8) & 0xFFu));
	appendByte(bytes, std::uint8_t((raw >> 16) & 0xFFu));
}

std::vector<std::byte> makeMhr02()
{
	std::vector<std::byte> bytes;
	appendTag(bytes, "MinPHR02");
	appendLe32(bytes, 48000u);
	appendByte(bytes, 0u); // sampleType: 16-bit
	appendByte(bytes, 1u); // channelType: stereo
	appendByte(bytes, 8u); // hrirSize
	appendByte(bytes, 1u); // fdCount
	appendLe16(bytes, 1000u); // distance mm
	appendByte(bytes, 5u); // evCount
	const std::array<std::uint8_t, 5> azimuths { 1u, 2u, 2u, 2u, 1u };
	for (std::uint8_t azimuth : azimuths) appendByte(bytes, azimuth);
	constexpr std::size_t hrirCount = 8;
	for (std::size_t hrir = 0; hrir < hrirCount; ++hrir) {
		for (std::size_t tap = 0; tap < 8; ++tap) {
			for (std::size_t channel = 0; channel < 2; ++channel) {
				std::int16_t value = 0;
				if (hrir == 0 && tap == 0) value = channel == 0 ? 16384 : 8192;
				appendLe16(bytes, std::uint16_t(value));
			}
		}
	}
	for (std::size_t hrir = 0; hrir < hrirCount; ++hrir) {
		appendByte(bytes, hrir == 0 ? 2u : 0u);
		appendByte(bytes, hrir == 0 ? 3u : 0u);
	}
	return bytes;
}

std::vector<std::byte> makeMhr03Mono()
{
	std::vector<std::byte> bytes;
	appendTag(bytes, "MinPHR03");
	appendLe32(bytes, 44100u);
	appendByte(bytes, 0u); // mono
	appendByte(bytes, 8u); // hrirSize
	appendByte(bytes, 1u); // fdCount
	appendLe16(bytes, 1400u);
	appendByte(bytes, 5u);
	const std::array<std::uint8_t, 5> azimuths { 1u, 4u, 4u, 4u, 1u };
	for (std::uint8_t azimuth : azimuths) appendByte(bytes, azimuth);
	constexpr std::size_t hrirCount = 14;
	for (std::size_t hrir = 0; hrir < hrirCount; ++hrir) {
		for (std::size_t tap = 0; tap < 8; ++tap) {
			const std::int32_t value = (hrir == 0 && tap == 0) ? 0x400000 : 0;
			appendSigned24(bytes, value);
		}
	}
	for (std::size_t hrir = 0; hrir < hrirCount; ++hrir) {
		appendByte(bytes, hrir == 0 ? 8u : 0u); // 6.2 fixed point -> 2 samples
	}
	return bytes;
}

HrtfDataset makeRendererDataset()
{
	HrtfDataset dataset;
	dataset.sampleRate = SampleRate(48000);
	dataset.sampleType = HrtfSampleType::Int24;
	dataset.channelLayout = HrtfChannelLayout::Stereo;
	dataset.hrirSize = 8;
	HrtfField field;
	field.distanceMillimetres = 1000;
	field.azimuthCounts.assign(5, 2);
	field.hrirOffset = 0;
	dataset.fields.push_back(field);
	const std::size_t hrirCount = 10;
	dataset.coefficients.assign(hrirCount * 2 * dataset.hrirSize, 0.0f);
	dataset.delays.assign(hrirCount * 2, 0.0f);
	for (std::size_t hrir = 0; hrir < hrirCount; ++hrir) {
		dataset.coefficients[(hrir * 2 + 0) * dataset.hrirSize + 0] = 0.5f;
		dataset.coefficients[(hrir * 2 + 0) * dataset.hrirSize + 1] = 0.25f;
		dataset.coefficients[(hrir * 2 + 1) * dataset.hrirSize + 0] = 0.25f;
	}
	return dataset;
}

class MemorySystem final : public Elv::Io::System {
public:
	explicit MemorySystem(std::vector<std::byte> bytes) : bytes_(std::move(bytes)) {}
	Elv::Io::Device* open(const char*, Elv::Io::Mode) override { return nullptr; }
	Elv::Io::uDevice openUnique(const char*, Elv::Io::Mode mode,
		std::pmr::memory_resource* memRes) override
	{
		if (mode != Elv::Io::Mode::READ) return nullptr;
		return Elv::Util::pmr_make_unique<Euph::Io::ConstBufferDevice>(memRes, bytes_);
	}
	Elv::Io::sDevice openShared(const char*, Elv::Io::Mode, std::pmr::memory_resource*) override
	{
		return nullptr;
	}
	bool exists(const char*) override { return true; }
	char separator() const override { return '/'; }
	void enumerate(const char*, bool, Elv::Io::System::FilenameCallback) override {}
	void enumerate(const char*, Elv::Io::System::FilesystemCallback) override {}
	bool isDirectory(const char*) override { return false; }
	bool isSymlink(const char*) override { return false; }
	bool isFile(const char*) override { return true; }
	bool mkdir(const char*) override { return false; }
	bool remove(const char*) override { return false; }
private:
	std::vector<std::byte> bytes_;
};

ModificationStream makePlanarStream(float* destination, FrameCount frames,
	ChannelCount channels, SampleRate sampleRate, const float* source = nullptr)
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

TEST_CASE("MHR loader parses MinPHR02 and MinPHR03 datasets through I/O devices",
	"[haruka][audio][hrtf]")
{
	const std::vector<std::byte> legacyBytes = makeMhr02();
	const std::optional<HrtfDataset> legacy = parseMhr(legacyBytes);
	REQUIRE(legacy.has_value());
	CHECK(legacy->sampleRate == SampleRate(48000));
	CHECK(legacy->sampleType == HrtfSampleType::Int16);
	CHECK(legacy->channelLayout == HrtfChannelLayout::Stereo);
	CHECK(legacy->hrirSize == 8u);
	REQUIRE(legacy->fields.size() == 1u);
	CHECK(legacy->fields[0].distanceMillimetres == 1000u);
	CHECK(legacy->fields[0].elevationCount() == 5u);
	CHECK(legacy->fields[0].azimuthCount(0) == 1u);
	CHECK(legacy->fields[0].azimuthCount(1) == 2u);
	CHECK(legacy->getHrirCount() == 8u);
	REQUIRE(legacy->getHrir(0, 0) != nullptr);
	REQUIRE(legacy->getHrir(0, 1) != nullptr);
	CHECK(legacy->getHrir(0, 0)[0] == Catch::Approx(0.5f));
	CHECK(legacy->getHrir(0, 1)[0] == Catch::Approx(0.25f));
	CHECK(legacy->getDelay(0, 0) == Catch::Approx(2.0f));
	CHECK(legacy->getDelay(0, 1) == Catch::Approx(3.0f));

	Euph::Io::ConstBufferDevice device(legacyBytes);
	const std::optional<HrtfDataset> viaDevice = loadMhr(device);
	REQUIRE(viaDevice.has_value());
	CHECK(viaDevice->getHrirCount() == 8u);
	MemorySystem system(legacyBytes);
	const std::optional<HrtfDataset> viaSystem = loadMhr(system, "default-48000.mhr");
	REQUIRE(viaSystem.has_value());
	CHECK(viaSystem->sampleRate == SampleRate(48000));
	CHECK_FALSE(loadMhr(system, nullptr).has_value());
	CHECK_FALSE(loadMhr(system, "").has_value());

	const std::vector<std::byte> currentBytes = makeMhr03Mono();
	const std::optional<HrtfDataset> current = parseMhr(currentBytes);
	REQUIRE(current.has_value());
	CHECK(current->sampleRate == SampleRate(44100));
	CHECK(current->sampleType == HrtfSampleType::Int24);
	CHECK(current->channelLayout == HrtfChannelLayout::Mono);
	CHECK(current->getHrirCount() == 14u);
	REQUIRE(current->getHrir(0, 0) != nullptr);
	CHECK(current->getHrir(0, 0)[0] == Catch::Approx(0.5f).margin(1e-5f));
	CHECK(current->getDelay(0, 0) == Catch::Approx(2.0f));
	CHECK(current->getHrir(0, 1) == nullptr);

	std::vector<std::byte> badMagic = legacyBytes;
	badMagic[0] = std::byte { 'X' };
	CHECK_FALSE(parseMhr(badMagic).has_value());
	std::vector<std::byte> truncated = legacyBytes;
	truncated.resize(24);
	CHECK_FALSE(parseMhr(truncated).has_value());
	std::vector<std::byte> badHrir = legacyBytes;
	badHrir[14] = std::byte { 7 }; // not a multiple of 8
	CHECK_FALSE(parseMhr(badHrir).has_value());
	CHECK_FALSE(parseMhr(std::span<const std::byte>()).has_value());
}

TEST_CASE("HrtfRenderer validates sample rate and renders deterministic/resettable stereo",
	"[haruka][audio][hrtf]")
{
	auto dataset = std::make_shared<HrtfDataset>(makeRendererDataset());
	HrtfRenderer renderer(dataset);
	CHECK_FALSE(renderer.configure(SampleRate(44100), ChannelCount(1), FrameCount(8)));
	CHECK_FALSE(renderer.isConfigured());
	REQUIRE(renderer.configure(SampleRate(48000), ChannelCount(1), FrameCount(8)));
	CHECK(renderer.isConfigured());
	CHECK_FALSE(renderer.configure(SampleRate(48000), ChannelCount(0), FrameCount(8)));
	CHECK_FALSE(renderer.configure(SampleRate(48000), ChannelCount(1), FrameCount(0)));
	REQUIRE(renderer.configure(SampleRate(48000), ChannelCount(1), FrameCount(8)));

	SpatialRenderRequest request;
	request.listener.position = glm::vec3 { 0.0f };
	request.listener.forward = glm::vec3 { 0.0f, 0.0f, -1.0f };
	request.listener.up = glm::vec3 { 0.0f, 1.0f, 0.0f };
	request.source.position = glm::vec3 { 0.0f, 0.0f, -1.0f };
	request.source.gain = 1.0f;

	std::array<float, 8> input {};
	std::array<float, 8> left {};
	std::array<float, 8> right {};
	input[0] = 1.0f;
	REQUIRE(renderer.render(request, input.data(), left.data(), right.data(),
		FrameCount(8)).var == 8u);
	CHECK(left[0] == Catch::Approx(0.5f).margin(1e-5f));
	CHECK(right[0] == Catch::Approx(0.25f).margin(1e-5f));
	CHECK(left[1] == Catch::Approx(0.25f).margin(1e-5f));
	CHECK(right[1] == Catch::Approx(0.0f).margin(1e-5f));
	const std::array<float, 8> firstLeft = left;

	std::fill(input.begin(), input.end(), 0.0f);
	renderer.reset();
	REQUIRE(renderer.render(request, input.data(), left.data(), right.data(),
		FrameCount(8)).var == 8u);
	for (float sample : left) CHECK(sample == Catch::Approx(0.0f).margin(1e-7f));
	for (float sample : right) CHECK(sample == Catch::Approx(0.0f).margin(1e-7f));

	input[0] = 1.0f;
	REQUIRE(renderer.render(request, input.data(), left.data(), right.data(),
		FrameCount(8)).var == 8u);
	CHECK(left == firstLeft);

	HrtfRenderer invalid(nullptr);
	CHECK_FALSE(invalid.configure(SampleRate(48000), ChannelCount(1), FrameCount(8)));
	CHECK_FALSE(invalid.render(request, input.data(), left.data(), right.data(),
		FrameCount(8)).var == 8u);
}

TEST_CASE("LFO, Chorus and Flanger produce deterministic modulated wet output",
	"[haruka][audio][fx]")
{
	CHECK(sampleLfo(FX::LfoWaveform::Sine, 0.0) == Catch::Approx(0.0f).margin(1e-6f));
	CHECK(sampleLfo(FX::LfoWaveform::Sine, 0.25) == Catch::Approx(1.0f).margin(1e-5f));
	CHECK(sampleLfo(FX::LfoWaveform::Triangle, 0.0) == Catch::Approx(-1.0f));
	CHECK(sampleLfo(FX::LfoWaveform::Triangle, 0.5) == Catch::Approx(1.0f));
	CHECK(sampleLfo(FX::LfoWaveform::Saw, 0.0) == Catch::Approx(-1.0f));
	CHECK(sampleLfo(FX::LfoWaveform::Square, 0.0) == Catch::Approx(1.0f));

	FX::Chorus chorus(ChannelCount(1), SampleRate(1000));
	chorus.setDelaySeconds(0.01f);
	chorus.setDepth(0.2f);
	chorus.setRateHz(0.5f);
	chorus.setFeedback(0.1f);
	std::vector<float> block(128, 0.0f);
	block[0] = 1.0f;
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(128),
		ChannelCount(1), SampleRate(1000));
	CHECK_NOTHROW(chorus.process(stream));
	bool nonZero = false;
	for (float sample : block) {
		CHECK(std::isfinite(sample));
		nonZero = nonZero || std::abs(sample) > 1e-7f;
	}
	CHECK(nonZero);
	const std::vector<float> first = block;
	chorus.reset();
	std::fill(block.begin(), block.end(), 0.0f);
	block[0] = 1.0f;
	CHECK_NOTHROW(chorus.process(stream));
	for (std::size_t index = 0; index < block.size(); ++index) {
		CHECK(block[index] == Catch::Approx(first[index]).margin(1e-6f));
	}

	FX::Flanger flanger(ChannelCount(2), SampleRate(1000));
	flanger.setDelaySeconds(0.002f);
	flanger.setDepth(1.0f);
	flanger.setFeedback(-0.25f);
	std::vector<float> stereo(256, 0.0f);
	stereo[0] = 1.0f;
	stereo[128 + 3] = 0.5f;
	ModificationStream stereoStream = makePlanarStream(stereo.data(), FrameCount(128),
		ChannelCount(2), SampleRate(1000));
	CHECK_NOTHROW(flanger.process(stereoStream));
	for (float sample : stereo) CHECK(std::isfinite(sample));
	stereoStream.channels = ChannelCount(1);
	CHECK_THROWS_AS(flanger.process(stereoStream), ChannelCountMismatchError);
}

TEST_CASE("Compressor reduces loud material and applies makeup gain",
	"[haruka][audio][fx]")
{
	FX::Compressor compressor(ChannelCount(1), SampleRate(1000));
	compressor.setThresholdDb(-12.0f);
	compressor.setRatio(4.0f);
	compressor.setAttackSeconds(0.0f);
	compressor.setReleaseSeconds(0.0f);
	std::vector<float> block(16, 1.0f);
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(16),
		ChannelCount(1), SampleRate(1000));
	CHECK_NOTHROW(compressor.process(stream));
	const float expected = std::pow(10.0f, -9.0f / 20.0f);
	for (float sample : block) CHECK(sample == Catch::Approx(expected).margin(1e-3f));

	compressor.setMakeupGain(2.0f);
	compressor.reset();
	std::fill(block.begin(), block.end(), 1.0f);
	CHECK_NOTHROW(compressor.process(stream));
	for (float sample : block) CHECK(sample == Catch::Approx(expected * 2.0f).margin(1e-3f));

	compressor.setThresholdDb(0.0f);
	compressor.setMakeupGain(1.0f);
	compressor.reset();
	std::fill(block.begin(), block.end(), 1.0f);
	CHECK_NOTHROW(compressor.process(stream));
	for (float sample : block) CHECK(sample == Catch::Approx(1.0f).margin(1e-3f));
}

TEST_CASE("Equalizer stays flat by default and shapes bands when boosted",
	"[haruka][audio][fx]")
{
	FX::Equalizer equalizer(ChannelCount(1), SampleRate(48000));
	std::vector<float> block(64, 0.0f);
	block[0] = 1.0f;
	const std::vector<float> original = block;
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(64),
		ChannelCount(1), SampleRate(48000));
	CHECK_NOTHROW(equalizer.process(stream));
	for (std::size_t index = 0; index < block.size(); ++index) {
		CHECK(block[index] == Catch::Approx(original[index]).margin(1e-5f));
	}

	equalizer.setLowBand(12.0f, 200.0f);
	equalizer.setMid1Band(6.0f, 1000.0f, 1.5f);
	equalizer.setMid2Band(-6.0f, 3000.0f, 2.0f);
	equalizer.setHighBand(9.0f, 6000.0f);
	const FX::EqualizerParameters params = equalizer.getParameters();
	CHECK(params.lowGainDb == Catch::Approx(12.0f));
	CHECK(params.mid1CenterHz == Catch::Approx(1000.0f));
	CHECK(params.mid2Q == Catch::Approx(2.0f));
	CHECK(params.highCutoffHz == Catch::Approx(6000.0f));
	std::fill(block.begin(), block.end(), 0.0f);
	block[0] = 1.0f;
	CHECK_NOTHROW(equalizer.process(stream));
	bool differs = false;
	for (std::size_t index = 0; index < block.size(); ++index) {
		CHECK(std::isfinite(block[index]));
		if (std::abs(block[index] - original[index]) > 1e-4f) differs = true;
	}
	CHECK(differs);
	equalizer.reset();
}

TEST_CASE("Distortion and RingModulator produce finite shaped output and reset",
	"[haruka][audio][fx]")
{
	FX::Distortion distortion(ChannelCount(1), SampleRate(8000));
	distortion.setEdge(0.6f);
	distortion.setGain(0.5f);
	distortion.setLowpassCutoffHz(4000.0f);
	distortion.setEqCenterHz(1000.0f);
	distortion.setEqBandwidthHz(2000.0f);
	std::vector<float> block(128, 0.0f);
	for (std::size_t frame = 0; frame < block.size(); ++frame) {
		block[frame] = std::sin(float(frame) * 0.5f) * 0.5f;
	}
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(128),
		ChannelCount(1), SampleRate(8000));
	CHECK_NOTHROW(distortion.process(stream));
	bool nonZero = false;
	for (float sample : block) {
		CHECK(std::isfinite(sample));
		nonZero = nonZero || std::abs(sample) > 1e-6f;
	}
	CHECK(nonZero);
	distortion.reset();

	FX::RingModulator ring(ChannelCount(1), SampleRate(8000));
	ring.setFrequencyHz(440.0f);
	ring.setHighpassCutoffHz(300.0f);
	ring.setWaveform(FX::LfoWaveform::Sine);
	std::fill(block.begin(), block.end(), 0.5f);
	CHECK_NOTHROW(ring.process(stream));
	for (float sample : block) {
		CHECK(std::isfinite(sample));
		CHECK(std::abs(sample) <= 1.0f);
	}
	ring.reset();
	ring.setFrequencyHz(0.0f);
	ring.setHighpassCutoffHz(0.0f);
	std::fill(block.begin(), block.end(), 0.25f);
	CHECK_NOTHROW(ring.process(stream));
	for (float sample : block) CHECK(sample == Catch::Approx(0.0f).margin(1e-6f));
}


TEST_CASE("Reverb exposes density, early/late, ratio, modulation and echo controls",
	"[haruka][audio][reverb]")
{
	FX::Reverb reverb(ChannelCount(1), SampleRate(1000), FX::ReverbPreset::Room);
	std::vector<float> block(512, 0.0f);
	block[0] = 1.0f;
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(512),
		ChannelCount(1), SampleRate(1000));
	CHECK_NOTHROW(reverb.process(stream));
	const std::vector<float> baseline = block;
	for (float sample : block) CHECK(std::isfinite(sample));

	FX::ReverbParameters parameters = reverb.getParameters();
	parameters.density = 0.25f;
	parameters.lateReverbGain = 0.5f;
	parameters.reflectionsDelaySeconds = 0.02f;
	parameters.lateReverbDelaySeconds = 0.01f;
	parameters.decayHfRatio = 0.5f;
	parameters.decayLfRatio = 1.5f;
	parameters.hfReferenceHz = 4000.0f;
	parameters.lfReferenceHz = 200.0f;
	parameters.modulationDepth = 0.5f;
	parameters.modulationTimeSeconds = 0.01f;
	parameters.echoDepth = 0.5f;
	parameters.echoTimeSeconds = 0.05f;
	reverb.setParameters(parameters);
	reverb.reset();
	std::fill(block.begin(), block.end(), 0.0f);
	block[0] = 1.0f;
	CHECK_NOTHROW(reverb.process(stream));
	bool differs = false;
	for (std::size_t index = 0; index < block.size(); ++index) {
		CHECK(std::isfinite(block[index]));
		if (std::abs(block[index] - baseline[index]) > 1e-5f) differs = true;
	}
	CHECK(differs);

	reverb.reset();
	std::fill(block.begin(), block.end(), 0.0f);
	CHECK_NOTHROW(reverb.process(stream));
	for (float sample : block) CHECK(sample == Catch::Approx(0.0f).margin(1e-7f));

	const FX::ReverbParameters clamped = [&]() {
		FX::ReverbParameters wild;
		wild.density = 9.0f;
		wild.decayHfRatio = 9.0f;
		wild.echoDepth = -3.0f;
		reverb.setParameters(wild);
		return reverb.getParameters();
	}();
	CHECK(clamped.density == Catch::Approx(1.0f));
	CHECK(clamped.decayHfRatio == Catch::Approx(2.0f));
	CHECK(clamped.echoDepth == Catch::Approx(0.0f));
}

TEST_CASE("Echo two-tap mode pans the alternating taps according to spread",
	"[haruka][audio][echo]")
{
	FX::Echo echo(ChannelCount(2), SampleRate(1000), 1.0f);
	CHECK_FALSE(echo.isTwoTapEnabled());
	echo.setTwoTapEnabled(true);
	CHECK(echo.isTwoTapEnabled());
	echo.setDelaySeconds(0.01f);
	echo.setLrDelaySeconds(0.01f);
	echo.setFeedback(0.0f);
	echo.setDamping(0.0f);
	echo.setSpread(1.0f);
	std::vector<float> block(128, 0.0f);
	block[0] = 1.0f;
	block[64] = 1.0f;
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(64),
		ChannelCount(2), SampleRate(1000));
	CHECK_NOTHROW(echo.process(stream));
	CHECK(block[10] == Catch::Approx(1.0f).margin(1e-5f));
	CHECK(block[64 + 10] == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(block[20] == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(block[64 + 20] == Catch::Approx(1.0f).margin(1e-5f));

	echo.setSpread(-1.0f);
	echo.reset();
	std::fill(block.begin(), block.end(), 0.0f);
	block[0] = 1.0f;
	block[64] = 1.0f;
	CHECK_NOTHROW(echo.process(stream));
	CHECK(block[10] == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(block[64 + 10] == Catch::Approx(1.0f).margin(1e-5f));
	CHECK(block[20] == Catch::Approx(1.0f).margin(1e-5f));
	CHECK(block[64 + 20] == Catch::Approx(0.0f).margin(1e-5f));
}

TEST_CASE("AudioScene supports listener gain, source-relative, cone HF, air and room rolloff",
	"[haruka][audio][spatial]")
{
	AudioScene scene;
	ListenerPose listener;
	listener.position = glm::vec3 { 1.0f, 0.0f, 0.0f };
	listener.forward = glm::vec3 { 0.0f, 0.0f, -1.0f };
	listener.up = glm::vec3 { 0.0f, 1.0f, 0.0f };
	listener.gain = 0.5f;
	scene.setListener(listener);
	VoiceParameters relative;
	relative.distanceModel = DistanceModel::None;
	relative.sourceRelative = true;
	relative.gain = 1.0f;
	const std::uint64_t front = scene.playActorVoice(1u, 1u, glm::vec3 { 0.0f, 0.0f, -1.0f },
		relative);
	REQUIRE(front != 0u);
	CHECK(scene.sourcePositionOf(front) == glm::vec3 { 1.0f, 0.0f, -1.0f });
	CHECK(scene.panOf(front) == Catch::Approx(0.0f));
	CHECK(scene.gainOf(front) == Catch::Approx(0.5f));

	VoiceParameters right = relative;
	const std::uint64_t rightSerial = scene.playActorVoice(2u, 1u,
		glm::vec3 { 1.0f, 0.0f, 0.0f }, right);
	CHECK(scene.sourcePositionOf(rightSerial) == glm::vec3 { 2.0f, 0.0f, 0.0f });
	CHECK(scene.panOf(rightSerial) == Catch::Approx(1.0f));

	VoiceParameters cone;
	cone.distanceModel = DistanceModel::None;
	cone.direction = glm::vec3 { 1.0f, 0.0f, 0.0f };
	cone.coneInnerAngle = 60.0f;
	cone.coneOuterAngle = 120.0f;
	cone.coneOuterGain = 0.1f;
	cone.coneOuterGainHF = 0.25f;
	const std::uint64_t coneSerial = scene.playActorVoice(3u, 1u, glm::vec3 { 0.0f }, cone);
	listener.position = glm::vec3 { 10.0f, 0.0f, 0.0f };
	scene.setListener(listener);
	CHECK(scene.coneGainOf(coneSerial) == Catch::Approx(1.0f));
	CHECK(scene.coneGainHFOf(coneSerial) == Catch::Approx(1.0f));
	listener.position = glm::vec3 { -10.0f, 0.0f, 0.0f };
	scene.setListener(listener);
	CHECK(scene.coneGainOf(coneSerial) == Catch::Approx(0.1f));
	CHECK(scene.coneGainHFOf(coneSerial) == Catch::Approx(0.25f));
	VoiceParameters noAuto = cone;
	noAuto.directFilterGainHFAuto = false;
	const std::uint64_t noAutoSerial = scene.playActorVoice(4u, 1u, glm::vec3 { 0.0f },
		noAuto);
	CHECK(scene.coneGainHFOf(noAutoSerial) == Catch::Approx(1.0f));

	VoiceParameters air;
	air.distanceModel = DistanceModel::None;
	air.airAbsorptionFactor = 1.0f;
	air.referenceDistance = 1.0f;
	air.roomRolloffFactor = 1.0f;
	listener.position = glm::vec3 { 2.0f, 0.0f, 0.0f };
	scene.setListener(listener);
	const std::uint64_t airSerial = scene.playActorVoice(5u, 1u, glm::vec3 { 0.0f }, air);
	CHECK(scene.distanceOf(airSerial) == Catch::Approx(2.0f));
	CHECK(scene.airAbsorptionGainHFOf(airSerial) == Catch::Approx(std::pow(0.994f, 2.0f)));
	scene.setMetresPerUnit(2.0f);
	CHECK(scene.metresPerUnit() == Catch::Approx(2.0f));
	CHECK(scene.airAbsorptionGainHFOf(airSerial) == Catch::Approx(std::pow(0.994f, 4.0f)));
	CHECK(scene.roomRolloffGainOf(airSerial) == Catch::Approx(0.5f));
	scene.setMetresPerUnit(0.0f);
	CHECK(scene.metresPerUnit() == Catch::Approx(2.0f));

	AcousticQuery query = makeAcousticQuery(scene, airSerial);
	CHECK(query.position == glm::vec3 { 0.0f });
	CHECK(query.distance == Catch::Approx(2.0f));
	CHECK(query.airAbsorptionFactor == Catch::Approx(1.0f));
	CHECK(query.roomRolloffFactor == Catch::Approx(1.0f));
	CHECK(query.metresPerUnit == Catch::Approx(2.0f));
	AcousticResponse response;
	response.directGainHF = 0.75f;
	response.reflectionGain = 0.5f;
	response.pathCount = 1;
	response.paths[0].delaySeconds = 0.01f;
	response.paths[0].gain = 0.25f;
	CHECK(response.directGainHF == Catch::Approx(0.75f));
	CHECK(response.pathCount == 1u);
	CHECK(response.paths[0].gain == Catch::Approx(0.25f));
}

TEST_CASE("Impulse generators expose selectable windows and biquads support double state",
	"[haruka][audio][filter]")
{
	auto blackman = FX::createLowpassFilter(SampleRate(48000), SampleRate(1000), true,
		FX::ImpulseWindow::Blackman);
	auto hamming = FX::createLowpassFilter(SampleRate(48000), SampleRate(1000), true,
		FX::ImpulseWindow::Hamming);
	auto hann = FX::createLowpassFilter(SampleRate(48000), SampleRate(1000), true,
		FX::ImpulseWindow::Hann);
	auto kaiser = FX::createLowpassFilter(SampleRate(48000), SampleRate(1000), true,
		FX::ImpulseWindow::Kaiser, 6.0f);
	auto kaiserTight = FX::createLowpassFilter(SampleRate(48000), SampleRate(1000), true,
		FX::ImpulseWindow::Kaiser, 12.0f);
	REQUIRE(blackman != nullptr);
	REQUIRE(hamming != nullptr);
	REQUIRE(hann != nullptr);
	REQUIRE(kaiser != nullptr);
	REQUIRE(kaiserTight != nullptr);
	CHECK(blackman->getFrameCount() == hamming->getFrameCount());
	CHECK(blackman->getChannel(ChannelIndex(0))[0]
		!= Catch::Approx(hamming->getChannel(ChannelIndex(0))[0]).margin(1e-7f));
	CHECK(kaiser->getChannel(ChannelIndex(0))[0]
		!= Catch::Approx(kaiserTight->getChannel(ChannelIndex(0))[0]).margin(1e-7f));
	for (std::size_t index = 0; index < blackman->getFrameCount().var; ++index) {
		CHECK(std::isfinite(blackman->getChannel(ChannelIndex(0))[index]));
		CHECK(std::isfinite(kaiser->getChannel(ChannelIndex(0))[index]));
	}
	CHECK(FX::createHighpassFilter(SampleRate(48000), SampleRate(1000), true,
		FX::ImpulseWindow::Kaiser) != nullptr);
	CHECK(FX::createBandpassFilter(SampleRate(48000), SampleRate(500), SampleRate(2000), true,
		FX::ImpulseWindow::Hamming) != nullptr);
	CHECK(FX::createBandrejectFilter(SampleRate(48000), SampleRate(500), SampleRate(2000), true,
		FX::ImpulseWindow::Hann) != nullptr);

	FX::BiquadFilter precise(ChannelCount(1), SampleRate(48000), FX::BiquadType::Lowpass,
		SampleRate(2000), 8.0f, 0.0f, std::pmr::get_default_resource(), true);
	CHECK(precise.isDoublePrecision());
	std::vector<float> block(64, 0.0f);
	block[0] = 1.0f;
	ModificationStream stream = makePlanarStream(block.data(), FrameCount(64),
		ChannelCount(1), SampleRate(48000));
	CHECK_NOTHROW(precise.process(stream));
	for (float sample : block) CHECK(std::isfinite(sample));
	precise.setDoublePrecision(false);
	CHECK_FALSE(precise.isDoublePrecision());
	std::fill(block.begin(), block.end(), 0.0f);
	block[0] = 1.0f;
	CHECK_NOTHROW(precise.process(stream));
	for (float sample : block) CHECK(std::isfinite(sample));
}

TEST_CASE("AudioAccelerator seam exposes factories with a safe null provider",
	"[haruka][audio][accelerator]")
{
	NullAudioAccelerator nullProvider;
	CHECK_FALSE(nullProvider.isAvailable());
	CHECK(std::string_view(nullProvider.name()) == "none");
	CHECK(nullProvider.createBinauralRenderer() == nullptr);
	CHECK(nullProvider.createGeometricAcoustics() == nullptr);
	CHECK(nullProvider.createEffect("volterra") == nullptr);

	class TestProvider final : public AudioAccelerator {
	public:
		bool isAvailable() const noexcept override { return true; }
		const char* name() const noexcept override { return "test"; }
		std::unique_ptr<BinauralRenderer> createBinauralRenderer() override { return nullptr; }
		std::unique_ptr<GeometricAcoustics> createGeometricAcoustics() override
		{
			return std::make_unique<NullGeometricAcoustics>();
		}
		std::unique_ptr<Effect> createEffect(const char* effectId) override
		{
			if (effectId != nullptr && std::string_view(effectId) == "ring")
				return std::make_unique<FX::RingModulator>(ChannelCount(1), SampleRate(1000));
			return nullptr;
		}
	};
	TestProvider provider;
	CHECK(provider.isAvailable());
	CHECK(std::string_view(provider.name()) == "test");
	CHECK(provider.createGeometricAcoustics() != nullptr);
	auto effect = provider.createEffect("ring");
	REQUIRE(effect != nullptr);
	CHECK(provider.createEffect("unknown") == nullptr);
}


