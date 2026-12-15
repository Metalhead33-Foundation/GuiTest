#ifndef SANDBOX_ICONG_PUVIEW_HPP
#define SANDBOX_ICONG_PUVIEW_HPP
/** @brief RenderSurface adapter that presents the full compute icon pipeline. */
#include <Lotte/GFX/LteRenderSurface.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Procedural/LteIconGpuRenderer.hpp>
#include <memory>
#include <string>

namespace Lotte {
namespace Gfx {
class KaldiContext;
}
} // namespace Lotte

namespace Sandbox {

class IconGpuView : public Lotte::Gfx::RenderSurface {
public:
	static std::shared_ptr<IconGpuView> create(Lotte::Gfx::KaldiContext& context,
			std::uint32_t size, Lotte::Procedural::IconStyle style);
	[[nodiscard]] bool isValid() const noexcept override;
	[[nodiscard]] glm::uvec2 size() const noexcept override;
	void resize(glm::uvec2 targetSize) override;
	void render() override;
	[[nodiscard]] Kld::HandleId presentImage() const noexcept override;
	[[nodiscard]] std::uint64_t revision() const noexcept override { return revision_; }
	[[nodiscard]] const std::string& error() const noexcept { return error_; }

private:
	Lotte::Gfx::KaldiContext* context_ = nullptr;
	std::unique_ptr<class IconPayloads> payloads_;
	Lotte::Procedural::IconSpec spec_;
	Lotte::Procedural::IconRenderSettings settings_;
	Lotte::Procedural::IconGpuRenderer renderer_;
	std::uint32_t size_ = 0;
	std::uint64_t revision_ = 1u;
	std::string error_;
};

} // namespace Sandbox

#endif // SANDBOX_ICONG_PUVIEW_HPP
