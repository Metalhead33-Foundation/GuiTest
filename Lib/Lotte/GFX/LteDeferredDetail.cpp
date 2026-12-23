#include <Lotte/GFX/LteDeferredDetail.hpp>

namespace Lotte {
namespace Gfx {

DeferredDetailResult resolveDeferredDetail(const DeferredSurface& surface, const glm::vec3& detailSample,
		const Material::DetailSettings& detail, const glm::vec3& macroSample,
		const Material::MacroSettings& macro) noexcept
{
	DeferredDetailResult result;
	result.colour = surface.baseColour;
	if (Material::detailEnabled(detail)) {
		result.colour = Material::blendDetail(result.colour, detailSample, detail);
		result.detailApplied = true;
	}
	if (macro.strength > 0.0f) {
		result.colour = Material::blendMacro(result.colour, macroSample, macro);
		result.macroApplied = true;
	}
	return result;
}

} // namespace Gfx
} // namespace Lotte
