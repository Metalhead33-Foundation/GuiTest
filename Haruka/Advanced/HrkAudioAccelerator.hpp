#ifndef HRKAUDIOACCELERATOR_HPP
#define HRKAUDIOACCELERATOR_HPP
/**
 * @file HrkAudioAccelerator.hpp
 * @brief Optional seam for an embedder-supplied GPU or external DSP backend.
 *
 * Haruka's core stays CPU-only and has no dependency on a graphics API or
 * compute backend. A future Kaldi/GPU module can plug into the existing
 * `BinauralRenderer`, `GeometricAcoustics` and `Effect` contracts; this
 * interface is the factory seam through which an embedder hands those
 * accelerated implementations to the application without changing Haruka's
 * dependency graph. A host that has no accelerator uses `NullAudioAccelerator`
 * or installs nothing.
 *
 * @section hrkaudioaccelerator_contract Contract
 *
 * - The provider is owned by the caller and may be called from the control
 *   thread only.
 * - Returned objects are owned by the caller through the returned `unique_ptr`.
 * - A provider that cannot create an object for the current device/platform
 *   returns null instead of throwing; the caller falls back to the CPU path.
 * - The interface deliberately says nothing about Kaldi, OpenGL, Vulkan or a
 *   window system: the optional backend owns those details.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/Advanced/HrkAcousticDsp.hpp>
#include <Haruka/Advanced/HrkSpatialRenderer.hpp>
#include <Haruka/FX/HrkAudioEffect.hpp>
#include <memory>

namespace Hrk {

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(AudioAccelerator)

/** @brief Optional factory and lifecycle seam for external/GPU audio backends. */
class MH_HARUKA_API AudioAccelerator {
public:
	/** @brief Releases the provider through the interface. */
	virtual ~AudioAccelerator() = default;

	/** @brief True when the accelerator has a usable device/context. */
	[[nodiscard]] virtual bool isAvailable() const noexcept = 0;
	/** @brief Short human-readable backend name, or null when unavailable. */
	[[nodiscard]] virtual const char* name() const noexcept = 0;

	/**
	 * @brief Creates an accelerated binaural renderer, or null for CPU fallback.
	 * @return Owned renderer implementing @ref BinauralRenderer.
	 */
	[[nodiscard]] virtual std::unique_ptr<BinauralRenderer> createBinauralRenderer() = 0;

	/**
	 * @brief Creates an accelerated geometric-acoustics solver, or null for CPU fallback.
	 * @return Owned solver implementing @ref GeometricAcoustics.
	 */
	[[nodiscard]] virtual std::unique_ptr<GeometricAcoustics> createGeometricAcoustics() = 0;

	/**
	 * @brief Creates an accelerated named effect, or null for CPU fallback.
	 * @param effectId Stable effect name understood by the backend (for example
	 *        `"volterra"` or `"dynamic-convolution"`).
	 * @return Owned effect implementing @ref Hrk::Effect, or null.
	 */
	[[nodiscard]] virtual std::unique_ptr<Effect> createEffect(const char* effectId) = 0;
};

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(NullAudioAccelerator)

/** @brief Default accelerator provider: unavailable and creates nothing. */
class MH_HARUKA_API NullAudioAccelerator final : public AudioAccelerator {
public:
	/** @brief Always false. */
	[[nodiscard]] bool isAvailable() const noexcept override { return false; }
	/** @brief Returns the null backend name. */
	[[nodiscard]] const char* name() const noexcept override { return "none"; }
	/** @brief Always returns null. */
	[[nodiscard]] std::unique_ptr<BinauralRenderer> createBinauralRenderer() override { return nullptr; }
	/** @brief Always returns null. */
	[[nodiscard]] std::unique_ptr<GeometricAcoustics> createGeometricAcoustics() override { return nullptr; }
	/** @brief Always returns null. */
	[[nodiscard]] std::unique_ptr<Effect> createEffect(const char* effectId) override
	{
		(void)effectId;
		return nullptr;
	}
};

} // namespace Hrk
#endif // HRKAUDIOACCELERATOR_HPP
