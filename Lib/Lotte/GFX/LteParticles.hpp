#ifndef LTEPARTICLES_HPP
#define LTEPARTICLES_HPP
/**
 * @file LteParticles.hpp
 * @brief CPU particle reference and a compute-update + indirect billboard draw seam.
 *
 * The CPU half is deliberately not a production loop: it is the arithmetic the compute module
 * transcribes, so integration, lifetime, recycling and the bounded particle count can be tested
 * without a device. The GPU path uses an HLSL compute module (compiled by ShaderGen like every
 * other shader) and records a `DrawIndexedIndirect` from the compute-written arguments.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <optional>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One CPU particle; the compute module packs the same fields into four `float4`s. */
struct Particle {
	glm::vec3 position { 0.0f };
	glm::vec3 velocity { 0.0f };
	glm::vec4 colour { 1.0f };
	float age = 0.0f;
	float lifetime = 1.0f;
	float size = 0.1f;
	bool alive = true;
};

/** @brief Integration and capacity settings shared by the CPU reference and compute pass. */
struct ParticleSettings {
	glm::vec3 gravity { 0.0f, -9.81f, 0.0f };
	float drag = 0.1f;
	std::uint32_t maxParticles = 1024;
};

/** @brief A bounded particle pool with deterministic recycling. */
struct ParticlePool {
	std::vector<Particle> particles;
	std::size_t capacity = 0;
	std::size_t cursor = 0;
};

/** @brief Creates an empty pool with a fixed capacity. */
[[nodiscard]] MH_LOTTE_API ParticlePool makeParticlePool(std::uint32_t capacity);

/** @brief Spawns a particle, recycling the oldest slot when the pool is full. */
[[nodiscard]] MH_LOTTE_API bool spawnParticle(ParticlePool& pool, const Particle& particle);

/**
 * @brief Advances every alive particle and retires expired ones.
 * @return Number of particles still alive after the step.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t updateParticles(ParticlePool& pool, float deltaSeconds,
		const ParticleSettings& settings);

/** @brief Packs one particle into the four `float4`s the compute/draw modules read. */
[[nodiscard]] MH_LOTTE_API std::array<glm::fvec4, 4> packParticle(const Particle& particle);

/**
 * @brief Soft-particle depth fade.
 * @param sceneDepth Scene depth at the particle's screen pixel.
 * @param fragmentDepth Particle depth at that pixel.
 * @param fadeDistance Fade range; zero or less disables the fade.
 * @return `1` valid, falling to `0` when the particle meets geometry.
 */
[[nodiscard]] inline float softParticleFade(float sceneDepth, float fragmentDepth,
		float fadeDistance) noexcept
{
	if (!(fadeDistance > 0.0f)) {
		return 1.0f;
	}
	const float difference = sceneDepth - fragmentDepth;
	return glm::clamp(difference / fadeDistance, 0.0f, 1.0f);
}

/** @brief Optional precompiled SPIR-V overrides for @ref ParticlesPass. */
struct ParticleShaderOverrides {
	/** @brief Optional custom compute simulation shader (defaults to `"particles.comp"`). */
	std::optional<ShaderBinary> computeShader;
	/** @brief Optional custom billboard vertex shader (defaults to `"particles.vert"`). */
	std::optional<ShaderBinary> vertexShader;
	/** @brief Optional custom billboard fragment shader (defaults to `"particles.frag"`). */
	std::optional<ShaderBinary> fragmentShader;
};

/** @brief Records the particle compute update and the indirect billboard draw. */
class MH_LOTTE_API ParticlesPass {
public:
	ParticlesPass();
	~ParticlesPass();
	ParticlesPass(const ParticlesPass&) = delete;
	ParticlesPass& operator=(const ParticlesPass&) = delete;
	ParticlesPass(ParticlesPass&&) noexcept;
	ParticlesPass& operator=(ParticlesPass&&) noexcept;

	[[nodiscard]] static ParticlesPass create(ResourceFactory& factory,
			std::uint32_t maxParticles = 1024);
	/** @brief Creates a @ref ParticlesPass with custom precompiled SPIR-V shader overrides. */
	[[nodiscard]] static ParticlesPass create(ResourceFactory& factory,
			std::uint32_t maxParticles, const ParticleShaderOverrides& shaders);
	[[nodiscard]] bool isValid() const noexcept { return computePipeline_.id() != 0; }
	[[nodiscard]] std::uint32_t maxParticles() const noexcept { return maxParticles_; }
	[[nodiscard]] Kld::HandleId particleBuffer() const noexcept { return particles_.id(); }
	[[nodiscard]] Kld::HandleId indirectBuffer() const noexcept { return indirect_.id(); }

	/** @brief Uploads integration settings and records one compute dispatch. */
	void recordCompute(CommandBuffer& commands, float deltaSeconds,
			const ParticleSettings& settings);

	/** @brief Records the indexed-indirect billboard draw over the particle storage buffer. */
	void recordDraw(CommandBuffer& commands, Kld::HandleId sceneDepth,
			const glm::mat4& viewProjection, const glm::vec3& cameraRight,
			const glm::vec3& cameraUp, float fadeDistance = 1.0f);

private:
	struct CameraUniforms {
		glm::mat4 viewProjection { 1.0f };
		glm::fvec4 cameraRight { 1.0f, 0.0f, 0.0f, 0.0f };
		glm::fvec4 cameraUp { 0.0f, 1.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(CameraUniforms) == 96,
			"the particle camera block must stay one 96-byte uniform block");
	struct FadeUniforms {
		glm::fvec4 parameters { 1.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(FadeUniforms) == 16,
			"the particle fade block must stay one 16-byte uniform block");
	struct ComputeSettings {
		glm::fvec4 gravityAndDrag { 0.0f, -9.81f, 0.0f, 0.1f };
		glm::fvec4 parameters { 1.0f / 60.0f, 1024.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(ComputeSettings) == 32,
			"the particle compute settings must stay one 32-byte storage block");

	ResourceFactory* factory_ = nullptr;
	std::uint32_t maxParticles_ = 0;
	Lotte::ComputePipeline computePipeline_;
	Lotte::Pipeline drawPipeline_;
	Buffer particles_;
	Buffer settings_;
	Buffer indirect_;
	Buffer quadIndices_;
	Buffer cameraBuffer_;
	Buffer fadeBuffer_;
	Sampler sampler_;
	std::shared_ptr<CameraUniforms> cameraData_;
	std::shared_ptr<FadeUniforms> fadeData_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEPARTICLES_HPP
