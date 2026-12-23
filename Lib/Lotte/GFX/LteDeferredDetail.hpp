#ifndef LTEDEFERREDDETAIL_HPP
#define LTEDEFERREDDETAIL_HPP
/**
 * @file LteDeferredDetail.hpp
 * @brief Shared detail/macro resolve contract for a deferred or G-buffer material path.
 *
 * A deferred resolve retains the base colour, base UV, detail slot and macro slot in its G-buffer
 * and calls `resolveDeferredDetail` so the arithmetic matches the forward shader's
 * `blendDetail`/`blendMacro` pair.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteDetail.hpp>
#include <glm/glm.hpp>

namespace Lotte {
namespace Gfx {

/** @brief Channels a deferred material target retains for detail/macro resolve. */
struct DeferredDetailContract {
bool storesBaseColour = true; ///< Base albedo retained.
bool storesBaseUv = true;     ///< Base UV retained for detail/macro tiling.
bool storesDetailSlot = true; ///< `TextureSlot::Detail` binding available at resolve.
bool storesMacroSlot = true;  ///< `TextureSlot::Macro` binding available at resolve.
};

/// @brief Contract of the bounded deferred detail resolve seam.
[[nodiscard]] inline DeferredDetailContract deferredDetailContract() noexcept
{
return DeferredDetailContract {};
}

/** @brief One deferred surface record before detail/macro resolve. */
struct DeferredSurface {
glm::vec3 baseColour { 1.0f }; ///< Linear base albedo.
glm::fvec2 baseUv { 0.0f };    ///< Base UV (already through slot UV transform).
};

/** @brief Result of `resolveDeferredDetail`. */
struct DeferredDetailResult {
glm::vec3 colour { 1.0f }; ///< Resolved linear colour.
bool detailApplied = false; ///< True when the detail layer contributed.
bool macroApplied = false;  ///< True when the macro layer contributed.
};

/// @brief Applies detail then macro with the same formulas as the forward shader.
[[nodiscard]] MH_LOTTE_API DeferredDetailResult resolveDeferredDetail(const DeferredSurface& surface,
const glm::vec3& detailSample, const Material::DetailSettings& detail,
const glm::vec3& macroSample, const Material::MacroSettings& macro) noexcept;

} // namespace Gfx
} // namespace Lotte
#endif // LTEDEFERREDDETAIL_HPP
