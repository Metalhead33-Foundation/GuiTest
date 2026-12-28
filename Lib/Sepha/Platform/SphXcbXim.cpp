#include <Sepha/Platform/SphXcbXim.hpp>
#if defined(MH_SEPHA_HAS_IMDKIT)
#include <xcb-imdkit/imclient.h>
#include <xcb-imdkit/ximproto.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#endif
#include <xcb/xcb.h>

namespace Sph {

#if defined(MH_SEPHA_HAS_IMDKIT)

/** @brief The xcb-imdkit client state: the connection, the input context and the pre-edit. */
struct XcbXim::Impl {
	xcb_connection_t* connection = nullptr;
	xcb_window_t window = XCB_WINDOW_NONE;
	xcb_xim_t* im = nullptr;
	xcb_xic_t ic = 0;
	bool open = false;
	bool focused = false;
	std::int16_t spotX = 0;
	std::int16_t spotY = 0;
	std::string preedit;
	std::int32_t preeditCaret = -1;
	Callbacks callbacks;

	static Impl* from(void* userData) noexcept { return static_cast<Impl*>(userData); }

	/** @brief The IM answered `open`: create the input context for the window. */
	static void onOpen(xcb_xim_t* im, void* userData);
	/** @brief The input context exists: remember it and focus it when the window has focus. */
	static void onCreateIc(xcb_xim_t* im, xcb_xic_t ic, void* userData);
	/** @brief The IM committed text. */
	static void onCommit(xcb_xim_t* im, xcb_xic_t ic, std::uint32_t flag, char* str,
			std::uint32_t length, std::uint32_t* keysym, std::size_t nKeySym, void* userData);
	/** @brief A composition started; the first `preedit_draw` carries the text. */
	static void onPreeditStart(xcb_xim_t* im, xcb_xic_t ic, void* userData);
	/** @brief One incremental pre-edit edit (`chg_first`, `chg_length`, new bytes, caret). */
	static void onPreeditDraw(xcb_xim_t* im, xcb_xic_t ic, xcb_im_preedit_draw_fr_t* frame,
			void* userData);
	/** @brief The IM moved the caret inside the pre-edit. */
	static void onPreeditCaret(xcb_xim_t* im, xcb_xic_t ic, xcb_im_preedit_caret_fr_t* frame,
			void* userData);
	/** @brief The composition ended; an empty pre-edit tells the host to drop it. */
	static void onPreeditDone(xcb_xim_t* im, xcb_xic_t ic, void* userData);
	/** @brief The IM returned an unconsumed key event to the application. */
	static void onForwardEvent(xcb_xim_t* im, xcb_xic_t ic, xcb_key_press_event_t* event,
			void* userData);
	/** @brief The IM connection went away. */
	static void onDisconnected(xcb_xim_t* im, void* userData);
	/** @brief The callback table handed to `xcb_xim_set_im_callback`. */
	[[nodiscard]] static const xcb_xim_im_callback& callbackTable() noexcept;
};

const xcb_xim_im_callback& XcbXim::Impl::callbackTable() noexcept
{
	static const xcb_xim_im_callback table = [] {
		xcb_xim_im_callback result {};
		result.commit_string = &XcbXim::Impl::onCommit;
		result.preedit_start = &XcbXim::Impl::onPreeditStart;
		result.preedit_draw = &XcbXim::Impl::onPreeditDraw;
		result.preedit_caret = &XcbXim::Impl::onPreeditCaret;
		result.preedit_done = &XcbXim::Impl::onPreeditDone;
		result.forward_event = &XcbXim::Impl::onForwardEvent;
		result.disconnected = &XcbXim::Impl::onDisconnected;
		return result;
	}();
	return table;
}

void XcbXim::Impl::onOpen(xcb_xim_t* im, void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr || im == nullptr) {
		return;
	}
	self->open = true;
	// `PreeditNothing`: the host draws the pre-edit itself (as `TextEditing` events); the IM keeps
	// its status window to itself. The spot location is still supplied so a candidate list can be
	// positioned by an IM that wants to.
	std::uint32_t inputStyle = XCB_IM_PreeditNothing | XCB_IM_StatusNothing;
	xcb_point_t spot {};
	spot.x = self->spotX;
	spot.y = self->spotY;
	xcb_xim_nested_list nested =
		xcb_xim_create_nested_list(im, XCB_XIM_XNSpotLocation, &spot, nullptr);
	xcb_xim_create_ic(im, &Impl::onCreateIc, self, XCB_XIM_XNInputStyle, &inputStyle,
		XCB_XIM_XNClientWindow, &self->window, XCB_XIM_XNFocusWindow, &self->window,
		XCB_XIM_XNPreeditAttributes, &nested, nullptr);
	std::free(nested.data);
}

