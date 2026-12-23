#ifndef SPHANDROIDCLIPBOARD_HPP
#define SPHANDROIDCLIPBOARD_HPP
/**
 * @file SphAndroidClipboard.hpp
 * @brief Host-bridge Android clipboard: the activity's JNI layer supplies read/write callbacks.
 *
 * Android's clipboard lives in `ClipboardManager`, reachable only from the Java activity. The
 * NDK window backend therefore exposes this adapter and the host installs the JNI bridge.
 */
#include <Sepha/Platform/SphClipboard.hpp>
#include <functional>

namespace Sph {

class MH_SEPHA_API AndroidClipboard final : public Clipboard {
public:
	using ReadFunction = std::function<ClipboardPayload()>;
	using WriteFunction = std::function<bool(const ClipboardPayload&)>;
	void setReadFunction(ReadFunction read);
	void setWriteFunction(WriteFunction write);
	ClipboardPayload read() override;
	bool write(const ClipboardPayload& payload) override;
private:
	ReadFunction read_;
	WriteFunction write_;
};

} // namespace Sph
#endif // SPHANDROIDCLIPBOARD_HPP
