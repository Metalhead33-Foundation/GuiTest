#ifndef HRKHRTFRENDERER_HPP
#define HRKHRTFRENDERER_HPP
/**
 * @file HrkHrtfRenderer.hpp
 * @brief `BinauralRenderer` implementation backed by a parsed `.mhr` HRTF dataset.
 *
 * `HrtfRenderer` turns a `HrtfDataset` into the host-supplied HRTF seam: it
 * transforms the listener-relative source direction into azimuth/elevation,
 * interpolates the nearest HRIRs (and their propagation delays), and convolves
 * the mono/downmixed source block per ear. The dataset's sample rate must match
 * the stream rate in `configure`; no implicit resampling is done here.
 *
 * The renderer carries per-ear FIR history and delay-line state, so one
 * instance belongs to one source/voice unless its output is deliberately
 * shared. `render()` does not allocate and is safe to call from the audio pull
 * path once `configure` succeeded.
 *
 * @section hrkhrtfrenderer_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | HRIR data and format | `HrtfDataset` / `parseMhr()` | no second HRTF parser |
 * | Graph orientation | `ListenerPose` `glm::vec3` basis | no second vector type |
 * | Binaural contract | `BinauralRenderer` seam and `BinauralPanner` | no parallel renderer interface |
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/Advanced/HrkSpatialRenderer.hpp>
#include <Haruka/IO/HrHrtfDataset.hpp>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <vector>

namespace Hrk {

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(HrtfRenderer)

/**
 * @brief HRTF/binaural renderer driven by a `MinPHR02`/`MinPHR03` dataset.
 *
 * Direction mapping: azimuth is clockwise from the listener's forward axis
 * (0° front, 90° right); elevation runs from -90° (bottom) to +90° (top), matching
 * OpenAL Soft's elevation rows. Multi-channel input is averaged to mono before
 * the ear HRIRs; the renderer applies `request.source.gain` and leaves pitch/Doppler
 * resampling to the graph.
 */
class MH_HARUKA_API HrtfRenderer final : public BinauralRenderer {
private:
	std::shared_ptr<const HrtfDataset> dataset;
	std::pmr::memory_resource* memoryResource = std::pmr::get_default_resource();
	SampleRate configuredRate { 0 };
	ChannelCount configuredInputChannels { 0 };
	FrameCount configuredMaxBlockFrames { 0 };
	bool configured = false;
	std::pmr::vector<float> leftHistory;
	std::pmr::vector<float> rightHistory;
	std::pmr::vector<float> leftDelayLine;
	std::pmr::vector<float> rightDelayLine;
	std::pmr::vector<float> leftHrir;
	std::pmr::vector<float> rightHrir;
	std::size_t leftHistoryPosition = 0;
	std::size_t rightHistoryPosition = 0;
	std::size_t leftDelayPosition = 0;
	std::size_t rightDelayPosition = 0;
	void sampleDirection(const SpatialRenderRequest& request, float& leftDelay,
		float& rightDelay) noexcept;
	float convolveEar(float* history, std::size_t& position, const float* hrir,
		std::size_t hrirSize, float sample) noexcept;
	float delayedEar(float* line, std::size_t& position, float delaySamples,
		float sample) noexcept;
public:
	/**
	 * @brief Creates a renderer around an immutable HRTF dataset.
	 * @param dataset Parsed dataset to use; null leaves the renderer unusable.
	 * @param memRes Memory resource for per-ear state.
	 */
	explicit HrtfRenderer(std::shared_ptr<const HrtfDataset> dataset,
		std::pmr::memory_resource* memRes = std::pmr::get_default_resource()) noexcept;

	/**
	 * @brief Configures per-ear state for the stream.
	 * @param sampleRate Stream sample rate; must equal the dataset's rate.
	 * @param inputChannels Interleaved input channel count; must be non-zero.
	 * @param maxBlockFrames Maximum frames per render call; must be non-zero.
	 * @return True when the dataset is valid and the format was accepted.
	 */
	bool configure(SampleRate sampleRate, ChannelCount inputChannels,
		FrameCount maxBlockFrames) override;

	/** @brief Clears per-ear FIR history and propagation delay lines. */
	void reset() override;

	/**
	 * @brief Spatializes one block through the dataset's nearest/interpolated HRIR.
	 * @param request Listener and source state for this block.
	 * @param input Interleaved input samples (`frames * inputChannels` floats).
	 * @param left Left-ear destination plane (`frames` floats).
	 * @param right Right-ear destination plane (`frames` floats).
	 * @param frames Number of frames to render.
	 * @return Frames written, or 0 when unconfigured or given a null buffer.
	 */
	FrameCount render(const SpatialRenderRequest& request, const float* input,
		float* left, float* right, FrameCount frames) override;

	/** @brief Returns the dataset this renderer was built around. */
	[[nodiscard]] const HrtfDataset* getDataset() const noexcept { return dataset.get(); }
	/** @brief Returns true after a successful @ref configure call. */
	[[nodiscard]] bool isConfigured() const noexcept { return configured; }
};

} // namespace Hrk
#endif // HRKHRTFRENDERER_HPP