void XcbXim::Impl::onCreateIc(xcb_xim_t* im, xcb_xic_t ic, void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr) {
		return;
	}
	self->ic = ic;
	if (ic != 0 && im != nullptr && self->focused) {
		xcb_xim_set_ic_focus(im, ic);
	}
}

void XcbXim::Impl::onCommit(xcb_xim_t* im, xcb_xic_t, std::uint32_t, char* str,
		std::uint32_t length, std::uint32_t*, std::size_t, void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr || str == nullptr || length == 0 || im == nullptr) {
		return;
	}
	// The client asked for UTF-8 (`xcb_xim_set_use_utf8_string`); a compound-text commit is only
	// possible with an IM that ignores the encoding negotiation, and is dropped rather than
	// decoded as if it were UTF-8.
	if (xcb_xim_get_encoding(im) != XCB_XIM_UTF8_STRING) {
		return;
	}
	if (self->callbacks.commit) {
		self->callbacks.commit(std::string_view(str, length));
	}
}

void XcbXim::Impl::onPreeditStart(xcb_xim_t*, xcb_xic_t, void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr) {
		return;
	}
	self->preedit.clear();
	self->preeditCaret = -1;
}

void XcbXim::Impl::onPreeditDraw(xcb_xim_t*, xcb_xic_t, xcb_im_preedit_draw_fr_t* frame,
		void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr || frame == nullptr) {
		return;
	}
	std::string piece;
	if (frame->preedit_string != nullptr && frame->length_of_preedit_string > 0) {
		piece.assign(reinterpret_cast<const char*>(frame->preedit_string),
				 frame->length_of_preedit_string);
	}
	// The IM edits the pre-edit in place: replace `[chg_first, chg_first + chg_length)` (both in
	// bytes for UTF-8_STRING) with the new piece. The offsets are clamped so a confused IM cannot
	// resize the string past its own numbers.
	const std::size_t first = std::min<std::size_t>(frame->chg_first, self->preedit.size());
	const std::size_t length =
		std::min<std::size_t>(frame->chg_length, self->preedit.size() - first);
	self->preedit.replace(first, length, piece);
	self->preeditCaret = static_cast<std::int32_t>(
		std::min<std::size_t>(frame->caret, self->preedit.size()));
	if (self->callbacks.preedit) {
		self->callbacks.preedit(self->preedit, self->preeditCaret);
	}
}

void XcbXim::Impl::onPreeditCaret(xcb_xim_t*, xcb_xic_t, xcb_im_preedit_caret_fr_t* frame,
		void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr || frame == nullptr) {
		return;
	}
	self->preeditCaret = static_cast<std::int32_t>(
		std::min<std::size_t>(frame->position, self->preedit.size()));
	if (self->callbacks.preedit && !self->preedit.empty()) {
		self->callbacks.preedit(self->preedit, self->preeditCaret);
	}
}

void XcbXim::Impl::onPreeditDone(xcb_xim_t*, xcb_xic_t, void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr) {
		return;
	}
	const bool hadText = !self->preedit.empty();
	self->preedit.clear();
	self->preeditCaret = -1;
	if (hadText && self->callbacks.preedit) {
		self->callbacks.preedit({}, -1);
	}
}

void XcbXim::Impl::onForwardEvent(xcb_xim_t*, xcb_xic_t, xcb_key_press_event_t* event,
		void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr || event == nullptr || !self->callbacks.forward) {
		return;
	}
	self->callbacks.forward(event);
}

void XcbXim::Impl::onDisconnected(xcb_xim_t*, void* userData)
{
	Impl* self = from(userData);
	if (self == nullptr) {
		return;
	}
	self->ic = 0;
	self->open = false;
}

