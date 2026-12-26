#ifndef KLDHAL_HPP
#define KLDHAL_HPP
/**
 * @file KldHal.hpp
 * @brief Public Kaldi HAL version, capability, and status contract.
 *
 * Backend-specific discovery belongs behind the backend implementation. Public
 * callers see the normalized `HalCapabilities` snapshot and portable
 * `HalStatus` values, not API-specific extension names, feature structs, or
 * driver error objects.
 */
#include <cstdint>
#include <Kaldi/KaldiOperation.hpp>

namespace Kld {

/**
 * @brief Semantic version of the public Kaldi HAL contract.
 *
 * Major versions may change required command semantics. Minor versions add
 * compatible optional or additive surface area. Patch versions clarify the
 * contract without changing the command vocabulary.
 */
struct HalVersion {
	/** @brief Incompatible contract generation. */
	uint16_t major = 0;
	/** @brief Backward-compatible contract extension level. */
	uint16_t minor = 0;
	/** @brief Clarification or bug-fix revision. */
	uint16_t patch = 0;
};

/** @brief Version tag for the first stable Kaldi graphics HAL contract. */
inline constexpr HalVersion KaldiHalVersion1_0 { 1, 0, 0 };

/**
 * @brief Version tag for the first additive extension of the HAL contract.
 *
 * 1.1 adds only optional surface area, so a 1.1 consumer degrades cleanly on a
 * 1.0 backend: explicit swapchain objects, a capability flag for them, and the
 * backend-reserved handle range that reports backend-owned framebuffers back to
 * the caller.
 */
inline constexpr HalVersion KaldiHalVersion1_1 { 1, 1, 0 };

/**
 * @brief Version tag for the second additive extension of the HAL contract.
 *
 * 1.2 adds @ref HalCapabilities::clipSpaceYAxis, which names the direction of the
 * positive y axis in normalized device coordinates. It is additive: a 1.1
 * consumer that ignores it keeps working, because a backend that does not report
 * 1.2 leaves the field at its zero value (`Up`, the OpenGL/Direct3D convention).
 */
inline constexpr HalVersion KaldiHalVersion1_2 { 1, 2, 0 };

/**
 * @brief Version tag for the third additive extension of the HAL contract.
 *
 * 1.3 adds @ref HalCapabilities::supportsTessellation, the one capability the tessellation
 * commands (`OpDrawPatches`, `OpCreatePipeline::patchControlPoints`) still left unanswerable: a
 * renderer could record the draw but had no way to ask whether the device has the stages.
 */
inline constexpr HalVersion KaldiHalVersion1_3 { 1, 3, 0 };

/**
 * @brief Version tag for the fourth additive extension of the HAL contract.
 *
 * 1.4 adds @ref HalCapabilities::presentationFormat and
 * @ref HalCapabilities::supportsTenBitStorageImage, the two facts a caller needs before it can
 * promise a 10-bit output: which texel format the default framebuffer presents with, and whether
 * `RGB10A2U` may be written through a storage image on this device. Both are additive: a 1.3
 * consumer that ignores them keeps the 8-bit defaults (`INVALID` and `false`).
 */
inline constexpr HalVersion KaldiHalVersion1_4 { 1, 4, 0 };

/**
 * @brief Version tag for the fifth additive extension of the HAL contract.
 *
 * 1.5 adds @ref HalCapabilities::timestampPeriodNs (nanoseconds per GPU
 * timestamp tick for portable `QueryType::Timestamp` conversion), the
 * @ref timestampTicksToNanoseconds helper, and the @ref GpuMemoryTelemetry
 * snapshot returned by `Device::queryMemoryTelemetry()`. All additions are
 * additive and zero-initialized.
 */
inline constexpr HalVersion KaldiHalVersion1_5 { 1, 5, 0 };

/**
 * @brief Version tag for the sixth additive extension of the HAL contract.
 *
 * 1.6 adds tile-local input attachment metadata (`RenderPassSubpass::inputAttachmentIndices`,
 * `InputAttachmentBindingLayout`, `HalCapabilities::supportsInputAttachments`,
 * `HalCapabilities::maxInputAttachments`) and time-sliced/transfer-queue staging upload controls
 * (`StagingUploadBudget`, `StagingUploadStats`, `HalCapabilities::supportsAsyncTransferQueue`).
 */
inline constexpr HalVersion KaldiHalVersion1_6 { 1, 6, 0 };

/**
 * @brief Direction of the positive y axis in normalized device coordinates.
 *
 * `OpSetViewport` uses the OpenGL convention for the viewport *rectangle*: `y` is
 * measured from the bottom of the framebuffer, and backends translate that to
 * their own window-space origin. The clip-space **y direction** is a different
 * question, and the graphics APIs genuinely disagree:
 *
 * | API | y = +1 in NDC is | Value |
 * |---|---|---|
 * | OpenGL / OpenGL ES | the top of the framebuffer | @ref ClipSpaceYAxis::Up |
 * | Direct3D 11 / 12 | the top of the framebuffer | @ref ClipSpaceYAxis::Up |
 * | Vulkan | the bottom of the framebuffer | @ref ClipSpaceYAxis::Down |
 *
 * A renderer that builds clip-space positions itself (a 2D UI whose vertices are
 * pixels, or a projection matrix) **must** consult this instead of assuming one
 * convention: without it, the same vertex data renders vertically flipped on one
 * of the backends. Vulkan's inverted axis is the reason "one shader for every
 * backend" projects need this flag.
 */
/** @brief Compressed texture families, as bits in @ref HalCapabilities::compressedFormats. */
enum CompressedFormat : uint32_t {
	CompressedNone = 0,
	CompressedBC = 1u << 0,   /**< BC1-BC7 (S3TC/BPTC): desktop. */
	CompressedETC = 1u << 1,  /**< ETC1/ETC2/EAC: GLES 3.0 up. */
	CompressedASTC = 1u << 2, /**< ASTC LDR: mobile and Apple. */
	CompressedPVRTC = 1u << 3 /**< PVRTC: PowerVR only. */
};

/**
 * @brief True when @p format is in the reported families.
 * @param compressedFamilies @ref HalCapabilities::compressedFormats.
 * @param format One @ref CompressedFormat bit.
 */
inline constexpr bool supportsCompressedFormat(uint32_t compressedFamilies,
					      CompressedFormat format) noexcept
{
	return (compressedFamilies & static_cast<uint32_t>(format)) != 0;
}

/** @brief Present modes supported by a backend surface, as bits in @ref HalCapabilities::supportedPresentModes. */
enum PresentModeFlags : uint32_t {
	PresentModeFlagNone = 0,
	PresentModeFlagFifo = 1u << 0,      /**< Vertical-sync FIFO pacing. */
	PresentModeFlagImmediate = 1u << 1, /**< Uncapped immediate presentation. */
	PresentModeFlagMailbox = 1u << 2    /**< Low-latency triple-buffered mailbox. */
};

/**
 * @brief True when @p mode is advertised in @p presentModeMask.
 * @param presentModeMask @ref HalCapabilities::supportedPresentModes.
 * @param mode Requested @ref PresentMode.
 * @return True if the bit matching @p mode is set.
 */
inline constexpr bool supportsPresentMode(uint32_t presentModeMask, PresentMode mode) noexcept
{
	uint32_t bit = PresentModeFlagNone;
	switch (mode) {
		case PresentMode::Fifo: bit = PresentModeFlagFifo; break;
		case PresentMode::Immediate: bit = PresentModeFlagImmediate; break;
		case PresentMode::Mailbox: bit = PresentModeFlagMailbox; break;
	}
	return (presentModeMask & bit) != 0;
}

enum class ClipSpaceYAxis : uint8_t {
	/** @brief NDC `y = +1` is the top of the framebuffer (OpenGL, Direct3D). */
	Up,
	/** @brief NDC `y = +1` is the bottom of the framebuffer (Vulkan). */
	Down
};

/**
 * @brief Baseline capabilities exposed by a backend after private probing.
 *
 * Backend-specific checks, such as OpenGL extension enumeration or Vulkan
 * feature queries, stay inside backend initialization. This struct is the
 * portable result consumed by higher layers.
 *
 * A conforming v1.0 backend supports the baseline command vocabulary advertised
 * by @ref KaldiHalVersion1_0 or reports `HalStatus`Code::UnsupportedBaseline
 * during initialization. Limits describe what the backend can support portably;
 * higher layers should plan work against these numbers rather than backend
 * extension details.
 */
struct HalCapabilities {
	/** @brief HAL contract version implemented by the backend. */
	HalVersion version = KaldiHalVersion1_0;
	/** @brief Maximum supported 1D texture width in texels. */
	uint32_t maxTexture1DSize = 0;
	/** @brief Maximum supported 2D texture width or height in texels. */
	uint32_t maxTexture2DSize = 0;
	/** @brief Maximum supported 3D texture width, height, or depth in texels. */
	uint32_t maxTexture3DSize = 0;
	/** @brief Maximum supported layers in a 2D texture array. */
	uint32_t maxTextureArrayLayers = 0;
	/** @brief Maximum supported cube-map face size in texels. */
	uint32_t maxCubeMapSize = 0;
	/** @brief Maximum supported sample count for multisampled images. */
	uint32_t maxSamples = 0;
	/** @brief Maximum color attachments usable in a framebuffer/render pass. */
	uint32_t maxColorAttachments = 0;
	/** @brief Maximum vertex attributes in a vertex descriptor. */
	uint32_t maxVertexAttributes = 0;
	/** @brief Maximum concurrently bound vertex buffers. */
	uint32_t maxVertexBuffers = 0;
	/** @brief Maximum sampled texture binding slots. */
	uint32_t maxSampledTextureBindings = 0;
	/** @brief Maximum sampler binding slots. */
	uint32_t maxSamplerBindings = 0;
	/** @brief Maximum uniform buffer binding slots. */
	uint32_t maxUniformBufferBindings = 0;
	/** @brief Maximum storage buffer binding slots. */
	uint32_t maxStorageBufferBindings = 0;
	/** @brief Maximum storage image binding slots. */
	uint32_t maxStorageImageBindings = 0;
	/** @brief Maximum frames the backend may keep in flight. */
	uint32_t maxFramesInFlight = 0;
	/** @brief Compressed texture families the device can sample, as bits of @ref CompressedFormat. */
	uint32_t compressedFormats = 0;
	/** @brief True when compute pipelines and dispatch commands are supported. */
	bool supportsCompute = false;
	/** @brief True when indirect draw and dispatch commands are supported. */
	bool supportsIndirectDraw = false;
	/** @brief True when timestamp and occlusion query-pool operations are supported. */
	bool supportsQueries = false;
	/** @brief True when debug labels and markers are consumed by the backend. */
	bool supportsDebugLabels = false;
	/** @brief True when compressed texture payload commands are supported. */
	bool supportsTextureCompression = false;
	/** @brief True when buffer/image/query readback callbacks are supported. */
	bool supportsReadback = false;
	/** @brief True when storage buffer and storage image bindings are supported. */
	bool supportsStorageResources = false;
	/** @brief True when multisampled image resolve commands are supported. */
	bool supportsMultisampleResolve = false;
	/**
	 * @brief True when explicit swapchain objects (HAL 1.1) are honoured.
	 *
	 * A false value means `Opcode`::CreateSwapchain answers
	 * `HalStatus`Code::UnsupportedBaseline and callers must stay on the
	 * default-frame path (`BeginFrame`/`EndFrame`/`Present` with
	 * @ref DefaultFramebuffer). A true value additionally promises that
	 * @ref SwapchainAcquireInfo reports a usable framebuffer handle, so an
	 * acquire callback is enough to start drawing into the acquired image.
	 */
	bool supportsExplicitSwapchains = false;
	/**
	 * @brief Direction of the positive y axis in clip space (HAL 1.2).
	 *
	 * Zero-initialised to @ref ClipSpaceYAxis::Up, the OpenGL/Direct3D
	 * convention, so consumers that never see a probed Vulkan device keep the
	 * pre-1.2 assumption. Vulkan backends report @ref ClipSpaceYAxis::Down; see
	 * @ref ClipSpaceYAxis for why a renderer must not hard-code either value.
	 */
	ClipSpaceYAxis clipSpaceYAxis = ClipSpaceYAxis::Up;
	/**
	 * @brief True when patch-list draws run a hull/domain tessellator.
	 *
	 * `OpDrawPatches` is in the vocabulary either way, so a caller can always *record* one; this flag
	 * says whether the device behind it has the tessellation stages. OpenGL 4.0 and OpenGL ES 3.2
	 * have them in core, Vulkan 1.0 reports them as the optional `tessellationShader` feature, and
	 * every Direct3D feature level from 11_0 up has them - so a backend that cannot promise the
	 * stages answers `HalStatus`Code::UnsupportedBaseline during initialization instead.
	 */
	bool supportsTessellation = false;
	/**
	 * @brief The texel format of the default framebuffer the backend presents with (HAL 1.4).
	 *
	 * `INVALID` means the backend does not report one - treat it as `RGBA8U`, the 8-bit default.
	 * `RGB10A2U` is a 10-bit presentation: the backend's swapchain carries ten bits per colour
	 * channel. A renderer's final target and its dither quantisation should match this format, so
	 * that the dither step is one step of the display rather than one step of a wider target
	 * (`GradeSettings::ditherDepth` on the Lotte side).
	 *
	 * The answer reflects the device's configuration: a backend asks for a 10-bit presentation
	 * only when the creation request allowed it (`DeviceConfig::tenBitOutput`) and the surface
	 * offers the format, and reports what it got either way.
	 */
	TextureFormat presentationFormat = TextureFormat::INVALID;
	/**
	 * @brief True when `RGB10A2U` can be bound as a storage image on this device (HAL 1.4).
	 *
	 * The compute post chain writes every target through storage images, and a backend may
	 * silently drop the storage usage for a format it cannot store to (Vulkan strips
	 * `VK_IMAGE_USAGE_STORAGE_BIT` without `VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT`, the format needs
	 * the optional `shaderStorageImageExtendedFormats` on Vulkan 1.0). A caller that wants a
	 * 10-bit output target must check this flag as well as @ref presentationFormat; a backend
	 * that offers the format only as an attachment reports `false` here.
	 */
	bool supportsTenBitStorageImage = false;
	/**
	 * @brief Nanoseconds per GPU timestamp query tick (HAL 1.5).
	 *
	 * `0.0f` means the backend does not report a calibrated fixed timestamp
	 * period (or timestamp queries are unavailable). On Vulkan this mirrors
	 * `VkPhysicalDeviceLimits::timestampPeriod`; on OpenGL/GLES timer queries
	 * report nanoseconds directly (`1.0f`).
	 */
	float timestampPeriodNs = 0.0f;
	/**
	 * @brief Supported presentation pacing modes as bits of @ref PresentModeFlags.
	 *
	 * Defaults to `0` (`PresentModeFlagNone`) on detached capability snapshots.
	 */
	uint32_t supportedPresentModes = 0;
	/** @brief Maximum per-stage tile-local input attachment bindings (HAL 1.6). */
	uint32_t maxInputAttachments = 0;
	/** @brief True when tile-local input attachments inside subpasses are supported (HAL 1.6). */
	bool supportsInputAttachments = false;
	/** @brief True when the backend exposes a dedicated async transfer queue (HAL 1.6). */
	bool supportsAsyncTransferQueue = false;
};

/** @brief Per-flush budget for time-sliced staging uploads (HAL 1.6). Zero means unlimited. */
struct StagingUploadBudget {
	/** @brief Maximum bytes drained per `flushAsyncUploads()` call (`0` = unlimited). */
	uint64_t maxBytesPerFlush = 0;
	/** @brief Maximum upload requests drained per `flushAsyncUploads()` call (`0` = unlimited). */
	uint32_t maxUploadsPerFlush = 0;
};

/** @brief Telemetry snapshot for time-sliced / transfer-queue staging uploads (HAL 1.6). */
struct StagingUploadStats {
	/** @brief Bytes still queued waiting for a future flush. */
	uint64_t pendingBytes = 0;
	/** @brief Bytes uploaded during the most recent `flushAsyncUploads()` call. */
	uint64_t uploadedBytesThisFlush = 0;
	/** @brief Cumulative bytes uploaded through the staging scheduler. */
	uint64_t totalUploadedBytes = 0;
	/** @brief Requests still queued waiting for a future flush. */
	uint32_t pendingUploads = 0;
	/** @brief Cumulative requests completed through the staging scheduler. */
	uint32_t completedUploads = 0;
	/** @brief True when the backend submits staged transfers on a dedicated transfer queue. */
	bool usedDedicatedTransferQueue = false;
};

/**
 * @brief Converts a GPU timestamp tick delta to nanoseconds using @p timestampPeriodNs.
 * @param deltaTicks Difference between two `QueryType::Timestamp` query results.
 * @param timestampPeriodNs Nanoseconds per tick reported in @ref HalCapabilities::timestampPeriodNs.
 * @return Elapsed duration in nanoseconds (0.0 when @p timestampPeriodNs is 0.0f).
 */
inline constexpr double timestampTicksToNanoseconds(
	uint64_t deltaTicks,
	float timestampPeriodNs) noexcept
{
	return static_cast<double>(deltaTicks) * static_cast<double>(timestampPeriodNs);
}

/**
 * @brief Portable snapshot of live GPU memory budget and allocation usage (HAL 1.5).
 *
 * Returned by `Device::queryMemoryTelemetry()`. Backends without a live memory
 * query return a zero-initialized struct with @ref budgetAvailable set to `false`.
 */
struct GpuMemoryTelemetry {
	/** @brief Estimated device-local memory budget available to this process, in bytes. */
	uint64_t budgetBytes = 0;
	/** @brief Estimated device-local memory currently used by this process, in bytes. */
	uint64_t usageBytes = 0;
	/** @brief Bytes handed out to live device-local allocations (suballocator accounting). */
	uint64_t deviceLocalAllocatedBytes = 0;
	/** @brief Bytes committed to device-local memory blocks (suballocator accounting). */
	uint64_t deviceLocalBlockBytes = 0;
	/** @brief True when @ref budgetBytes reflects a real OS/driver budget report. */
	bool budgetAvailable = false;
};

/**
 * @brief Conservative frame-in-flight count for APIs that do not expose one.
 *
 * `HalCapabilities`::maxFramesInFlight is a planning number, not always a hard
 * API limit. OpenGL, Direct3D 11 and Vulkan-without-a-swapchain cannot answer
 * "how many frames may I keep in flight" through a query, so their probes report
 * this value, which matches the common double/triple-buffered default of
 * desktop presentation.
 */
inline constexpr uint32_t kDefaultMaxFramesInFlight = 3;

/**
 * @brief Capability snapshot of a device that has not probed a backend API yet.
 *
 * Every limit is zero and every feature flag is false; only @ref
 * HalCapabilities::version is filled in, because the backend still implements the
 * baseline v1.0 contract (a 1.1 backend replaces the version during probing).
 * Backends return this from a detached/uninitialized device, and probes fall back
 * to it when the API objects they need are missing. A zero limit means "not
 * usable", never "unlimited" - callers must not plan work against a snapshot that
 * has not been replaced by a real one.
 */
inline constexpr HalCapabilities halCapabilitiesNone() noexcept
{
	// Every field has a portable zero/false fallback initializer, so both `HalCapabilities caps;`
	// and `HalCapabilities caps{};` report "not usable" rather than leaving a limit uninitialized.
	return HalCapabilities {};
}

/** @brief Portable status code returned by backend initialization/submission. */
enum class HalStatusCode : uint8_t {
	/**
	 * @brief Operation completed successfully.
	 *
	 * @note Spelled `Succeeded` rather than `Success` because `<X11/X.h>` defines a
	 * `Success` macro and the backend translation units include Xlib.
	 */
	Succeeded,
	/** @brief Backend initialization failed before a full capability snapshot existed. */
	InitializationFailed,
	/** @brief Backend cannot provide the required baseline HAL contract. */
	UnsupportedBaseline,
	/** @brief Command stream contains an invalid or unsupported command. */
	InvalidCommand,
	/** @brief Command stream references an unknown or wrong-kind handle. */
	InvalidHandle,
	/** @brief Command stream uses a resource in an invalid state. */
	InvalidResourceState,
	/** @brief Backend resource allocation failed. */
	AllocationFailed,
	/** @brief Presentation target was lost and must be recreated or resized. */
	SwapchainLost,
	/** @brief Backend shader module creation failed. */
	ShaderCreationFailed,
	/** @brief Backend graphics or compute pipeline creation failed. */
	PipelineCreationFailed,
	/** @brief The underlying GPU device was lost or removed (`VK_ERROR_DEVICE_LOST`, `DXGI_ERROR_DEVICE_REMOVED`). */
	DeviceLost,
	/** @brief Backend-specific failure that has no narrower portable code. */
	BackendError
};

/**
 * @brief POD status result for backend-facing API calls.
 *
 * The message pointer is optional and externally owned by the backend. Callers
 * must copy it if they need to retain the text beyond the backend-defined
 * lifetime.
 */
struct HalStatus {
	/** @brief Portable status category. */
	HalStatusCode code;
	/** @brief Optional backend-owned diagnostic text; may be null. */
	const char* message;

	/** @brief Returns true when @ref code is `HalStatus`Code::Success. */
	constexpr bool ok() const { return code == HalStatusCode::Succeeded; }
};

/** @brief Canonical successful status value. */
inline constexpr HalStatus HalOk { HalStatusCode::Succeeded, nullptr };

}
#endif // KLDHAL_HPP
