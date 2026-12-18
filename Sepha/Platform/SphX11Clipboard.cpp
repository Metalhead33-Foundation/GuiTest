#include <Sepha/Platform/SphX11Clipboard.hpp>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <poll.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace Sph {

struct X11Clipboard::Impl {
	Display* display = nullptr;
	::Window window = 0;
	Atom clipboard = 0;
	Atom targets = 0;
	Atom utf8String = 0;
	Atom textPlain = 0;
	Atom property = 0;
	ClipboardPayload payload;
	std::unordered_map<std::string, Atom> formatAtoms;

	Atom atom(const char* name) const
	{
		return XInternAtom(display, name, False);
	}
	Atom formatAtom(const std::string& format)
	{
		const auto found = formatAtoms.find(format);
		if (found != formatAtoms.end())
			return found->second;
		const Atom value = XInternAtom(display, format.c_str(), False);
		formatAtoms.emplace(format, value);
		return value;
	}
	std::string atomName(Atom atom) const
	{
		char* name = XGetAtomName(display, atom);
		if (name == nullptr)
			return {};
		std::string result(name);
		XFree(name);
		return result;
	}
	void serve(XSelectionRequestEvent& request)
	{
		XSelectionEvent notify {};
		notify.type = SelectionNotify;
		notify.display = display;
		notify.requestor = request.requestor;
		notify.selection = request.selection;
		notify.target = request.target;
		notify.time = request.time;
		notify.property = request.property == None ? request.target : request.property;
		bool ok = false;
		if (request.target == targets) {
			std::vector<Atom> list;
			list.push_back(targets);
			list.push_back(utf8String);
			list.push_back(textPlain);
			for (const ClipboardPayload::Entry& entry : payload.entries)
				list.push_back(formatAtom(entry.format));
			XChangeProperty(display, request.requestor, notify.property, XA_ATOM, 32,
PropModeReplace, reinterpret_cast<const unsigned char*>(list.data()),
				static_cast<int>(list.size()));
			ok = true;
		} else {
			std::vector<std::uint8_t> textBytes;
			const std::vector<std::uint8_t>* bytes = nullptr;
			Atom type = request.target;
			const std::string targetName = atomName(request.target);
			if (request.target == utf8String || request.target == textPlain
					|| targetName == "TEXT" || targetName == "STRING") {
				textBytes = payload.bytes(ClipboardFormatText);
				bytes = &textBytes;
				type = request.target == textPlain ? textPlain : utf8String;
			} else {
				for (const ClipboardPayload::Entry& entry : payload.entries) {
					if (formatAtom(entry.format) == request.target) {
						bytes = &entry.data;
						break;
					}
				}
			}
			if (bytes != nullptr && !bytes->empty()) {
				XChangeProperty(display, request.requestor, notify.property, type, 8,
PropModeReplace, bytes->data(), static_cast<int>(bytes->size()));
				ok = true;
			}
		}
		if (!ok)
			notify.property = None;
		XSendEvent(display, request.requestor, False, NoEventMask,
reinterpret_cast<XEvent*>(&notify));
		XFlush(display);
	}
	bool readProperty(Atom propertyAtom, std::vector<std::uint8_t>& out, int& format,
			Atom& type)
	{
		Atom actualType = None;
		unsigned long count = 0;
		unsigned long remaining = 0;
		unsigned char* data = nullptr;
		if (XGetWindowProperty(display, window, propertyAtom, 0, 1024 * 1024, True,
AnyPropertyType, &actualType, &format, &count, &remaining, &data) != Success)
			return false;
		type = actualType;
		if (actualType == None || data == nullptr) {
			if (data != nullptr)
				XFree(data);
			return false;
		}
		const std::size_t bytes = format == 8 ? static_cast<std::size_t>(count)
			: static_cast<std::size_t>(count) * sizeof(long);
		out.assign(data, data + bytes);
		XFree(data);
		return true;
	}
	bool request(Atom target, std::vector<std::uint8_t>& out, int& format, Atom& type)
	{
		XDeleteProperty(display, window, property);
		XConvertSelection(display, clipboard, target, property, window, CurrentTime);
		XFlush(display);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
		while (std::chrono::steady_clock::now() < deadline) {
			while (XPending(display) > 0) {
				XEvent event {};
				XNextEvent(display, &event);
				if (event.type == SelectionRequest)
					serve(event.xselectionrequest);
				else if (event.type == SelectionNotify && event.xselection.requestor == window
						&& event.xselection.selection == clipboard) {
					if (event.xselection.property == None)
						return false;
					return readProperty(event.xselection.property, out, format, type);
				}
			}
			pollfd descriptor { ConnectionNumber(display), POLLIN, 0 };
			const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
				deadline - std::chrono::steady_clock::now()).count();
			if (remaining <= 0 || poll(&descriptor, 1, static_cast<int>(std::min<long long>(remaining, 20))) < 0)
				break;
		}
		return false;
	}
};

