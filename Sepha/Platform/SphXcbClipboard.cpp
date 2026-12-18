#include <Sepha/Platform/SphXcbClipboard.hpp>
#include <xcb/xcb.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace Sph {

struct XcbClipboard::Impl {
	xcb_connection_t* connection = nullptr;
	xcb_screen_t* screen = nullptr;
	xcb_window_t window = XCB_WINDOW_NONE;
	xcb_atom_t clipboard = XCB_ATOM_NONE;
	xcb_atom_t targets = XCB_ATOM_NONE;
	xcb_atom_t utf8String = XCB_ATOM_NONE;
	xcb_atom_t textPlain = XCB_ATOM_NONE;
	xcb_atom_t property = XCB_ATOM_NONE;
	ClipboardPayload payload;
	ClipboardPayload dragPayload;
	std::unordered_map<std::string, xcb_atom_t> formatAtoms;
	xcb_atom_t xdndSelection = XCB_ATOM_NONE, xdndAwareAtom = XCB_ATOM_NONE;
	xcb_atom_t xdndEnter = XCB_ATOM_NONE, xdndPosition = XCB_ATOM_NONE;
	xcb_atom_t xdndStatus = XCB_ATOM_NONE, xdndLeave = XCB_ATOM_NONE;
	xcb_atom_t xdndDrop = XCB_ATOM_NONE, xdndFinished = XCB_ATOM_NONE;
	xcb_atom_t xdndActionCopy = XCB_ATOM_NONE, xdndActionMove = XCB_ATOM_NONE;
	xcb_atom_t xdndActionLink = XCB_ATOM_NONE, utf8Mime = XCB_ATOM_NONE;
	bool dragging = false;
	bool dragAccepted = false;
	bool dragPositionSent = false;
	bool dragDropped = false;
	xcb_window_t dragTarget = XCB_WINDOW_NONE;
	int dragRootX = 0;
	int dragRootY = 0;
	std::uint8_t dragAllowed = 0;
	xcb_atom_t dragAction = XCB_ATOM_NONE;
	std::chrono::steady_clock::time_point dragStarted {};
	std::chrono::steady_clock::time_point dragDropMoment {};

