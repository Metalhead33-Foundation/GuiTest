#ifndef SPHCOCOACLIPBOARD_HPP
#define SPHCOCOACLIPBOARD_HPP
/** @brief Cocoa `NSPasteboard` clipboard adapter. */
#include <Sepha/Platform/SphClipboard.hpp>

namespace Sph {

class MH_SEPHA_API CocoaClipboard final : public Clipboard {
public:
	CocoaClipboard() = default;
	~CocoaClipboard() override = default;
	ClipboardPayload read() override;
	bool write(const ClipboardPayload& payload) override;
};

} // namespace Sph
#endif // SPHCOCOACLIPBOARD_HPP
