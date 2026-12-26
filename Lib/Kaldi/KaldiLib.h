#ifndef KALDILIB_H
#define KALDILIB_H
/**
 * @file KaldiLib.h
 * @brief Declares the KaldiLib API in the Kaldi module.
 *
 * This header is part of the public declaration surface for Kaldi.
 * It exposes types, functions, constants, and helpers used by clients
 * and backend implementations that include this module.
 *
 * @note The exports below have C **linkage** so a backend can be resolved with
 *       `dlsym`, but this header is a C++ header: the window descriptor they take is
 *       `Kld::SystemWindowInfo` (`Kaldi/KldNativeWindow.hpp`). It used to be the
 *       windowing library's own window-manager struct, and that single include was
 *       the last place in Kaldi that named a windowing library at all.
 */
#include <stddef.h>
#include <stdint.h>
#include <Kaldi/KldNativeWindow.hpp>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * Error codes for API operations
 */
typedef enum {
	MH_SUCCESS = 0,
	MH_ERROR_GENERIC = -1,
	MH_ERROR_INVALID_WINDOW = -2,
	MH_ERROR_OUT_OF_MEMORY = -3
} MhResult;

/**
 * Opaque handle to the Rendering Device.
 * This provides type safety while hiding C++ implementation details.
 */
typedef struct MhRenderingDevice_t* MhRenderingDeviceHandle;
/** @brief Window-size metadata used when creating a rendering device. */
typedef struct MhRenderingDeviceCreationInfo_t {
	/** @brief Initial rendering surface width in pixels. */
	int width;
	/** @brief Initial rendering surface height in pixels. */
	int height;
	/**
	 * @brief Ask for target-independent rasterization (Direct3D 11.1).
	 *
	 * Rasterization rules that depend on the render-target format are what makes a
	 * sample count or a half-float target change how a triangle covers pixels. Asking
	 * for this at creation is the only point in the API where it can be asked for, which
	 * is why it is a creation flag and not a pipeline state.
	 */
	bool targetIndependentRaster;
	/**
	 * @brief Ask for a 10-bit presentation where the backend and the surface offer it.
	 *
	 * The opt-in for the 10-bit output (`docs/graphics/RENDERING_ROADMAP.md` §5.7): a backend that
	 * can present ten bits per channel picks that format for its swapchain, and reports what it
	 * actually got through `Kld::HalCapabilities::presentationFormat`. `false` keeps the 8-bit
	 * default on every backend, and a backend that cannot present ten bits ignores the flag.
	 */
	bool tenBitOutput;
	/**
	 * @brief Requested presentation pacing policy for the default swapchain.
	 *
	 * `0` uses the backend default (`Fifo`), `1` selects `Immediate`, `2` selects
	 * `Fifo`, and `3` selects `Mailbox` when advertised by the surface.
	 */
	int presentMode;
	/**
	 * @brief Optional cap on frames kept in flight (`0` uses the backend default).
	 */
	uint32_t maxFramesInFlight;
} MhRenderingDeviceCreationInfo;

// --- Function Pointer Typedefs for Dynamic Loading ---

/** @brief Function pointer for the `kld_create_rendering_device` backend export. */
typedef MhRenderingDeviceHandle (*MhCreateRenderingDevice)(const Kld::SystemWindowInfo* window_info, const MhRenderingDeviceCreationInfo* creationInfo);
/** @brief Function pointer for the `kld_destroy_rendering_device` backend export. */
typedef void                   (*MhDestroyRenderingDevice)(MhRenderingDeviceHandle device);
/** @brief Function pointer for the `kld_get_renderer_name` backend export. */
typedef const char* (*MhGetRendererName)(void);
/** @brief Function pointer for the `kld_get_version` backend export. */
typedef const char* (*MhGetVersion)(void);
/** @brief Function pointer for the `kld_get_last_error_message` backend export. */
typedef const char* (*MhGetLastError)(void);

/**
 * @brief Host-supplied backing store for driver-specific shader artefacts.
 *
 * A backend that links its shaders itself can keep the driver's linked-program
 * binary, which is the only artefact that lets a later launch skip both the
 * translation and the driver's compile. The host owns the storage policy, so it
 * hands over its own `Elv::Io::System` (as an opaque pointer, which keeps this
 * header C-only; the backend casts it back and is therefore built against the same
 * Elvavena) plus the cache root. The backend picks its own subdirectory - `gl` or
 * `gles` - and its own keys, because it is the only side that knows the driver.
 *
 * @warning A program binary is **driver- and machine-specific**: copying a cache
 *          directory to another GPU is not supported, which is why the backend
 *          mixes the driver identity into every key.
 */
typedef struct MhShaderCacheBinding_t {
/** @brief The host's `Elv::Io::System*`, or null to detach the cache. */
	void* ioSystem;
	/** @brief Cache root the backend appends its own subdirectory to. */
	const char* directory;
	/** @brief Optional diagnostic sink; may be null. */
	void (*log)(void* userData, const char* message);
	/** @brief Forwarded to @ref log unchanged. */
	void* logUserData;
} MhShaderCacheBinding;
/** @brief Function pointer for the optional `kld_attach_shader_cache` backend export. */
typedef int (*MhAttachShaderCache)(const MhShaderCacheBinding* binding);

#ifdef __cplusplus
}
#endif
#endif // KALDILIB_H