	xcb_atom_t atom(const char* name) const
	{
		const xcb_intern_atom_cookie_t cookie = xcb_intern_atom(connection, 0,
static_cast<std::uint16_t>(std::strlen(name)), name);
		xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(connection, cookie, nullptr);
		if (reply == nullptr)
			return XCB_ATOM_NONE;
		const xcb_atom_t value = reply->atom;
		std::free(reply);
		return value;
	}
	xcb_atom_t formatAtom(const std::string& format)
	{
		const auto found = formatAtoms.find(format);
		if (found != formatAtoms.end())
			return found->second;
		const xcb_atom_t value = atom(format.c_str());
		formatAtoms.emplace(format, value);
		return value;
	}
	std::string atomName(xcb_atom_t value) const
	{
		const xcb_get_atom_name_cookie_t cookie = xcb_get_atom_name(connection, value);
		xcb_get_atom_name_reply_t* reply = xcb_get_atom_name_reply(connection, cookie, nullptr);
		if (reply == nullptr)
			return {};
		const int length = xcb_get_atom_name_name_length(reply);
		const char* name = xcb_get_atom_name_name(reply);
		std::string result(name != nullptr ? name : "", static_cast<std::size_t>(length));
		std::free(reply);
		return result;
	}
	void serve(const xcb_selection_request_event_t* request)
	{
		const ClipboardPayload& active = request->selection == xdndSelection ? dragPayload : payload;
		bool ok = false;
		const xcb_atom_t replyProperty = request->property != XCB_ATOM_NONE
			? request->property : request->target;
		if (request->target == targets) {
			std::vector<xcb_atom_t> list { targets, utf8String, textPlain };
			for (const ClipboardPayload::Entry& entry : active.entries)
				list.push_back(formatAtom(entry.format));
			xcb_change_property(connection, XCB_PROP_MODE_REPLACE, request->requestor,
				replyProperty, XCB_ATOM_ATOM, 32, static_cast<std::uint32_t>(list.size()),
				list.data());
			ok = true;
		} else {
			std::vector<std::uint8_t> textBytes;
			const std::vector<std::uint8_t>* bytes = nullptr;
			xcb_atom_t type = request->target;
			const std::string targetName = atomName(request->target);
			if (request->target == utf8String || request->target == textPlain
					|| targetName == "TEXT" || targetName == "STRING"
					|| targetName == "text/plain;charset=utf-8") {
				textBytes = active.bytes(ClipboardFormatText);
				bytes = &textBytes;
				type = request->target == textPlain ? textPlain : utf8String;
			} else {
				for (const ClipboardPayload::Entry& entry : active.entries) {
					if (formatAtom(entry.format) == request->target) {
						bytes = &entry.data;
						break;
					}
				}
			}
			if (bytes != nullptr && !bytes->empty()) {
				xcb_change_property(connection, XCB_PROP_MODE_REPLACE, request->requestor,
					replyProperty, type, 8, static_cast<std::uint32_t>(bytes->size()),
					bytes->data());
				ok = true;
			}
		}
		xcb_selection_notify_event_t notify {};
		notify.response_type = XCB_SELECTION_NOTIFY;
		notify.time = request->time;
		notify.requestor = request->requestor;
		notify.selection = request->selection;
		notify.target = request->target;
		notify.property = ok ? replyProperty : XCB_ATOM_NONE;
		xcb_send_event(connection, 0, request->requestor, XCB_EVENT_MASK_NO_EVENT,
				reinterpret_cast<const char*>(&notify));
		xcb_flush(connection);
	}
	bool hasXdndAware(xcb_window_t candidate)
	{
		const xcb_get_property_cookie_t cookie = xcb_get_property(connection, 0, candidate,
			xdndAwareAtom, XCB_ATOM_ATOM, 0, 1);
		xcb_get_property_reply_t* reply = xcb_get_property_reply(connection, cookie, nullptr);
		if (reply == nullptr)
			return false;
		const bool aware = reply->type != XCB_ATOM_NONE && reply->format == 32
			&& xcb_get_property_value_length(reply) >= 4;
		std::free(reply);
		return aware;
	}
	xcb_window_t targetAtPointer(int& rootX, int& rootY, std::uint16_t& mask)
	{
		if (screen == nullptr)
			return XCB_WINDOW_NONE;
		const xcb_query_pointer_cookie_t cookie = xcb_query_pointer(connection, screen->root);
		xcb_query_pointer_reply_t* reply = xcb_query_pointer_reply(connection, cookie, nullptr);
		if (reply == nullptr)
			return XCB_WINDOW_NONE;
		rootX = reply->root_x;
		rootY = reply->root_y;
		mask = reply->mask;
		xcb_window_t current = reply->child;
		std::free(reply);
		while (current != XCB_WINDOW_NONE) {
			if (hasXdndAware(current))
				return current;
			const xcb_query_tree_cookie_t treeCookie = xcb_query_tree(connection, current);
			xcb_query_tree_reply_t* tree = xcb_query_tree_reply(connection, treeCookie, nullptr);
			if (tree == nullptr)
				break;
			const xcb_window_t parent = tree->parent;
			std::free(tree);
			if (parent == XCB_WINDOW_NONE || current == screen->root)
				break;
			current = parent;
		}
		return XCB_WINDOW_NONE;
	}
	void sendMessage(xcb_window_t target, xcb_atom_t type, std::uint32_t l0, std::uint32_t l1,
			std::uint32_t l2, std::uint32_t l3, std::uint32_t l4)
	{
		xcb_client_message_event_t message {};
		message.response_type = XCB_CLIENT_MESSAGE;
		message.format = 32;
		message.window = target;
		message.type = type;
		message.data.data32[0] = l0;
		message.data.data32[1] = l1;
		message.data.data32[2] = l2;
		message.data.data32[3] = l3;
		message.data.data32[4] = l4;
		xcb_send_event(connection, 0, target, XCB_EVENT_MASK_NO_EVENT,
			reinterpret_cast<const char*>(&message));
		xcb_flush(connection);
	}
	xcb_atom_t payloadAtomFor(const std::string& format)
	{
		if (format == ClipboardFormatText)
			return utf8Mime;
		return formatAtom(format);
	}
	void endDrag()
	{
		if (connection != nullptr) {
			xcb_set_selection_owner(connection, XCB_WINDOW_NONE, xdndSelection,
				XCB_CURRENT_TIME);
			xcb_flush(connection);
		}
		dragging = false;
		dragAccepted = false;
		dragPositionSent = false;
		dragDropped = false;
		dragTarget = XCB_WINDOW_NONE;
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
		std::uint16_t mask = 0;
		xcb_window_t target = targetAtPointer(rootX, rootY, mask);
		if (target != dragTarget) {
			if (dragTarget != XCB_WINDOW_NONE)
				sendMessage(dragTarget, xdndLeave, static_cast<std::uint32_t>(window), 0, 0, 0, 0);
			dragTarget = target;
			dragAccepted = false;
			dragPositionSent = false;
			if (target != XCB_WINDOW_NONE) {
				std::uint32_t packedTypes = (5u << 24);
				const std::size_t typeCount = dragPayload.entries.size();
				if (typeCount > 3)
					packedTypes |= 1u;
				std::uint32_t typeAtoms[3] = { 0, 0, 0 };
				for (std::size_t index = 0; index < std::min<std::size_t>(typeCount, 3); ++index)
					typeAtoms[index] = payloadAtomFor(dragPayload.entries[index].format);
				sendMessage(target, xdndEnter, static_cast<std::uint32_t>(window), packedTypes,
					typeAtoms[0], typeAtoms[1], typeAtoms[2]);
			}
		}
		if (target == XCB_WINDOW_NONE) {
			dragRootX = rootX;
			dragRootY = rootY;
			return;
		}
		if (!dragPositionSent || rootX != dragRootX || rootY != dragRootY) {
			dragRootX = rootX;
			dragRootY = rootY;
			const std::uint32_t packed = (static_cast<std::uint32_t>(rootX & 0xffff) << 16)
				| static_cast<std::uint32_t>(rootY & 0xffff);
			sendMessage(target, xdndPosition, static_cast<std::uint32_t>(window), 0, packed,
				XCB_CURRENT_TIME, dragAction);
			dragPositionSent = true;
		}
		if (dragAccepted && (mask & XCB_BUTTON_MASK_1) == 0) {
			sendMessage(target, xdndDrop, static_cast<std::uint32_t>(window), 0,
				XCB_CURRENT_TIME, 0, 0);
			dragDropped = true;
			dragDropMoment = now;
		}
	}
	bool readProperty(xcb_atom_t propertyAtom, std::vector<std::uint8_t>& out, int& format,
			xcb_atom_t& type)
	{
		const xcb_get_property_cookie_t cookie = xcb_get_property(connection, 1, window,
propertyAtom, XCB_GET_PROPERTY_TYPE_ANY, 0, 1024 * 1024);
		xcb_get_property_reply_t* reply = xcb_get_property_reply(connection, cookie, nullptr);
		if (reply == nullptr)
			return false;
		format = reply->format;
		type = reply->type;
		const int length = xcb_get_property_value_length(reply);
		const void* data = xcb_get_property_value(reply);
		if (type == XCB_ATOM_NONE || data == nullptr || length <= 0) {
			std::free(reply);
			return false;
		}
		const std::uint8_t* bytes = static_cast<const std::uint8_t*>(data);
		out.assign(bytes, bytes + length);
		std::free(reply);
		return true;
	}
	bool request(xcb_atom_t target, std::vector<std::uint8_t>& out, int& format,
			xcb_atom_t& type)
	{
		xcb_delete_property(connection, window, property);
		xcb_convert_selection(connection, window, clipboard, target, property, XCB_CURRENT_TIME);
		xcb_flush(connection);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
		while (std::chrono::steady_clock::now() < deadline) {
			while (xcb_generic_event_t* event = xcb_poll_for_event(connection)) {
				const std::uint8_t response = event->response_type & ~0x80u;
				if (response == XCB_SELECTION_REQUEST) {
					serve(reinterpret_cast<const xcb_selection_request_event_t*>(event));
				} else if (response == XCB_SELECTION_NOTIFY) {
					const auto* notify = reinterpret_cast<const xcb_selection_notify_event_t*>(event);
					if (notify->requestor == window && notify->selection == clipboard) {
						const xcb_atom_t notifyProperty = notify->property;
						std::free(event);
						if (notifyProperty == XCB_ATOM_NONE)
							return false;
						return readProperty(notifyProperty, out, format, type);
					}
				}
				std::free(event);
			}
			pollfd descriptor { xcb_get_file_descriptor(connection), POLLIN, 0 };
			const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
				deadline - std::chrono::steady_clock::now()).count();
			if (remaining <= 0 || poll(&descriptor, 1, static_cast<int>(std::min<long long>(remaining, 20))) < 0)
				break;
		}
		return false;
	}
};