X11Clipboard::X11Clipboard() : impl_(std::make_unique<Impl>())
{
	impl_->display = XOpenDisplay(nullptr);
	if (impl_->display == nullptr)
		return;
	impl_->clipboard = impl_->atom("CLIPBOARD");
	impl_->targets = impl_->atom("TARGETS");
	impl_->utf8String = impl_->atom("UTF8_STRING");
	impl_->textPlain = impl_->atom("text/plain");
	impl_->property = impl_->atom("SPH_CLIPBOARD_SELECTION");
	impl_->window = XCreateSimpleWindow(impl_->display, DefaultRootWindow(impl_->display),
		0, 0, 1, 1, 0, 0, 0);
	if (impl_->window == 0) {
		XCloseDisplay(impl_->display);
		impl_->display = nullptr;
	}
}

X11Clipboard::~X11Clipboard()
{
	if (impl_ != nullptr && impl_->display != nullptr) {
		if (impl_->window != 0)
			XDestroyWindow(impl_->display, impl_->window);
		XCloseDisplay(impl_->display);
	}
}

bool X11Clipboard::isValid() const noexcept
{
	return impl_ != nullptr && impl_->display != nullptr && impl_->window != 0;
}

ClipboardPayload X11Clipboard::read()
{
	ClipboardPayload result;
	if (!isValid())
		return result;
	std::vector<std::uint8_t> bytes;
	int format = 0;
	Atom type = 0;
	std::vector<Atom> targetsList;
	if (impl_->request(impl_->targets, bytes, format, type) && type == XA_ATOM
			&& format == 32 && bytes.size() >= sizeof(long)) {
		const auto* atoms = reinterpret_cast<const unsigned long*>(bytes.data());
		const std::size_t count = bytes.size() / sizeof(unsigned long);
		for (std::size_t index = 0; index < count; ++index)
			targetsList.push_back(static_cast<Atom>(atoms[index]));
	}
	if (targetsList.empty())
		targetsList.push_back(impl_->utf8String);
	for (const Atom target : targetsList) {
		if (target == impl_->targets)
			continue;
		const std::string name = impl_->atomName(target);
		if (name.empty() || name == "TIMESTAMP" || name == "MULTIPLE")
			continue;
		std::vector<std::uint8_t> data;
		int entryFormat = 0;
		Atom entryType = 0;
		if (!impl_->request(target, data, entryFormat, entryType) || entryFormat != 8 || data.empty())
			continue;
		const bool isText = target == impl_->utf8String || target == impl_->textPlain
			|| name == "UTF8_STRING" || name == "TEXT" || name == "STRING"
			|| name == "text/plain;charset=utf-8";
		result.setBytes(isText ? ClipboardFormatText : name, std::move(data));
	}
	return result;
}

bool X11Clipboard::write(const ClipboardPayload& payload)
{
	if (!isValid())
		return false;
	impl_->payload = payload;
	for (const ClipboardPayload::Entry& entry : payload.entries)
		impl_->formatAtom(entry.format);
	XSetSelectionOwner(impl_->display, impl_->clipboard, impl_->window, CurrentTime);
	XFlush(impl_->display);
	return XGetSelectionOwner(impl_->display, impl_->clipboard) == impl_->window;
}

void X11Clipboard::pump()
{
	if (!isValid())
		return;
	while (XPending(impl_->display) > 0) {
		XEvent event {};
		XNextEvent(impl_->display, &event);
		if (event.type == SelectionRequest)
			impl_->serve(event.xselectionrequest);
	}
}

} // namespace Sph
