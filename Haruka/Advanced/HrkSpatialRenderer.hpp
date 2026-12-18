#ifndef HRKSPATIALRENDERER_HPP
#define HRKSPATIALRENDERER_HPP
/**
 * @file HrkSpatialRenderer.hpp
 * @brief Host-supplied HRTF/binaural renderer seam and its Playable adapter.
 *
 * `BinauralRenderer` is the extension point for HRTF processing: an embedder implements
 * its own head-related transfer function, ambisonic decoder or any other binaural DSP and
 * attaches it to a `BinauralPanner` node. The panner pulls its wrapped source, hands the
 * block plus listener/source state to the renderer and writes the stereo binaural result,
 * so no graph surgery is needed to replace the parametric panning path.
 *
 * The renderer is stateful and non-owning; it must be configured before `render()` is
 * called and must not allocate in `render()`.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/Advanced/HrAudioScene.hpp>
#include <Haruka/Core/HrkProxyPlayable.hpp>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <vector>

namespace Hrk {

/** @brief Listener-relative source state handed to a @ref BinauralRenderer. */
struct SpatialSourceState {
	AudioActorId actor = 0;                 ///< Actor identity.
	std::uint32_t sound = 0;                ///< Sound identity.
	glm::vec3 position { 0.0f };            ///< World-space source position.
	glm::vec3 velocity { 0.0f };            ///< World-space source velocity.
	glm::vec3 direction { 0.0f, 0.0f, -1.0f }; ///< Source orientation.
	float gain = 1.0f;                      ///< Linear gain the renderer should apply.
	float pitch = 1.0f;                     ///< Base playback pitch multiplier.
	float dopplerPitch = 1.0f;              ///< Doppler frequency ratio.
};

/** @brief Complete per-block request passed to a @ref BinauralRenderer. */
struct SpatialRenderRequest {
	ListenerPose listener;      ///< Listener pose and velocity.
	SpatialSourceState source;  ///< Source state to spatialize.
};

/**
 * @brief Builds a render request from a scene voice.
 * @param scene Scene to query.
 * @param serial Voice serial returned by @ref AudioScene::playActorVoice.
 * @return Listener/source state with `gain` from @ref AudioScene::gainOf and Doppler from
 *         @ref AudioScene::dopplerPitchOf; an unknown serial produces zero gain.
 */
[[nodiscard]] MH_HARUKA_API SpatialRenderRequest makeSpatialRenderRequest(const AudioScene& scene,
	std::uint64_t serial);

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(BinauralRenderer)

/** @brief Abstract host-supplied HRTF or binaural processing seam. */
class MH_HARUKA_API BinauralRenderer {
public:
	/** @brief Releases the renderer through the base interface. */
	virtual ~BinauralRenderer() = default;

	/**
	 * @brief Configures the renderer for a stream format.
	 * @param sampleRate Stream sample rate in Hz.
	 * @param inputChannels Number of interleaved input channels.
	 * @param maxBlockFrames Maximum frames passed to one @ref render call.
	 * @return True when the renderer can process this format.
	 */
	virtual bool configure(SampleRate sampleRate, ChannelCount inputChannels,
		FrameCount maxBlockFrames) = 0;

	/** @brief Clears all per-source filter, delay and HRTF history. */
	virtual void reset() = 0;

	/**
	 * @brief Spatializes one block into left/right planar output.
	 * @param request Listener and source state for this block.
	 * @param input Interleaved source samples (`frames * inputChannels` floats).
	 * @param left Left-ear destination plane (`frames` floats).
	 * @param right Right-ear destination plane (`frames` floats).
	 * @param frames Number of frames requested; never larger than the configured maximum.
	 * @return Frames written; may be short, and 0 means no output was produced.
	 */
	virtual FrameCount render(const SpatialRenderRequest& request, const float* input,
		float* left, float* right, FrameCount frames) = 0;
};

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(BinauralPanner)

/**
 * @brief Playable node that pulls a source through a host-supplied @ref BinauralRenderer.
 *
 * The output is always stereo; interleaved and channel-planar output requests are both
 * supported. The input is pulled as interleaved frames matching the constructor's
 * @ref getInputChannels(), up to @ref getBufferSize() frames per call.
 */
class MH_HARUKA_API BinauralPanner : public ProxyPlayable {
private:
	ChannelCount inputChannels;
	SampleRate sampleRate;
	FrameCount bufferSize;
	std::pmr::vector<float> inputBuffer;
	std::pmr::vector<float> leftBuffer;
	std::pmr::vector<float> rightBuffer;
	SpatialRenderRequest request;
	BinauralRenderer* renderer = nullptr;
	bool rendererReady = false;
public:
	/**
	 * @brief Creates a binaural panner with fixed input format and scratch capacity.
	 * @param inputChannels Channel count of the wrapped source stream.
	 * @param sampleRate Sample rate of the stream.
	 * @param bufferSize Maximum frames processed per output call.
	 * @param memRes Memory resource for scratch buffers.
	 */
	explicit BinauralPanner(ChannelCount inputChannels, SampleRate sampleRate,
		FrameCount bufferSize, std::pmr::memory_resource* memRes = std::pmr::get_default_resource());

	/** @brief Pulls the source, renders through the installed renderer, and writes stereo output. */
	FrameCount outputTo(Output& output) override;

	/**
	 * @brief Installs a non-owning renderer and configures it for this panner's format.
	 * @param newRenderer Renderer to use; null clears the seam.
	 * @return True when the renderer accepted the format, or when clearing to null.
	 */
	bool setRenderer(BinauralRenderer* newRenderer);

	/** @brief Returns the installed renderer, or null. */
	[[nodiscard]] BinauralRenderer* getRenderer() const noexcept { return renderer; }
	/** @brief Returns true after @ref setRenderer succeeded for a non-null renderer. */
	[[nodiscard]] bool isRendererReady() const noexcept { return rendererReady; }

	/** @brief Replaces the listener/source state used by subsequent output calls. */
	void setRequest(const SpatialRenderRequest& newRequest) noexcept { request = newRequest; }
	/** @brief Returns the current listener/source state. */
	[[nodiscard]] const SpatialRenderRequest& getRequest() const noexcept { return request; }

	/** @brief Returns the input channel count expected from the wrapped source. */
	[[nodiscard]] ChannelCount getInputChannels() const noexcept { return inputChannels; }
	/** @brief Returns the stream sample rate. */
	[[nodiscard]] SampleRate getSampleRate() const noexcept { return sampleRate; }
	/** @brief Returns the maximum frames processed per call. */
	[[nodiscard]] FrameCount getBufferSize() const noexcept { return bufferSize; }

	/** @brief Clears the renderer's state when one is installed and ready. */
	void reset();
};

} // namespace Hrk
#endif // HRKSPATIALRENDERER_HPP