XcbClipboard::XcbClipboard() : impl_(std::make_unique<Impl>())
{
	impl_->connection = xcb_connect(nullptr, nullptr);
	if (impl_->connection == nullptr || xcb_connection_has_error(impl_->connection)) {
		if (impl_->connection != nullptr)
			xcb_disconnect(impl_->connection);
		impl_->connection = nullptr;
		return;
	}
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
	const xcb_setup_t* setup = xcb_get_setup(impl_->connection);
	xcb_screen_iterator_t screen = xcb_setup_roots_iterator(setup);
	if (screen.rem == 0) {
		xcb_disconnect(impl_->connection);
		impl_->connection = nullptr;
		return;
	}
	impl_->screen = screen.data;
	impl_->window = xcb_generate_id(impl_->connection);
	xcb_create_window(impl_->connection, XCB_COPY_FROM_PARENT, impl_->window, screen.data->root,
		0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
	xcb_flush(impl_->connection);
}

XcbClipboard::~XcbClipboard()
{
	if (impl_ != nullptr && impl_->connection != nullptr) {
		if (impl_->window != XCB_WINDOW_NONE)
			xcb_destroy_window(impl_->connection, impl_->window);
		xcb_disconnect(impl_->connection);
	}
}

bool XcbClipboard::isValid() const noexcept
{
	return impl_ != nullptr && impl_->connection != nullptr && impl_->window != XCB_WINDOW_NONE;
}

ClipboardPayload XcbClipboard::read()
{
	ClipboardPayload result;
	if (!isValid())
		return result;
	std::vector<std::uint8_t> bytes;
	int format = 0;
	xcb_atom_t type = XCB_ATOM_NONE;
	std::vector<xcb_atom_t> targetsList;
	if (impl_->request(impl_->targets, bytes, format, type) && type == XCB_ATOM_ATOM
			&& format == 32 && bytes.size() >= sizeof(std::uint32_t)) {
		const std::size_t count = bytes.size() / sizeof(std::uint32_t);
		const auto* atoms = reinterpret_cast<const std::uint32_t*>(bytes.data());
		for (std::size_t index = 0; index < count; ++index)
			targetsList.push_back(atoms[index]);
	}
	if (targetsList.empty())
		targetsList.push_back(impl_->utf8String);
	for (const xcb_atom_t target : targetsList) {
		if (target == impl_->targets)
			continue;
		const std::string name = impl_->atomName(target);
		if (name.empty() || name == "TIMESTAMP" || name == "MULTIPLE")
			continue;
		std::vector<std::uint8_t> data;
		int entryFormat = 0;
		xcb_atom_t entryType = XCB_ATOM_NONE;
		if (!impl_->request(target, data, entryFormat, entryType) || entryFormat != 8 || data.empty())
			continue;
		const bool isText = target == impl_->utf8String || target == impl_->textPlain
			|| name == "UTF8_STRING" || name == "TEXT" || name == "STRING"
			|| name == "text/plain;charset=utf-8";
		result.setBytes(isText ? ClipboardFormatText : name, std::move(data));
	}
	return result;
}

bool XcbClipboard::write(const ClipboardPayload& payload)
{
	if (!isValid())
		return false;
	impl_->payload = payload;
	for (const ClipboardPayload::Entry& entry : payload.entries)
		impl_->formatAtom(entry.format);
	xcb_set_selection_owner(impl_->connection, impl_->window, impl_->clipboard, XCB_CURRENT_TIME);
	const xcb_get_selection_owner_cookie_t cookie = xcb_get_selection_owner(impl_->connection,
		impl_->clipboard);
	xcb_get_selection_owner_reply_t* reply = xcb_get_selection_owner_reply(impl_->connection, cookie,
		nullptr);
	const bool owned = reply != nullptr && reply->owner == impl_->window;
	std::free(reply);
	xcb_flush(impl_->connection);
	return owned;
}

bool XcbClipboard::beginDrag(const ClipboardPayload& payload, std::uint8_t allowedEffects)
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
	impl_->dragTarget = XCB_WINDOW_NONE;
	impl_->dragStarted = std::chrono::steady_clock::now();
	xcb_set_selection_owner(impl_->connection, impl_->window, impl_->xdndSelection, XCB_CURRENT_TIME);
	const xcb_get_selection_owner_cookie_t cookie = xcb_get_selection_owner(impl_->connection,
		impl_->xdndSelection);
	xcb_get_selection_owner_reply_t* reply = xcb_get_selection_owner_reply(impl_->connection, cookie,
		nullptr);
	const bool owned = reply != nullptr && reply->owner == impl_->window;
	std::free(reply);
	xcb_flush(impl_->connection);
	if (!owned)
		impl_->dragging = false;
	return owned;
}

bool XcbClipboard::isDragging() const noexcept
{
	return impl_ != nullptr && impl_->dragging;
}

void XcbClipboard::pump()
{
	if (!isValid())
		return;
	while (xcb_generic_event_t* event = xcb_poll_for_event(impl_->connection)) {
		const std::uint8_t response = event->response_type & ~0x80u;
		if (response == XCB_SELECTION_REQUEST) {
			impl_->serve(reinterpret_cast<const xcb_selection_request_event_t*>(event));
		} else if (response == XCB_CLIENT_MESSAGE) {
			const auto* message = reinterpret_cast<const xcb_client_message_event_t*>(event);
			if (message->type == impl_->xdndStatus
					&& message->data.data32[0] == impl_->dragTarget) {
				impl_->dragAccepted = (message->data.data32[1] & 1u) != 0;
				if (message->data.data32[4] != XCB_ATOM_NONE)
					impl_->dragAction = message->data.data32[4];
			} else if (message->type == impl_->xdndFinished) {
				impl_->endDrag();
			}
		}
		std::free(event);
	}
	impl_->pumpDrag();
}

} // namespace Sph
