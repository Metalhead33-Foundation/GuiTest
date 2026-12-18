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
	ClipboardPayload dragPayload;
	std::unordered_map<std::string, Atom> formatAtoms;
	Atom xdndSelection = 0, xdndAwareAtom = 0, xdndEnter = 0, xdndPosition = 0;
	Atom xdndStatus = 0, xdndLeave = 0, xdndDrop = 0, xdndFinished = 0;
	Atom xdndActionCopy = 0, xdndActionMove = 0, xdndActionLink = 0;
	Atom utf8Mime = 0;
	bool dragging = false;
	bool dragAccepted = false;
	bool dragPositionSent = false;
	bool dragDropped = false;
	::Window dragTarget = 0;
	int dragRootX = 0;
	int dragRootY = 0;
	std::uint8_t dragAllowed = 0;
	unsigned long dragAction = 0;
	std::chrono::steady_clock::time_point dragStarted {};
	std::chrono::steady_clock::time_point dragDropMoment {};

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
		const ClipboardPayload& active = request.selection == xdndSelection ? dragPayload : payload;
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
			for (const ClipboardPayload::Entry& entry : active.entries)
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
					|| targetName == "TEXT" || targetName == "STRING"
					|| targetName == "text/plain;charset=utf-8") {
				textBytes = active.bytes(ClipboardFormatText);
				bytes = &textBytes;
				type = request.target == textPlain ? textPlain : utf8String;
			} else {
				for (const ClipboardPayload::Entry& entry : active.entries) {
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
	bool hasXdndAware(::Window candidate)
	{
		Atom actualType = None;
		int actualFormat = 0;
		unsigned long count = 0, remaining = 0;
		unsigned char* data = nullptr;
		if (XGetWindowProperty(display, candidate, xdndAwareAtom, 0, 1, False, XA_ATOM,
				&actualType, &actualFormat, &count, &remaining, &data) != Success)
			return false;
		const bool aware = actualType != None && actualFormat == 32 && count >= 1 && data != nullptr;
		if (data != nullptr)
			XFree(data);
		return aware;
	}
	::Window targetAtPointer(int& rootX, int& rootY, unsigned& mask)
	{
		::Window rootReturn = 0, child = 0;
		int windowX = 0, windowY = 0;
		unsigned int pointerMask = 0;
		if (!XQueryPointer(display, DefaultRootWindow(display), &rootReturn, &child,
				&rootX, &rootY, &windowX, &windowY, &pointerMask))
			return 0;
		mask = pointerMask;
		::Window current = child;
		while (current != 0) {
			if (hasXdndAware(current))
				return current;
			::Window rootParent = 0, parent = 0;
			::Window* children = nullptr;
			unsigned int childCount = 0;
			if (!XQueryTree(display, current, &rootParent, &parent, &children, &childCount))
				break;
			if (children != nullptr)
				XFree(children);
			if (parent == 0 || current == DefaultRootWindow(display))
				break;
			current = parent;
		}
		return 0;
	}
	void sendMessage(::Window target, Atom type, long l0, long l1, long l2, long l3, long l4)
	{
		XEvent message {};
		message.xclient.type = ClientMessage;
		message.xclient.window = target;
		message.xclient.message_type = type;
		message.xclient.format = 32;
		message.xclient.data.l[0] = l0;
		message.xclient.data.l[1] = l1;
		message.xclient.data.l[2] = l2;
		message.xclient.data.l[3] = l3;
		message.xclient.data.l[4] = l4;
		XSendEvent(display, target, False, NoEventMask, &message);
		XFlush(display);
	}
	Atom payloadAtomFor(const std::string& format)
	{
		if (format == ClipboardFormatText)
			return utf8Mime;
		return formatAtom(format);
	}
	void endDrag()
	{
		if (display != nullptr && window != 0) {
			if (XGetSelectionOwner(display, xdndSelection) == window)
				XSetSelectionOwner(display, xdndSelection, None, CurrentTime);
			XFlush(display);
		}
		dragging = false;
		dragAccepted = false;
		dragPositionSent = false;
		dragDropped = false;
		dragTarget = 0;
	}
	void pumpDrag()
	{
		if (!dragging)
			return;
		const auto now = std::chrono::steady_clock::now();
		if (dragDropped) {
			if (now - dragDropMoment > std::chrono::milliseconds(2000))
				endDrag();
			return;
		}
		if (now - dragStarted > std::chrono::seconds(60)) {
			endDrag();
			return;
		}
		int rootX = 0, rootY = 0;
		unsigned mask = 0;
		::Window target = targetAtPointer(rootX, rootY, mask);
		if (target != dragTarget) {
			if (dragTarget != 0)
				sendMessage(dragTarget, xdndLeave, static_cast<long>(window), 0, 0, 0, 0);
			dragTarget = target;
			dragAccepted = false;
			dragPositionSent = false;
			if (target != 0) {
				long packedTypes = (5L << 24);
				const std::size_t typeCount = dragPayload.entries.size();
				if (typeCount > 3)
					packedTypes |= 1L;
				long typeAtoms[3] = { 0, 0, 0 };
				for (std::size_t index = 0; index < std::min<std::size_t>(typeCount, 3); ++index)
					typeAtoms[index] = static_cast<long>(payloadAtomFor(dragPayload.entries[index].format));
				sendMessage(target, xdndEnter, static_cast<long>(window), packedTypes,
					typeAtoms[0], typeAtoms[1], typeAtoms[2]);
			}
		}
		if (target == 0) {
			dragRootX = rootX;
			dragRootY = rootY;
			return;
		}
		if (!dragPositionSent || rootX != dragRootX || rootY != dragRootY) {
			dragRootX = rootX;
			dragRootY = rootY;
			const long packed = (static_cast<long>(rootX & 0xffff) << 16) | (rootY & 0xffff);
			sendMessage(target, xdndPosition, static_cast<long>(window), 0, packed,
				static_cast<long>(CurrentTime), static_cast<long>(dragAction));
			dragPositionSent = true;
		}
		if (dragAccepted && (mask & Button1Mask) == 0) {
			sendMessage(target, xdndDrop, static_cast<long>(window), 0,
				static_cast<long>(CurrentTime), 0, 0);
			dragDropped = true;
			dragDropMoment = now;
		}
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
	impl_->xdndSelection = impl_->atom("XdndSelection");
	impl_->xdndAwareAtom = impl_->atom("XdndAware");
	impl_->xdndEnter = impl_->atom("XdndEnter");
	impl_->xdndPosition = impl_->atom("XdndPosition");
	impl_->xdndStatus = impl_->atom("XdndStatus");
	impl_->xdndLeave = impl_->atom("XdndLeave");
	impl_->xdndDrop = impl_->atom("XdndDrop");
	impl_->xdndFinished = impl_->atom("XdndFinished");
	impl_->xdndActionCopy = impl_->atom("XdndActionCopy");
	impl_->xdndActionMove = impl_->atom("XdndActionMove");
	impl_->xdndActionLink = impl_->atom("XdndActionLink");
	impl_->utf8Mime = impl_->atom("text/plain;charset=utf-8");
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

bool X11Clipboard::beginDrag(const ClipboardPayload& payload, std::uint8_t allowedEffects)
{
	if (!isValid() || impl_->dragging)
		return false;
	impl_->dragPayload = payload;
	impl_->dragAllowed = allowedEffects;
	impl_->dragAction = impl_->xdndActionCopy;
	if ((allowedEffects & 1u) != 0)
		impl_->dragAction = impl_->xdndActionCopy;
	else if ((allowedEffects & 2u) != 0)
		impl_->dragAction = impl_->xdndActionMove;
	else if ((allowedEffects & 4u) != 0)
		impl_->dragAction = impl_->xdndActionLink;
	for (const ClipboardPayload::Entry& entry : payload.entries)
		impl_->formatAtom(entry.format);
	impl_->dragging = true;
	impl_->dragAccepted = false;
	impl_->dragPositionSent = false;
	impl_->dragDropped = false;
	impl_->dragTarget = 0;
	impl_->dragStarted = std::chrono::steady_clock::now();
	XSetSelectionOwner(impl_->display, impl_->xdndSelection, impl_->window, CurrentTime);
	XFlush(impl_->display);
	const bool owned = XGetSelectionOwner(impl_->display, impl_->xdndSelection) == impl_->window;
	if (!owned)
		impl_->dragging = false;
	return owned;
}

bool X11Clipboard::isDragging() const noexcept
{
	return impl_ != nullptr && impl_->dragging;
}

void X11Clipboard::pump()
{
	if (!isValid())
		return;
	while (XPending(impl_->display) > 0) {
		XEvent event {};
		XNextEvent(impl_->display, &event);
		if (event.type == SelectionRequest) {
			impl_->serve(event.xselectionrequest);
		} else if (event.type == ClientMessage) {
			if (event.xclient.message_type == impl_->xdndStatus
					&& static_cast<::Window>(event.xclient.data.l[0]) == impl_->dragTarget) {
				impl_->dragAccepted = (event.xclient.data.l[1] & 1L) != 0;
				if (event.xclient.data.l[4] != 0)
					impl_->dragAction = static_cast<unsigned long>(event.xclient.data.l[4]);
			} else if (event.xclient.message_type == impl_->xdndFinished) {
				impl_->endDrag();
			}
		}
	}
	impl_->pumpDrag();
}

} // namespace Sph