#else

struct XcbXim::Impl {};

#endif

XcbXim::XcbXim() = default;
XcbXim::~XcbXim()
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (impl_ != nullptr && impl_->im != nullptr) {
		if (impl_->ic != 0) {
			xcb_xim_destroy_ic(impl_->im, impl_->ic, nullptr, nullptr);
			impl_->ic = 0;
		}
		xcb_xim_close(impl_->im);
		xcb_xim_destroy(impl_->im);
		impl_->im = nullptr;
		impl_->open = false;
	}
#endif
}
XcbXim::XcbXim(XcbXim&&) noexcept = default;
XcbXim& XcbXim::operator=(XcbXim&&) noexcept = default;

std::unique_ptr<XcbXim> XcbXim::create(void* connection, int screenNumber, std::uint32_t window,
		Callbacks callbacks)
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (connection == nullptr || window == 0u) {
		return nullptr;
	}
	auto client = std::make_unique<XcbXim>();
	client->impl_ = std::make_unique<Impl>();
	Impl& impl = *client->impl_;
	impl.connection = static_cast<xcb_connection_t*>(connection);
	impl.window = static_cast<xcb_window_t>(window);
	impl.callbacks = std::move(callbacks);
	impl.im = xcb_xim_create(impl.connection, screenNumber, nullptr);
	if (impl.im == nullptr) {
		return nullptr;
	}
	xcb_xim_set_im_callback(impl.im, &Impl::callbackTable(), &impl);
	// UTF-8 only: the host's text events are UTF-8, and the compound-text conversion needs libX11.
	xcb_xim_set_use_compound_text(impl.im, false);
	xcb_xim_set_use_utf8_string(impl.im, true);
	// `auto_connect` lets xcb-imdkit follow the XIM selection when the IM server starts later.
	xcb_xim_open(impl.im, &Impl::onOpen, true, &impl);
	return client;
#else
	(void)connection;
	(void)screenNumber;
	(void)window;
	(void)callbacks;
	return nullptr;
#endif
}

bool XcbXim::isValid() const noexcept
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	return impl_ != nullptr && impl_->im != nullptr;
#else
	return false;
#endif
}

bool XcbXim::isConnected() const noexcept
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	return impl_ != nullptr && impl_->im != nullptr && impl_->open && impl_->ic != 0;
#else
	return false;
#endif
}

bool XcbXim::filterEvent(void* event)
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (!isValid() || event == nullptr) {
		return false;
	}
	return xcb_xim_filter_event(impl_->im, static_cast<xcb_generic_event_t*>(event));
#else
	(void)event;
	return false;
#endif
}

bool XcbXim::forwardEvent(const void* keyEvent)
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (!isConnected() || keyEvent == nullptr) {
		return false;
	}
	return xcb_xim_forward_event(impl_->im, impl_->ic,
			const_cast<xcb_key_press_event_t*>(static_cast<const xcb_key_press_event_t*>(keyEvent)));
#else
	(void)keyEvent;
	return false;
#endif
}

void XcbXim::setFocus(bool focused)
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (!isValid()) {
		return;
	}
	impl_->focused = focused;
	if (impl_->ic == 0) {
		return;
	}
	if (focused) {
		xcb_xim_set_ic_focus(impl_->im, impl_->ic);
	} else {
		xcb_xim_unset_ic_focus(impl_->im, impl_->ic);
	}
#else
	(void)focused;
#endif
}

void XcbXim::setSpotLocation(std::int16_t x, std::int16_t y)
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (!isValid()) {
		return;
	}
	impl_->spotX = x;
	impl_->spotY = y;
	if (impl_->ic == 0) {
		return;
	}
	xcb_point_t spot {};
	spot.x = x;
	spot.y = y;
	xcb_xim_nested_list nested =
		xcb_xim_create_nested_list(impl_->im, XCB_XIM_XNSpotLocation, &spot, nullptr);
	xcb_xim_set_ic_values(impl_->im, impl_->ic, nullptr, nullptr,
		XCB_XIM_XNPreeditAttributes, &nested, nullptr);
	std::free(nested.data);
#else
	(void)x;
	(void)y;
#endif
}

} // namespace Sph
