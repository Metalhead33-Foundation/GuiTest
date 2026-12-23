#include <Lotte/Gui/Core/LteDpiScale.hpp>

namespace Lotte {
namespace Gui {

DpiScale normaliseDpiScale(DpiScale scale) noexcept
{
	// `!(value > 0)` rejects NaN too, and keeps the function free of <cmath>.
	if (!(scale.device > 0.0f)) {
		scale.device = 1.0f;
	}
	if (scale.device > maxDpiDeviceScale) {
		scale.device = maxDpiDeviceScale;
	} else if (scale.device < minDpiDeviceScale) {
		scale.device = minDpiDeviceScale;
	}
	if (!(scale.text > 0.0f)) {
		scale.text = 1.0f;
	}
	if (scale.text < 1.0f) {
		scale.text = 1.0f;
	} else if (scale.text > maxDpiTextScale) {
		scale.text = maxDpiTextScale;
	}
	return scale;
}

int dpiLogicalToPixels(float length, float device) noexcept
{
	if (!(length > 0.0f)) {
		return 0;
	}
	const float safeDevice = normaliseDpiScale(DpiScale { device, 1.0f }).device;
	const float scaled = length * safeDevice;
	const int pixels = static_cast<int>(scaled + 0.5f);
	return pixels < 1 ? 1 : pixels;
}

float dpiPixelsToLogical(int pixels, float device) noexcept
{
	const float safeDevice = normaliseDpiScale(DpiScale { device, 1.0f }).device;
	return static_cast<float>(pixels) / safeDevice;
}

float dpiScaledTextSize(float size, const DpiScale& scale) noexcept
{
	const DpiScale safe = normaliseDpiScale(scale);
	return size > 0.0f ? size * safe.text : 0.0f;
}

Text::TextAttributes dpiScaledAttributes(const Text::TextAttributes& attributes,
	const DpiScale& scale)
{
	Text::TextAttributes scaled = attributes;
	scaled.size = dpiScaledTextSize(attributes.size, scale);
	return scaled;
}

} // namespace Gui
} // namespace Lotte
