#ifndef SPHWIN32CLIPBOARD_HPP
#define SPHWIN32CLIPBOARD_HPP
/** @brief Win32 clipboard adapter over `OpenClipboard` / `SetClipboardData`. */
#include <Sepha/Platform/SphClipboard.hpp>

namespace Sph {

class MH_SEPHA_API Win32Clipboard final : public Clipboard {
public:
	Win32Clipboard();
	~Win32Clipboard() override = default;
	ClipboardPayload read() override;
	bool write(const ClipboardPayload& payload) override;
};

} // namespace Sph
#endif // SPHWIN32CLIPBOARD_HPP
