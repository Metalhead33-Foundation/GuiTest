#include "SphAndroidClipboard.hpp"

namespace Sph {

void AndroidClipboard::setReadFunction(ReadFunction read)
{
	read_ = std::move(read);
}

void AndroidClipboard::setWriteFunction(WriteFunction write)
{
	write_ = std::move(write);
}

ClipboardPayload AndroidClipboard::read()
{
	return read_ ? read_() : ClipboardPayload {};
}

bool AndroidClipboard::write(const ClipboardPayload& payload)
{
	return write_ ? write_(payload) : false;
}

} // namespace Sph
