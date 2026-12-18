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
	xcb_window_t window = XCB_WINDOW_NONE;
	xcb_atom_t clipboard = XCB_ATOM_NONE;
	xcb_atom_t targets = XCB_ATOM_NONE;
	xcb_atom_t utf8String = XCB_ATOM_NONE;
	xcb_atom_t textPlain = XCB_ATOM_NONE;
	xcb_atom_t property = XCB_ATOM_NONE;
	ClipboardPayload payload;
	std::unordered_map<std::string, xcb_atom_t> formatAtoms;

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
		bool ok = false;
		const xcb_atom_t replyProperty = request->property != XCB_ATOM_NONE
			? request->property : request->target;
		if (request->target == targets) {
			std::vector<xcb_atom_t> list { targets, utf8String, textPlain };
			for (const ClipboardPayload::Entry& entry : payload.entries)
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
					|| targetName == "TEXT" || targetName == "STRING") {
				textBytes = payload.bytes(ClipboardFormatText);
				bytes = &textBytes;
				type = request->target == textPlain ? textPlain : utf8String;
			} else {
				for (const ClipboardPayload::Entry& entry : payload.entries) {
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
	const xcb_setup_t* setup = xcb_get_setup(impl_->connection);
	xcb_screen_iterator_t screen = xcb_setup_roots_iterator(setup);
	if (screen.rem == 0) {
		xcb_disconnect(impl_->connection);
		impl_->connection = nullptr;
		return;
	}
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

void XcbClipboard::pump()
{
	if (!isValid())
		return;
	while (xcb_generic_event_t* event = xcb_poll_for_event(impl_->connection)) {
		if ((event->response_type & ~0x80u) == XCB_SELECTION_REQUEST)
			impl_->serve(reinterpret_cast<const xcb_selection_request_event_t*>(event));
		std::free(event);
	}
}

} // namespace Sph
