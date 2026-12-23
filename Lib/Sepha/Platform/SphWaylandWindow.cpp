/**
 * @file SphWaylandWindow.cpp
 * @brief The Wayland backend: `xdg-shell` for the window, `wl_seat` and xkbcommon for input.
 *
 * @warning Built on this repository's host but **not exercised**: there is no compositor on an X11
 *          machine. `Sepha.pro` compiles it when the Wayland development packages are present.
 */
#include "SphWaylandWindow.hpp"
#include <Sepha/Platform/SphClipboard.hpp>
#include <algorithm>
#include <cerrno>
#include <Sepha/Platform/SphX11Keysyms.hpp>
#include <Sepha/Platform/SphScancode.hpp>
#include <wayland-client.h>
#include <wayland-egl.h>
#include <xkbcommon/xkbcommon.h>
#include "xdg-shell-client-protocol.h"
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
#include "fractional-scale-v1-client-protocol.h"
#endif
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
#include "text-input-unstable-v3-client-protocol.h"
#endif
#include <unistd.h>
#include <cstdint>
#include <cstring>
#include <deque>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Sph {
namespace {

/**
 * @brief Maps the xkb modifier state to Sepha's bits.
 *
 * xkbcommon answers by *name*, so the four bits this layer cares about are the four names every
 * keymap defines; anything else a layout adds is not a modifier a widget would recognise.
 */
KeyModifiers modifiersFromXkb(xkb_state* state) noexcept
{
	KeyModifiers modifiers = 0;
	if (state == nullptr) {
		return modifiers;
	}
	const auto active = [state](const char* name) {
		return xkb_state_mod_name_is_active(state, name, XKB_STATE_MODS_EFFECTIVE) > 0;
	};
	if (active(XKB_MOD_NAME_SHIFT)) modifiers |= static_cast<KeyModifiers>(KeyModifier::Shift);
	if (active(XKB_MOD_NAME_CTRL)) modifiers |= static_cast<KeyModifiers>(KeyModifier::Control);
	if (active(XKB_MOD_NAME_ALT)) modifiers |= static_cast<KeyModifiers>(KeyModifier::Alt);
	if (active(XKB_MOD_NAME_LOGO)) modifiers |= static_cast<KeyModifiers>(KeyModifier::Super);
	return modifiers;
}

/** @brief Writes all of @p bytes to @p fd and closes it (the data-source `send` contract). */
void writeClipboardFd(int fd, const std::vector<std::uint8_t>& bytes)
{
	std::size_t offset = 0;
	while (offset < bytes.size()) {
		const ssize_t written = write(fd, bytes.data() + offset, bytes.size() - offset);
		if (written > 0)
			offset += static_cast<std::size_t>(written);
		else if (written < 0 && errno == EINTR)
			continue;
		else
			break;
	}
	close(fd);
}

/** @brief The bytes a data source serves when a peer asks for @p mimeType. */
std::vector<std::uint8_t> clipboardBytesForMime(const ClipboardPayload& payload, const char* mimeType)
{
	if (mimeType == nullptr)
		return {};
	const std::string mime(mimeType);
	if (mime == "text/plain;charset=utf-8" || mime == "text/plain" || mime == "UTF8_STRING")
		return payload.bytes(ClipboardFormatText);
	return payload.bytes(mime);
}

/** @brief The MIME type a payload format is offered under on Wayland. */
std::string mimeForFormat(const std::string& format)
{
	if (format == ClipboardFormatText)
		return "text/plain;charset=utf-8";
	return format;
}

/**
 * @brief Reads a pipe the clipboard owner writes into, dispatching the connection while it waits.
 *
 * The receive request has to be flushed first; the owner answers asynchronously, so the read end
 * is polled with a short timeout (2 s in total) while the display connection is dispatched.
 */
std::vector<std::uint8_t> readClipboardFd(wl_display* display, int fd)
{
	std::vector<std::uint8_t> bytes;
	std::uint8_t buffer[4096] {};
	int idlePolls = 0;
	while (idlePolls < 100) {
		pollfd entry {};
		entry.fd = fd;
		entry.events = POLLIN;
		const int ready = poll(&entry, 1, 20);
		if (ready > 0 && (entry.revents & (POLLIN | POLLHUP)) != 0) {
			const ssize_t count = read(fd, buffer, sizeof(buffer));
			if (count > 0) {
				bytes.insert(bytes.end(), buffer, buffer + count);
				idlePolls = 0;
				continue;
			}
			if (count == 0)
				break;
			if (errno != EINTR && errno != EAGAIN)
				break;
		} else if (ready == 0) {
			++idlePolls;
			if (display != nullptr) {
				wl_display_dispatch_pending(display);
				wl_display_flush(display);
			}
		} else if (errno != EINTR) {
			break;
		}
	}
	close(fd);
	return bytes;
}

}

/** @brief Protocol objects, the xkb state and the translated-event queue. */
struct WaylandWindow::Impl {
	/** @brief Connection to the compositor. */
	wl_display* display = nullptr;
	/** @brief Global discovery. */
	wl_registry* registry = nullptr;
	/** @brief Creates surfaces. */
	wl_compositor* compositor = nullptr;
	/** @brief Shared memory, for the null buffer `hide()` commits. */
	wl_shm* shm = nullptr;
	/** @brief The seat carrying keyboard and pointer. */
	wl_seat* seat = nullptr;
	/** @brief Keyboard interface, once the seat has one. */
	wl_keyboard* keyboard = nullptr;
	/** @brief Pointer interface, once the seat has one. */
	wl_pointer* pointer = nullptr;
	/** @brief Touch interface, once the seat has one. */
	wl_touch* touch = nullptr;
	/** @brief Touch ids currently down, for a whole-gesture cancel event. */
	std::vector<std::uint32_t> activeTouches;
	/** @brief One discovered output and its last integer scale. */
	struct Output {
		wl_output* object = nullptr;
		int scale = 1;
	};
	/** @brief Every output the registry advertised. */
	std::vector<Output> outputs;
	/** @brief Output the surface most recently entered, or the first discovered one. */
	wl_output* activeOutput = nullptr;
	/** @brief True once the compositor has reported a fractional preferred scale. */
	bool fractionalActive = false;
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
	/** @brief Fractional-scale manager global, when the compositor offers it. */
	wp_fractional_scale_manager_v1* fractionalManager = nullptr;
	/** @brief Per-surface fractional-scale object. */
	wp_fractional_scale_v1* fractionalScale = nullptr;
#endif
	/** @brief The shell that gives a surface its window role. */
	xdg_wm_base* wmBase = nullptr;
	/** @brief The surface. */
	wl_surface* surface = nullptr;
	/** @brief Its `xdg_surface` role (configure cycle). */
	xdg_surface* xdgSurface = nullptr;
	/** @brief Its `xdg_toplevel` role (title, size, fullscreen). */
	xdg_toplevel* toplevel = nullptr;
	/** @brief EGL's wrapper around @ref surface. */
	wl_egl_window* eglWindow = nullptr;
	/** @brief xkbcommon context, keymap and live state. */
	xkb_context* xkbContext = nullptr;
	/** @brief The keymap the compositor sent. */
	xkb_keymap* xkbKeymap = nullptr;
	/** @brief The live state for that keymap. */
	xkb_state* xkbState = nullptr;
	/** @brief Owning object's state. */
	WindowState* state = nullptr;
	/** @brief Translated events waiting for the host. */
	std::deque<Event> ready;
	/** @brief True once the first configure was acknowledged. */
	bool configured = false;
	/** @brief Last key code seen, so a held key can be reported as a repeat. */
	std::uint32_t lastKey = 0;
	/** @brief True when the last key event was a press. */
	bool lastWasPress = false;
	/** @brief Where the pointer was, so a move can report a delta. */
	int lastPointerX = 0;
	/** @brief See @ref lastPointerX. */
	int lastPointerY = 0;
	/** @brief True once a pointer motion has been seen. */
	bool hasPointer = false;
	/** @brief Data-device manager global and the seat's data device. */
	wl_data_device_manager* dataDeviceManager = nullptr;
	wl_data_device* dataDevice = nullptr;
	/** @brief Active drag source and its payload, while a drag is running. */
	wl_data_source* dataSource = nullptr;
	ClipboardPayload dragPayload;
	bool dragging = false;
	/** @brief Last serial seen on an input event; `start_drag` needs it. */
	std::uint32_t lastInputSerial = 0;
	/** @brief A data offer announced by `data_offer`, before `selection` or `enter` decides what it is. */
	wl_data_offer* pendingOffer = nullptr;
	/** @brief MIME types of @ref pendingOffer. */
	std::vector<std::string> pendingMimes;
	/** @brief The selection offer the compositor sent last; null when the clipboard is empty. */
	wl_data_offer* selectionOffer = nullptr;
	/** @brief MIME types @ref selectionOffer advertises. */
	std::vector<std::string> selectionMimes;
	/** @brief The source this client published as the selection while it owns the clipboard. */
	wl_data_source* selectionSource = nullptr;
	/** @brief What @ref selectionSource serves. */
	ClipboardPayload selectionPayload;
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	/** @brief The `zwp_text_input_manager_v3` global, when the compositor offers one. */
	zwp_text_input_manager_v3* textInputManager = nullptr;
	/** @brief The seat's text-input object. */
	zwp_text_input_v3* textInput = nullptr;
	/** @brief Pre-edit text waiting for the protocol's `done` state commit. */
	std::string pendingPreedit;
	/** @brief Caret offset inside @ref pendingPreedit, in bytes; `-1` when unknown. */
	std::int32_t pendingPreeditCursor = -1;
	/** @brief Commit text waiting for `done`. */
	std::string pendingCommit;
	/** @brief True while a non-empty pre-edit is shown. */
	bool preeditActive = false;
#endif
	/** @brief True when @p mime is offered by the current selection. */
	[[nodiscard]] bool hasSelectionMime(std::string_view mime) const noexcept;
	/** @brief Queues a `TextEditing` event for @p text and @p caret (an empty text ends it). */
	void queuePreedit(std::string_view text, std::int32_t caret);
	/** @brief Queues one `Text` event per UTF-8 code point of @p utf8. */
	void queueText(std::string_view utf8);

	/** @brief Marks the surface configured and emits the new extent. */
	void applyConfigure(int32_t width, int32_t height);
	/** @brief Translates and queues one key event. */
	void handleKey(std::uint32_t key, bool pressed);
	/** @brief Records a button press or release and queues it. */
	void handleButton(std::uint32_t button, bool pressed);
	/** @brief Builds the xkb state from a keymap string. */
	void installKeymap(const char* data, std::size_t size);
	/** @brief Applies the active output's integer scale unless fractional scale overrides it. */
	void applyOutputScale();
	/** @brief Publishes @p next as the window scale and emits `ScaleChanged` when it moves. */
	void applyScale(const WindowScale& next);
	/** @brief Finds the scale recorded for @p output. */
	int outputScale(wl_output* output) const noexcept;

	// Wayland takes plain C function pointers, and a static member function is exactly that while
	// still being able to see this private nested type.
	static void onRegistryGlobal(void*, wl_registry*, std::uint32_t, const char*, std::uint32_t);
	static void onRegistryRemove(void*, wl_registry*, std::uint32_t);
	static void onOutputScale(void*, wl_output*, std::int32_t);
	static void onSurfaceEnter(void*, wl_surface*, wl_output*);
	static void onSurfaceLeave(void*, wl_surface*, wl_output*);
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
	static void onFractionalScale(void*, wp_fractional_scale_v1*, std::uint32_t);
#endif
	static void onPing(void*, xdg_wm_base*, std::uint32_t);
	static void onSurfaceConfigure(void*, xdg_surface*, std::uint32_t);
	static void onToplevelConfigure(void*, xdg_toplevel*, std::int32_t, std::int32_t, wl_array*);
	static void onToplevelClose(void*, xdg_toplevel*);
	static void onSeatCapabilities(void*, wl_seat*, std::uint32_t);
	static void onDataSourceTarget(void*, wl_data_source*, const char*);
	static void onDataSourceSend(void*, wl_data_source*, const char*, std::int32_t);
	static void onDataSourceCancelled(void*, wl_data_source*);
	static void onDataSourceDropPerformed(void*, wl_data_source*);
	static void onDataSourceFinished(void*, wl_data_source*);
	static void onDataSourceAction(void*, wl_data_source*, std::uint32_t);
	static void onDataOffer(void*, wl_data_device*, wl_data_offer*);
	static void onDataEnter(void*, wl_data_device*, std::uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t, wl_data_offer*);
	static void onDataLeave(void*, wl_data_device*);
	static void onDataMotion(void*, wl_data_device*, std::uint32_t, wl_fixed_t, wl_fixed_t);
	static void onDataDrop(void*, wl_data_device*);
	static void onDataSelection(void*, wl_data_device*, wl_data_offer*);
	static void onOfferMime(void*, wl_data_offer*, const char*);
	static void onSelectionSourceSend(void*, wl_data_source*, const char*, std::int32_t);
	static void onSelectionSourceCancelled(void*, wl_data_source*);
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	static void onTextInputEnter(void*, zwp_text_input_v3*, wl_surface*);
	static void onTextInputLeave(void*, zwp_text_input_v3*, wl_surface*);
	static void onTextInputPreedit(void*, zwp_text_input_v3*, const char*, std::int32_t, std::int32_t);
	static void onTextInputCommit(void*, zwp_text_input_v3*, const char*);
	static void onTextInputDelete(void*, zwp_text_input_v3*, std::uint32_t, std::uint32_t);
	static void onTextInputDone(void*, zwp_text_input_v3*, std::uint32_t);
#endif
	void ensureDataDevice();
	void ensureTextInput();
	static void onKeyboardKeymap(void*, wl_keyboard*, std::uint32_t, std::int32_t, std::uint32_t);
	static void onKeyboardEnter(void*, wl_keyboard*, std::uint32_t, wl_surface*, wl_array*);
	static void onKeyboardLeave(void*, wl_keyboard*, std::uint32_t, wl_surface*);
	static void onKeyboardKey(void*, wl_keyboard*, std::uint32_t, std::uint32_t, std::uint32_t,
				  std::uint32_t);
	static void onKeyboardModifiers(void*, wl_keyboard*, std::uint32_t, std::uint32_t,
					std::uint32_t, std::uint32_t, std::uint32_t);
	static void onKeyboardRepeatInfo(void*, wl_keyboard*, std::int32_t, std::int32_t);
	static void onPointerEnter(void*, wl_pointer*, std::uint32_t, wl_surface*, wl_fixed_t,
				   wl_fixed_t);
	static void onPointerLeave(void*, wl_pointer*, std::uint32_t, wl_surface*);
	static void onPointerMotion(void*, wl_pointer*, std::uint32_t, wl_fixed_t, wl_fixed_t);
	static void onPointerButton(void*, wl_pointer*, std::uint32_t, std::uint32_t, std::uint32_t,
				    std::uint32_t);
	static void onPointerAxis(void*, wl_pointer*, std::uint32_t, std::uint32_t, wl_fixed_t);
	static void onTouchDown(void*, wl_touch*, std::uint32_t, std::uint32_t, wl_surface*,
				std::int32_t, wl_fixed_t, wl_fixed_t);
	static void onTouchUp(void*, wl_touch*, std::uint32_t, std::uint32_t, std::int32_t);
	static void onTouchMotion(void*, wl_touch*, std::uint32_t, std::int32_t, wl_fixed_t,
				  wl_fixed_t);
	static void onTouchFrame(void*, wl_touch*);
	static void onTouchCancel(void*, wl_touch*);

	/** @brief Casts a listener's `data` back to this type. */
	static Impl* from(void* data) noexcept { return static_cast<Impl*>(data); }
	/** @brief The `wl_output` listener table (scale only). */
	static const wl_output_listener outputListener;
	/** @brief The `wl_surface` listener table (entered outputs). */
	static const wl_surface_listener surfaceEnterListener;
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
	/** @brief The `wp_fractional_scale_v1` listener table. */
	static const wp_fractional_scale_v1_listener fractionalScaleListener;
#endif
	/** @brief The `wl_registry` listener table. */
	static const wl_registry_listener registryListener;
	/** @brief The `xdg_wm_base` listener table (ping). */
	static const xdg_wm_base_listener wmBaseListener;
	/** @brief The `xdg_surface` listener table (configure). */
	static const xdg_surface_listener surfaceListener;
	/** @brief The `xdg_toplevel` listener table (configure, close). */
	static const xdg_toplevel_listener toplevelListener;
	/** @brief The `wl_seat` listener table (capabilities). */
	static const wl_seat_listener seatListener;
	/** @brief The `wl_keyboard` listener table. */
	static const wl_keyboard_listener keyboardListener;
	/** @brief The `wl_pointer` listener table. */
	static const wl_pointer_listener pointerListener;
	/** @brief The `wl_touch` listener table. */
	static const wl_touch_listener touchListener;
	/** @brief The `wl_data_source` listener table (drag source). */
	static const wl_data_source_listener dataSourceListener;
	/** @brief The `wl_data_device` listener table (drag offers discarded, selection kept). */
	static const wl_data_device_listener dataDeviceListener;
	/** @brief The `wl_data_offer` listener table (MIME list). */
	static const wl_data_offer_listener offerListener;
	/** @brief The `wl_data_source` listener table of the selection source. */
	static const wl_data_source_listener selectionSourceListener;
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	/** @brief The `zwp_text_input_v3` listener table. */
	static const zwp_text_input_v3_listener textInputListener;
#endif
};

const wl_registry_listener WaylandWindow::Impl::registryListener = {
	&WaylandWindow::Impl::onRegistryGlobal, &WaylandWindow::Impl::onRegistryRemove };
const wl_output_listener WaylandWindow::Impl::outputListener = {
	nullptr, nullptr, nullptr, &WaylandWindow::Impl::onOutputScale, nullptr, nullptr };
const wl_surface_listener WaylandWindow::Impl::surfaceEnterListener = {
	&WaylandWindow::Impl::onSurfaceEnter, &WaylandWindow::Impl::onSurfaceLeave, nullptr, nullptr };
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
const wp_fractional_scale_v1_listener WaylandWindow::Impl::fractionalScaleListener = {
	&WaylandWindow::Impl::onFractionalScale };
#endif
const xdg_wm_base_listener WaylandWindow::Impl::wmBaseListener = { &WaylandWindow::Impl::onPing };
const xdg_surface_listener WaylandWindow::Impl::surfaceListener = {
	&WaylandWindow::Impl::onSurfaceConfigure };
const xdg_toplevel_listener WaylandWindow::Impl::toplevelListener = {
	&WaylandWindow::Impl::onToplevelConfigure, &WaylandWindow::Impl::onToplevelClose };
const wl_seat_listener WaylandWindow::Impl::seatListener = {
	&WaylandWindow::Impl::onSeatCapabilities };
const wl_keyboard_listener WaylandWindow::Impl::keyboardListener = {
	&WaylandWindow::Impl::onKeyboardKeymap, &WaylandWindow::Impl::onKeyboardEnter,
	&WaylandWindow::Impl::onKeyboardLeave, &WaylandWindow::Impl::onKeyboardKey,
	&WaylandWindow::Impl::onKeyboardModifiers, &WaylandWindow::Impl::onKeyboardRepeatInfo };
const wl_pointer_listener WaylandWindow::Impl::pointerListener = {
	&WaylandWindow::Impl::onPointerEnter, &WaylandWindow::Impl::onPointerLeave,
	&WaylandWindow::Impl::onPointerMotion, &WaylandWindow::Impl::onPointerButton,
	&WaylandWindow::Impl::onPointerAxis };
const wl_touch_listener WaylandWindow::Impl::touchListener = {
	&WaylandWindow::Impl::onTouchDown, &WaylandWindow::Impl::onTouchUp,
	&WaylandWindow::Impl::onTouchMotion, &WaylandWindow::Impl::onTouchFrame,
	&WaylandWindow::Impl::onTouchCancel, nullptr, nullptr };
const wl_data_source_listener WaylandWindow::Impl::dataSourceListener = {
	&WaylandWindow::Impl::onDataSourceTarget, &WaylandWindow::Impl::onDataSourceSend,
	&WaylandWindow::Impl::onDataSourceCancelled, &WaylandWindow::Impl::onDataSourceDropPerformed,
	&WaylandWindow::Impl::onDataSourceFinished, &WaylandWindow::Impl::onDataSourceAction };
const wl_data_device_listener WaylandWindow::Impl::dataDeviceListener = {
	&WaylandWindow::Impl::onDataOffer, &WaylandWindow::Impl::onDataEnter,
	&WaylandWindow::Impl::onDataLeave, &WaylandWindow::Impl::onDataMotion,
	&WaylandWindow::Impl::onDataDrop, &WaylandWindow::Impl::onDataSelection };
const wl_data_offer_listener WaylandWindow::Impl::offerListener = {
	&WaylandWindow::Impl::onOfferMime, nullptr, nullptr };
const wl_data_source_listener WaylandWindow::Impl::selectionSourceListener = {
	nullptr, &WaylandWindow::Impl::onSelectionSourceSend,
	&WaylandWindow::Impl::onSelectionSourceCancelled, nullptr, nullptr, nullptr };
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
const zwp_text_input_v3_listener WaylandWindow::Impl::textInputListener = {
	&WaylandWindow::Impl::onTextInputEnter, &WaylandWindow::Impl::onTextInputLeave,
	&WaylandWindow::Impl::onTextInputPreedit, &WaylandWindow::Impl::onTextInputCommit,
	&WaylandWindow::Impl::onTextInputDelete, &WaylandWindow::Impl::onTextInputDone };
#endif

void WaylandWindow::Impl::onRegistryGlobal(void* data, wl_registry* registry, std::uint32_t name,
					   const char* interface, std::uint32_t version)
{
	Impl* self = from(data);
	if (std::strcmp(interface, wl_compositor_interface.name) == 0) {
		self->compositor = static_cast<wl_compositor*>(wl_registry_bind(
			registry, name, &wl_compositor_interface, version < 4 ? version : 4));
	} else if (std::strcmp(interface, wl_shm_interface.name) == 0) {
		self->shm = static_cast<wl_shm*>(wl_registry_bind(registry, name, &wl_shm_interface, 1));
	} else if (std::strcmp(interface, wl_seat_interface.name) == 0) {
		self->seat = static_cast<wl_seat*>(wl_registry_bind(
			registry, name, &wl_seat_interface, version < 5 ? version : 5));
		wl_seat_add_listener(self->seat, &seatListener, self);
	} else if (std::strcmp(interface, xdg_wm_base_interface.name) == 0) {
		// Version 1: ping, toplevel configure and close are all this backend uses, and binding
		// higher would promise callbacks it does not handle.
		self->wmBase = static_cast<xdg_wm_base*>(
			wl_registry_bind(registry, name, &xdg_wm_base_interface, 1));
		xdg_wm_base_add_listener(self->wmBase, &wmBaseListener, self);
	} else if (std::strcmp(interface, wl_data_device_manager_interface.name) == 0) {
		const std::uint32_t bindVersion = version < 3 ? version : 3;
		self->dataDeviceManager = static_cast<wl_data_device_manager*>(wl_registry_bind(
			registry, name, &wl_data_device_manager_interface, bindVersion));
		self->ensureDataDevice();
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	} else if (std::strcmp(interface, zwp_text_input_manager_v3_interface.name) == 0) {
		self->textInputManager = static_cast<zwp_text_input_manager_v3*>(
			wl_registry_bind(registry, name, &zwp_text_input_manager_v3_interface, 1));
		self->ensureTextInput();
#endif
	} else if (std::strcmp(interface, wl_output_interface.name) == 0) {
		// Version 2 is where `scale` appears; a higher bind would promise name/description the
		// backend does not use.
		auto* output = static_cast<wl_output*>(
			wl_registry_bind(registry, name, &wl_output_interface, version < 2 ? version : 2));
		wl_output_add_listener(output, &outputListener, self);
		self->outputs.push_back(Output { output, 1 });
		if (self->activeOutput == nullptr) {
			self->activeOutput = output;
		}
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
	} else if (std::strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
		self->fractionalManager = static_cast<wp_fractional_scale_manager_v1*>(
			wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1));
#endif
	}
}

int WaylandWindow::Impl::outputScale(wl_output* output) const noexcept
{
	for (const Output& entry : outputs) {
		if (entry.object == output) {
			return entry.scale;
		}
	}
	return 1;
}

void WaylandWindow::Impl::applyScale(const WindowScale& next)
{
	if (state == nullptr) {
		return;
	}
	const WindowScale normalized = normaliseScale(next);
	if (normalized.device == state->scale.device) {
		return;
	}
	state->scale = normalized;
	Event event;
	event.kind = EventKind::Window;
	event.window.kind = WindowEventKind::ScaleChanged;
	event.window.scale = normalized;
	ready.push_back(event);
}

void WaylandWindow::Impl::applyOutputScale()
{
	if (state == nullptr || fractionalActive) {
		return;
	}
	int factor = 1;
	if (activeOutput != nullptr) {
		factor = outputScale(activeOutput);
	} else if (!outputs.empty()) {
		factor = outputs.front().scale;
	}
	applyScale(WindowScale { static_cast<float>(factor > 0 ? factor : 1), state->scale.text });
}

void WaylandWindow::Impl::onOutputScale(void* data, wl_output* output, std::int32_t factor)
{
	Impl* self = from(data);
	if (self == nullptr || factor <= 0) {
		return;
	}
	for (Output& entry : self->outputs) {
		if (entry.object == output) {
			entry.scale = factor;
			break;
		}
	}
	if (self->activeOutput == nullptr) {
		self->activeOutput = output;
	}
	if (output == self->activeOutput) {
		self->applyOutputScale();
	}
}

void WaylandWindow::Impl::onSurfaceEnter(void* data, wl_surface*, wl_output* output)
{
	Impl* self = from(data);
	if (self == nullptr || output == nullptr) {
		return;
	}
	self->activeOutput = output;
	self->applyOutputScale();
}

void WaylandWindow::Impl::onSurfaceLeave(void* data, wl_surface*, wl_output* output)
{
	Impl* self = from(data);
	if (self == nullptr || self->activeOutput != output) {
		return;
	}
	self->activeOutput = self->outputs.empty() ? nullptr : self->outputs.front().object;
	self->applyOutputScale();
}

#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
void WaylandWindow::Impl::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale)
{
	Impl* self = from(data);
	if (self == nullptr || self->state == nullptr || scale == 0) {
		return;
	}
	self->fractionalActive = true;
	self->applyScale(WindowScale { static_cast<float>(scale) / 120.0f,
				       self->state->scale.text });
}
#endif

void WaylandWindow::Impl::onRegistryRemove(void*, wl_registry*, std::uint32_t)
{
	// A global going away cannot be repaired in place; the host sees the connection fail instead.
}

void WaylandWindow::Impl::onPing(void*, xdg_wm_base* shell, std::uint32_t serial)
{
	// Not answering makes the compositor treat the client as unresponsive.
	xdg_wm_base_pong(shell, serial);
}

void WaylandWindow::Impl::onSurfaceConfigure(void* data, xdg_surface* surface,
					     std::uint32_t serial)
{
	// The acknowledge is what tells the compositor this configure was seen; without it no frame is
	// ever shown. The extent itself arrives through the toplevel's configure.
	xdg_surface_ack_configure(surface, serial);
	from(data)->applyConfigure(0, 0);
}

void WaylandWindow::Impl::onToplevelConfigure(void* data, xdg_toplevel*, std::int32_t width,
					      std::int32_t height, wl_array* states)
{
	Impl* self = from(data);
	bool fullscreen = false;
	if (states != nullptr) {
		const auto* values = static_cast<const std::uint32_t*>(states->data);
		const std::size_t count = states->size / sizeof(std::uint32_t);
		for (std::size_t index = 0; index < count; ++index) {
			if (values[index] == XDG_TOPLEVEL_STATE_FULLSCREEN) {
				fullscreen = true;
			}
		}
	}
	if (self->state != nullptr) {
		self->state->fullscreen = fullscreen;
	}
	self->applyConfigure(width, height);
}

void WaylandWindow::Impl::onToplevelClose(void* data, xdg_toplevel*)
{
	// The compositor asks; the host decides - the same contract as X11's WM_DELETE_WINDOW.
	Impl* self = from(data);
	if (self->state != nullptr) {
		self->state->quitRequested = true;
	}
	Event event;
	event.kind = EventKind::Quit;
	self->ready.push_back(event);
}
void WaylandWindow::Impl::onSeatCapabilities(void* data, wl_seat* seat, std::uint32_t capabilities)
{
	Impl* self = from(data);
	const bool wantsKeyboard = (capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0;
	const bool wantsPointer = (capabilities & WL_SEAT_CAPABILITY_POINTER) != 0;
	if (wantsKeyboard && self->keyboard == nullptr) {
		self->keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(self->keyboard, &keyboardListener, self);
	} else if (!wantsKeyboard && self->keyboard != nullptr) {
		wl_keyboard_destroy(self->keyboard);
		self->keyboard = nullptr;
	}
	if (wantsPointer && self->pointer == nullptr) {
		self->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(self->pointer, &pointerListener, self);
	} else if (!wantsPointer && self->pointer != nullptr) {
		wl_pointer_destroy(self->pointer);
		self->pointer = nullptr;
	}
	const bool wantsTouch = (capabilities & WL_SEAT_CAPABILITY_TOUCH) != 0;
	if (wantsTouch && self->touch == nullptr) {
		self->touch = wl_seat_get_touch(seat);
		wl_touch_add_listener(self->touch, &touchListener, self);
	} else if (!wantsTouch && self->touch != nullptr) {
		wl_touch_destroy(self->touch);
		self->touch = nullptr;
	}
	self->ensureDataDevice();
}

void WaylandWindow::Impl::onKeyboardKeymap(void* data, wl_keyboard*, std::uint32_t format,
					   std::int32_t fd, std::uint32_t size)
{
	Impl* self = from(data);
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0) {
		close(fd);
		return;
	}
	std::vector<char> keymap(static_cast<std::size_t>(size));
	std::size_t offset = 0;
	while (offset < keymap.size()) {
		const ssize_t count = read(fd, keymap.data() + offset, keymap.size() - offset);
		if (count > 0)
			offset += static_cast<std::size_t>(count);
		else if (count < 0 && errno == EINTR)
			continue;
		else
			break;
	}
	close(fd);
	if (offset == keymap.size())
		self->installKeymap(keymap.data(), keymap.size());
}

void WaylandWindow::Impl::onKeyboardEnter(void* data, wl_keyboard*, std::uint32_t serial,
					  wl_surface*, wl_array*)
{
	from(data)->lastInputSerial = serial;
}

void WaylandWindow::Impl::onKeyboardLeave(void*, wl_keyboard*, std::uint32_t, wl_surface*)
{
	// A leave is where a host releases held keys; the key releases follow on their own.
}

void WaylandWindow::Impl::onKeyboardKey(void* data, wl_keyboard*, std::uint32_t,
					std::uint32_t, std::uint32_t key, std::uint32_t keyState)
{
	// Wayland key codes are Linux evdev codes, which xkbcommon expects offset by 8.
	from(data)->handleKey(key, keyState == WL_KEYBOARD_KEY_STATE_PRESSED);
}

void WaylandWindow::Impl::onKeyboardModifiers(void* data, wl_keyboard*, std::uint32_t,
					      std::uint32_t depressed, std::uint32_t latched,
					      std::uint32_t locked, std::uint32_t group)
{
	Impl* self = from(data);
	if (self->xkbState != nullptr) {
		xkb_state_update_mask(self->xkbState, depressed, latched, locked, 0, 0, group);
	}
}

void WaylandWindow::Impl::onKeyboardRepeatInfo(void*, wl_keyboard*, std::int32_t,
					       std::int32_t)
{
	// The compositor reports its repeat rate and delay; `KeyEvent::repeat` comes from the
	// `wl_keyboard.key` state machine instead, so nothing has to be remembered here.
}
void WaylandWindow::Impl::onPointerEnter(void* data, wl_pointer*, std::uint32_t serial, wl_surface*,
					 wl_fixed_t x, wl_fixed_t y)
{
	Impl* self = from(data);
	self->lastInputSerial = serial;
	// `enter` already carries a position, and reporting it as a motion keeps a host from having to
	// special-case the first sample of a gesture.
	self->lastPointerX = wl_fixed_to_int(x);
	self->lastPointerY = wl_fixed_to_int(y);
	self->hasPointer = true;
}

void WaylandWindow::Impl::onPointerLeave(void* data, wl_pointer*, std::uint32_t, wl_surface*)
{
	Impl* self = from(data);
	self->hasPointer = false;
}

void WaylandWindow::Impl::onPointerMotion(void* data, wl_pointer*, std::uint32_t, wl_fixed_t x,
					  wl_fixed_t y)
{
	Impl* self = from(data);
	const int px = wl_fixed_to_int(x);
	const int py = wl_fixed_to_int(y);
	Event move;
	move.kind = EventKind::MouseMove;
	move.mouseMove.x = px;
	move.mouseMove.y = py;
	move.mouseMove.dx = self->hasPointer ? px - self->lastPointerX : 0;
	move.mouseMove.dy = self->hasPointer ? py - self->lastPointerY : 0;
	move.mouseMove.modifiers = modifiersFromXkb(self->xkbState);
	self->lastPointerX = px;
	self->lastPointerY = py;
	self->hasPointer = true;
	self->ready.push_back(move);
}

void WaylandWindow::Impl::onPointerButton(void* data, wl_pointer*, std::uint32_t serial,
					 std::uint32_t, std::uint32_t button, std::uint32_t buttonState)
{
	Impl* self = from(data);
	self->lastInputSerial = serial;
	self->handleButton(button, buttonState == WL_POINTER_BUTTON_STATE_PRESSED);
}

void WaylandWindow::Impl::onPointerAxis(void* data, wl_pointer*, std::uint32_t,
				       std::uint32_t axis, wl_fixed_t value)
{
	Impl* self = from(data);
	Event wheel;
	wheel.kind = EventKind::MouseWheel;
	wheel.mouseWheel.x = self->lastPointerX;
	wheel.mouseWheel.y = self->lastPointerY;
	// Wayland's axis values are 256ths of a notch, and a positive value scrolls *down*, which is
	// the opposite of Sepha's sign, so the negation is the conversion.
	const float notches = -static_cast<float>(wl_fixed_to_double(value));
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
		wheel.mouseWheel.deltaY = notches;
	} else {
		wheel.mouseWheel.deltaX = notches;
	}
	wheel.mouseWheel.modifiers = modifiersFromXkb(self->xkbState);
	self->ready.push_back(wheel);
}

void WaylandWindow::Impl::onTouchDown(void* data, wl_touch*, std::uint32_t serial, std::uint32_t,
				      wl_surface*, std::int32_t id, wl_fixed_t x, wl_fixed_t y)
{
	Impl* self = from(data);
	if (self == nullptr) {
		return;
	}
	self->lastInputSerial = serial;
	const std::uint32_t touchId = static_cast<std::uint32_t>(id);
	if (std::find(self->activeTouches.begin(), self->activeTouches.end(), touchId)
	    == self->activeTouches.end()) {
		self->activeTouches.push_back(touchId);
	}
	Event touch;
	touch.kind = EventKind::Touch;
	touch.touch.id = touchId;
	touch.touch.x = wl_fixed_to_int(x);
	touch.touch.y = wl_fixed_to_int(y);
	touch.touch.phase = TouchPhase::Began;
	touch.touch.modifiers = modifiersFromXkb(self->xkbState);
	self->ready.push_back(touch);
}

void WaylandWindow::Impl::onTouchUp(void* data, wl_touch*, std::uint32_t serial, std::uint32_t,
				    std::int32_t id)
{
	Impl* self = from(data);
	if (self == nullptr) {
		return;
	}
	self->lastInputSerial = serial;
	const std::uint32_t touchId = static_cast<std::uint32_t>(id);
	self->activeTouches.erase(
		std::remove(self->activeTouches.begin(), self->activeTouches.end(), touchId),
		self->activeTouches.end());
	Event touch;
	touch.kind = EventKind::Touch;
	touch.touch.id = touchId;
	touch.touch.phase = TouchPhase::Ended;
	touch.touch.modifiers = modifiersFromXkb(self->xkbState);
	self->ready.push_back(touch);
}

void WaylandWindow::Impl::onTouchMotion(void* data, wl_touch*, std::uint32_t, std::int32_t id,
					wl_fixed_t x, wl_fixed_t y)
{
	Impl* self = from(data);
	if (self == nullptr) {
		return;
	}
	Event touch;
	touch.kind = EventKind::Touch;
	touch.touch.id = static_cast<std::uint32_t>(id);
	touch.touch.x = wl_fixed_to_int(x);
	touch.touch.y = wl_fixed_to_int(y);
	touch.touch.phase = TouchPhase::Moved;
	touch.touch.modifiers = modifiersFromXkb(self->xkbState);
	self->ready.push_back(touch);
}

void WaylandWindow::Impl::onTouchFrame(void*, wl_touch*)
{
	// Each touch sample is already delivered as its own event; frame only groups them.
}

void WaylandWindow::Impl::onTouchCancel(void* data, wl_touch*)
{
	Impl* self = from(data);
	if (self == nullptr) {
		return;
	}
	for (const std::uint32_t id : self->activeTouches) {
		Event touch;
		touch.kind = EventKind::Touch;
		touch.touch.id = id;
		touch.touch.phase = TouchPhase::Cancelled;
		touch.touch.modifiers = modifiersFromXkb(self->xkbState);
		self->ready.push_back(touch);
	}
	if (self->activeTouches.empty()) {
		Event touch;
		touch.kind = EventKind::Touch;
		touch.touch.phase = TouchPhase::Cancelled;
		touch.touch.modifiers = modifiersFromXkb(self->xkbState);
		self->ready.push_back(touch);
	}
	self->activeTouches.clear();
}

void WaylandWindow::Impl::ensureDataDevice()
{
	if (dataDevice != nullptr || dataDeviceManager == nullptr || seat == nullptr)
		return;
	dataDevice = wl_data_device_manager_get_data_device(dataDeviceManager, seat);
	if (dataDevice != nullptr)
		wl_data_device_add_listener(dataDevice, &dataDeviceListener, this);
	ensureTextInput();
}

void WaylandWindow::Impl::ensureTextInput()
{
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	if (textInput != nullptr || textInputManager == nullptr || seat == nullptr)
		return;
	textInput = zwp_text_input_manager_v3_get_text_input(textInputManager, seat);
	if (textInput != nullptr)
		zwp_text_input_v3_add_listener(textInput, &textInputListener, this);
#endif
}

bool WaylandWindow::Impl::hasSelectionMime(std::string_view mime) const noexcept
{
	for (const std::string& entry : selectionMimes) {
		if (entry == mime)
			return true;
	}
	return false;
}

void WaylandWindow::Impl::onDataSourceTarget(void*, wl_data_source*, const char*)
{
}

void WaylandWindow::Impl::onDataSourceSend(void* data, wl_data_source*, const char* mimeType,
		std::int32_t fd)
{
	Impl* self = from(data);
	std::vector<std::uint8_t> bytes;
	if (mimeType != nullptr) {
		const std::string mime(mimeType);
		if (mime == "text/plain;charset=utf-8" || mime == "text/plain" || mime == "UTF8_STRING")
			bytes = self->dragPayload.bytes(ClipboardFormatText);
		else
			bytes = self->dragPayload.bytes(mime);
	}
	std::size_t offset = 0;
	while (offset < bytes.size()) {
		const ssize_t written = write(fd, bytes.data() + offset, bytes.size() - offset);
		if (written > 0)
			offset += static_cast<std::size_t>(written);
		else if (written < 0 && errno == EINTR)
			continue;
		else
			break;
	}
	close(fd);
}

void WaylandWindow::Impl::onDataSourceCancelled(void* data, wl_data_source* source)
{
	Impl* self = from(data);
	if (source != nullptr)
		wl_data_source_destroy(source);
	if (self->dataSource == source)
		self->dataSource = nullptr;
	self->dragging = false;
}

void WaylandWindow::Impl::onDataSourceDropPerformed(void*, wl_data_source*)
{
}

void WaylandWindow::Impl::onDataSourceFinished(void* data, wl_data_source* source)
{
	Impl* self = from(data);
	if (source != nullptr)
		wl_data_source_destroy(source);
	if (self->dataSource == source)
		self->dataSource = nullptr;
	self->dragging = false;
}

void WaylandWindow::Impl::onDataSourceAction(void*, wl_data_source*, std::uint32_t)
{
}

void WaylandWindow::Impl::onDataOffer(void* data, wl_data_device*, wl_data_offer* offer)
{
	Impl* self = from(data);
	// The offer is announced before `selection` (clipboard) or `enter` (drag) says what it is.
	// Keep it here with its MIME listener; the two consumers take or destroy it.
	if (self->pendingOffer != nullptr)
		wl_data_offer_destroy(self->pendingOffer);
	self->pendingOffer = offer;
	self->pendingMimes.clear();
	if (offer != nullptr)
		wl_data_offer_add_listener(offer, &offerListener, self);
}

void WaylandWindow::Impl::onOfferMime(void* data, wl_data_offer* offer, const char* mimeType)
{
	Impl* self = from(data);
	if (mimeType == nullptr || offer == nullptr)
		return;
	if (offer == self->pendingOffer)
		self->pendingMimes.emplace_back(mimeType);
	else if (offer == self->selectionOffer)
		self->selectionMimes.emplace_back(mimeType);
}

void WaylandWindow::Impl::onDataEnter(void* data, wl_data_device*, std::uint32_t, wl_surface*,
			wl_fixed_t, wl_fixed_t, wl_data_offer* offer)
{
	Impl* self = from(data);
	// Incoming drags stay unsupported (the drag-source path is `start_drag` / `beginNativeDrag`).
	if (self->pendingOffer != nullptr && self->pendingOffer == offer) {
		self->pendingOffer = nullptr;
		self->pendingMimes.clear();
	}
	if (offer != nullptr)
		wl_data_offer_destroy(offer);
}

void WaylandWindow::Impl::onDataSelection(void* data, wl_data_device*, wl_data_offer* offer)
{
	Impl* self = from(data);
	if (self->selectionOffer != nullptr && self->selectionOffer != offer)
		wl_data_offer_destroy(self->selectionOffer);
	self->selectionOffer = offer;
	self->selectionMimes.clear();
	if (offer != nullptr && offer == self->pendingOffer) {
		self->selectionMimes = self->pendingMimes;
		self->pendingOffer = nullptr;
		self->pendingMimes.clear();
	}
}

void WaylandWindow::Impl::onSelectionSourceSend(void* data, wl_data_source*, const char* mimeType,
			std::int32_t fd)
{
	Impl* self = from(data);
	writeClipboardFd(fd, clipboardBytesForMime(self->selectionPayload, mimeType));
}

void WaylandWindow::Impl::onSelectionSourceCancelled(void* data, wl_data_source* source)
{
	Impl* self = from(data);
	if (source != nullptr)
		wl_data_source_destroy(source);
	if (self->selectionSource == source)
		self->selectionSource = nullptr;
}

#if defined(MH_SEPHA_HAS_TEXT_INPUT)
void WaylandWindow::Impl::onTextInputEnter(void* data, zwp_text_input_v3*, wl_surface*)
{
	Impl* self = from(data);
	if (self->textInput != nullptr && self->state != nullptr && self->state->textInputEnabled) {
		zwp_text_input_v3_enable(self->textInput);
		zwp_text_input_v3_commit(self->textInput);
	}
}

void WaylandWindow::Impl::onTextInputLeave(void* data, zwp_text_input_v3*, wl_surface*)
{
	Impl* self = from(data);
	self->pendingPreedit.clear();
	self->pendingCommit.clear();
	self->pendingPreeditCursor = -1;
	// A leave ends an in-progress composition: an empty pre-edit is the cancel event.
	if (self->preeditActive) {
		self->preeditActive = false;
		self->queuePreedit({}, -1);
	}
}

void WaylandWindow::Impl::onTextInputPreedit(void* data, zwp_text_input_v3*, const char* text,
		std::int32_t cursorBegin, std::int32_t cursorEnd)
{
	Impl* self = from(data);
	self->pendingPreedit = text != nullptr ? text : "";
	self->pendingPreeditCursor = cursorEnd >= 0 ? cursorEnd : cursorBegin;
}

void WaylandWindow::Impl::onTextInputCommit(void* data, zwp_text_input_v3*, const char* text)
{
	Impl* self = from(data);
	self->pendingCommit = text != nullptr ? text : "";
}

void WaylandWindow::Impl::onTextInputDelete(void*, zwp_text_input_v3*, std::uint32_t, std::uint32_t)
{
	// `delete_surrounding_text` asks the text widget to erase around the caret; the widget model
	// owns that edit and there is no event kind for it in the window contract.
}

void WaylandWindow::Impl::onTextInputDone(void* data, zwp_text_input_v3*, std::uint32_t)
{
	Impl* self = from(data);
	// The protocol double-buffers state: `done` is where the pre-edit and commit collected above
	// become visible.
	if (!self->pendingCommit.empty()) {
		if (self->preeditActive) {
			self->preeditActive = false;
			self->queuePreedit({}, -1);
		}
		self->queueText(self->pendingCommit);
		self->pendingCommit.clear();
		self->pendingPreedit.clear();
		self->pendingPreeditCursor = -1;
		return;
	}
	if (self->pendingPreedit.empty()) {
		if (self->preeditActive) {
			self->preeditActive = false;
			self->queuePreedit({}, -1);
		}
		return;
	}
	self->preeditActive = true;
	self->queuePreedit(self->pendingPreedit, self->pendingPreeditCursor);
}
#endif

void WaylandWindow::Impl::onDataLeave(void*, wl_data_device*)
{
}

void WaylandWindow::Impl::onDataMotion(void*, wl_data_device*, std::uint32_t, wl_fixed_t, wl_fixed_t)
{
}

void WaylandWindow::Impl::onDataDrop(void*, wl_data_device*)
{
}

void WaylandWindow::Impl::applyConfigure(int32_t width, int32_t height)
{
	// A zero extent means "pick one yourself"; the descriptor's hint is what this client picks.
	if (width > 0 && height > 0 && state != nullptr) {
		state->size = Extent { width, height };
	}
	if (eglWindow != nullptr && state != nullptr) {
		wl_egl_window_resize(eglWindow, state->size.width, state->size.height, 0, 0);
	}
	const bool first = !configured;
	configured = true;
	if (state == nullptr) {
		return;
	}
	state->visible = true;
	Event event;
	event.kind = EventKind::Window;
	event.window.kind = WindowEventKind::Resized;
	event.window.size = state->size;
	ready.push_back(event);
	(void)first;
}

void WaylandWindow::Impl::handleKey(std::uint32_t key, bool pressed)
{
	// Wayland key codes are Linux evdev codes, which xkbcommon expects offset by 8.
	const xkb_keycode_t code = static_cast<xkb_keycode_t>(key + 8);
	const bool repeated = pressed && lastWasPress && lastKey == key;
	lastKey = key;
	lastWasPress = pressed;

	// xkbcommon produces X11 keysyms, so the table the two X11 backends share applies unchanged.
	const xkb_keysym_t keysym = xkbState != nullptr ? xkb_state_key_get_one_sym(xkbState, code) : 0;
	const x11::X11KeyTranslation translated =
		x11::translateKeysym(static_cast<std::uint32_t>(keysym));
	const KeyModifiers modifiers = modifiersFromXkb(xkbState);

	Event keyEvent;
	keyEvent.kind = EventKind::Key;
	keyEvent.key.code = translated.code;
	keyEvent.key.scancode = scancodeFromEvdev(key);
	keyEvent.key.character = translated.character;
	keyEvent.key.modifiers = modifiers;
	keyEvent.key.pressed = pressed;
	keyEvent.key.repeat = repeated;
	ready.push_back(keyEvent);

	if (!pressed || state == nullptr || !state->textInputEnabled
	    || x11::chordConsumesText(modifiers) || xkbState == nullptr) {
		return;
	}
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	// With `zwp_text_input_v3` bound the compositor's input method delivers the text through
	// `commit_string`; emitting the xkb characters as well would type everything twice.
	if (textInput != nullptr)
		return;
#endif
	// The compositor's keymap is what turns a code into text, so xkbcommon is asked directly: that
	// is what makes a non-Latin layout, a dead key or a compose sequence type correctly.
	char utf8[maxTextBytes] = {};
	const int length = xkb_state_key_get_utf8(xkbState, code, utf8, sizeof(utf8));
	if (length <= 0) {
		return;
	}
	TextEvent text;
	text.length = static_cast<std::uint8_t>(length < int(maxTextBytes) ? length : int(maxTextBytes));
	std::memcpy(text.text, utf8, text.length);
	Event textEvent;
	textEvent.kind = EventKind::Text;
	textEvent.text = text;
	ready.push_back(textEvent);
}

void WaylandWindow::Impl::queuePreedit(std::string_view text, std::int32_t caret)
{
	Event event;
	event.kind = EventKind::TextEditing;
	std::size_t length = text.size();
	if (length > maxTextBytes) {
		length = maxTextBytes;
		// Never cut a UTF-8 sequence in half.
		while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xc0u) == 0x80u)
			--length;
	}
	if (length > 0)
		std::memcpy(event.textEditing.text, text.data(), length);
	event.textEditing.length = static_cast<std::uint8_t>(length);
	event.textEditing.cursor = caret;
	ready.push_back(event);
}

void WaylandWindow::Impl::queueText(std::string_view utf8)
{
	std::size_t offset = 0;
	while (offset < utf8.size()) {
		const unsigned char lead = static_cast<unsigned char>(utf8[offset]);
		std::size_t length = 1;
		if ((lead & 0x80u) == 0)
			length = 1;
		else if ((lead & 0xE0u) == 0xC0u)
			length = 2;
		else if ((lead & 0xF0u) == 0xE0u)
			length = 3;
		else if ((lead & 0xF8u) == 0xF0u)
			length = 4;
		if (offset + length > utf8.size())
			length = utf8.size() - offset;
		if (length > maxTextBytes)
			length = maxTextBytes;
		Event event;
		event.kind = EventKind::Text;
		std::memcpy(event.text.text, utf8.data() + offset, length);
		event.text.text[length] = '\0';
		event.text.length = static_cast<std::uint8_t>(length);
		ready.push_back(event);
		offset += length;
	}
}

void WaylandWindow::Impl::handleButton(std::uint32_t button, bool pressed)
{
	Event click;
	click.kind = EventKind::MouseButton;
	click.mouseButton.x = lastPointerX;
	click.mouseButton.y = lastPointerY;
	// Wayland numbers buttons the same way Linux evdev does: 0x110 is the left one.
	switch (button) {
		case 0x111: click.mouseButton.button = MouseButton::Right; break;
		case 0x112: click.mouseButton.button = MouseButton::Middle; break;
		case 0x113: click.mouseButton.button = MouseButton::Extra1; break;
		case 0x114: click.mouseButton.button = MouseButton::Extra2; break;
		default: click.mouseButton.button = MouseButton::Left; break;
	}
	click.mouseButton.pressed = pressed;
	click.mouseButton.clicks = 1;
	click.mouseButton.modifiers = modifiersFromXkb(xkbState);
	ready.push_back(click);
}

void WaylandWindow::Impl::installKeymap(const char* data, std::size_t size)
{
	if (data == nullptr || size == 0) {
		return;
	}
	if (xkbContext == nullptr) {
		xkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	}
	if (xkbContext == nullptr) {
		return;
	}
	// The compositor's keymap is NUL-terminated text; the mapped region is not guaranteed to be.
	const std::string text(data, std::strlen(data));
	xkb_keymap* keymap = xkb_keymap_new_from_string(xkbContext, text.c_str(),
					XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (keymap == nullptr) {
		return;
	}
	xkb_state* state = xkb_state_new(keymap);
	if (state == nullptr) {
		xkb_keymap_unref(keymap);
		return;
	}
	if (xkbState != nullptr) {
		xkb_state_unref(xkbState);
	}
	if (xkbKeymap != nullptr) {
		xkb_keymap_unref(xkbKeymap);
	}
	xkbKeymap = keymap;
	xkbState = state;
}
WaylandWindow::WaylandWindow(const WindowDescriptor& descriptor)
	: impl_(std::make_unique<Impl>()), state_(windowStateFrom(descriptor))
{
	impl_->state = &state_;
	impl_->display = wl_display_connect(nullptr);
	if (impl_->display == nullptr) {
		throw std::runtime_error(
			"Sph::WaylandWindow: no compositor is reachable (is WAYLAND_DISPLAY set?)");
	}
	impl_->registry = wl_display_get_registry(impl_->display);
	wl_registry_add_listener(impl_->registry, &Impl::registryListener, impl_.get());
	// One roundtrip discovers the globals, a second receives the first configure.
	wl_display_roundtrip(impl_->display);
	if (impl_->compositor == nullptr || impl_->wmBase == nullptr) {
		throw std::runtime_error(
			"Sph::WaylandWindow: the compositor offers no wl_compositor and/or xdg_wm_base");
	}

	impl_->surface = wl_compositor_create_surface(impl_->compositor);
	wl_surface_add_listener(impl_->surface, &Impl::surfaceEnterListener, impl_.get());
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
	if (impl_->fractionalManager != nullptr) {
		impl_->fractionalScale = wp_fractional_scale_manager_v1_get_fractional_scale(
			impl_->fractionalManager, impl_->surface);
		if (impl_->fractionalScale != nullptr) {
			wp_fractional_scale_v1_add_listener(impl_->fractionalScale,
							   &Impl::fractionalScaleListener,
							   impl_.get());
		}
	}
#endif
	impl_->xdgSurface = xdg_wm_base_get_xdg_surface(impl_->wmBase, impl_->surface);
	xdg_surface_add_listener(impl_->xdgSurface, &Impl::surfaceListener, impl_.get());
	impl_->toplevel = xdg_surface_get_toplevel(impl_->xdgSurface);
	xdg_toplevel_add_listener(impl_->toplevel, &Impl::toplevelListener, impl_.get());
	setTitle(descriptor.title);

	// The descriptor's size is a hint: the compositor may hand back anything, and the configure
	// callback is where the real extent arrives.
	const int width = state_.size.width > 0 ? state_.size.width : 1280;
	const int height = state_.size.height > 0 ? state_.size.height : 720;
	impl_->eglWindow = wl_egl_window_create(impl_->surface, width, height);
	if (impl_->eglWindow == nullptr) {
		throw std::runtime_error("Sph::WaylandWindow: wl_egl_window_create failed");
	}
	if (!descriptor.resizable) {
		xdg_toplevel_set_min_size(impl_->toplevel, width, height);
		xdg_toplevel_set_max_size(impl_->toplevel, width, height);
	}
	wl_surface_commit(impl_->surface);
	wl_display_roundtrip(impl_->display);
	if (state_.fullscreen) {
		setFullscreen(true);
	}
}

WaylandWindow::~WaylandWindow()
{
	if (impl_ == nullptr) {
		return;
	}
	if (impl_->eglWindow != nullptr) {
		wl_egl_window_destroy(impl_->eglWindow);
	}
	if (impl_->toplevel != nullptr) {
		xdg_toplevel_destroy(impl_->toplevel);
	}
	if (impl_->xdgSurface != nullptr) {
		xdg_surface_destroy(impl_->xdgSurface);
	}
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
	if (impl_->fractionalScale != nullptr) {
		wp_fractional_scale_v1_destroy(impl_->fractionalScale);
		impl_->fractionalScale = nullptr;
	}
#endif
	if (impl_->surface != nullptr) {
		wl_surface_destroy(impl_->surface);
	}
	if (impl_->keyboard != nullptr) {
		wl_keyboard_destroy(impl_->keyboard);
	}
	if (impl_->pointer != nullptr) {
		wl_pointer_destroy(impl_->pointer);
	}
	if (impl_->touch != nullptr) {
		wl_touch_destroy(impl_->touch);
	}
	if (impl_->dataSource != nullptr) {
		wl_data_source_destroy(impl_->dataSource);
	}
	if (impl_->dataDevice != nullptr) {
		wl_data_device_release(impl_->dataDevice);
	}
	if (impl_->seat != nullptr) {
		wl_seat_destroy(impl_->seat);
	}
	if (impl_->dataDeviceManager != nullptr) {
		wl_data_device_manager_destroy(impl_->dataDeviceManager);
	}
	if (impl_->wmBase != nullptr) {
		xdg_wm_base_destroy(impl_->wmBase);
	}
	if (impl_->shm != nullptr) {
		wl_shm_destroy(impl_->shm);
	}
	if (impl_->compositor != nullptr) {
		wl_compositor_destroy(impl_->compositor);
	}
#if defined(MH_SEPHA_HAS_FRACTIONAL_SCALE)
	if (impl_->fractionalManager != nullptr) {
		wp_fractional_scale_manager_v1_destroy(impl_->fractionalManager);
	}
#endif
	for (const auto& output : impl_->outputs) {
		if (output.object != nullptr) {
			wl_output_destroy(output.object);
		}
	}
	if (impl_->registry != nullptr) {
		wl_registry_destroy(impl_->registry);
	}
	if (impl_->xkbState != nullptr) {
		xkb_state_unref(impl_->xkbState);
	}
	if (impl_->xkbKeymap != nullptr) {
		xkb_keymap_unref(impl_->xkbKeymap);
	}
	if (impl_->xkbContext != nullptr) {
		xkb_context_unref(impl_->xkbContext);
	}
	if (impl_->display != nullptr) {
		wl_display_flush(impl_->display);
		wl_display_disconnect(impl_->display);
	}
}

const char* WaylandWindow::backendName() const noexcept { return "wayland"; }
Kld::WindowSystem WaylandWindow::system() const noexcept { return Kld::WindowSystem::Wayland; }
bool WaylandWindow::isValid() const noexcept { return impl_ != nullptr && impl_->configured; }

Kld::SystemWindowInfo WaylandWindow::nativeWindowInfo() const
{
	Kld::SystemWindowInfo info;
	if (!isValid()) {
		info.unsupportedReason = "the compositor has not configured the surface yet";
		return info;
	}
	info.system = Kld::WindowSystem::Wayland;
	info.display = impl_->display;
	info.window = impl_->surface;
	// EGL on Wayland wants the wl_egl_window wrapper around the surface, and Vulkan wants the
	// surface itself - which is why the descriptor carries both.
	info.eglWindow = impl_->eglWindow;
	return info;
}
Extent WaylandWindow::clientSize() const
{
	return state_.size;
}

WindowScale WaylandWindow::scale() const
{
	return state_.scale;
}

void WaylandWindow::resize(const Extent& size)
{
	state_.size = size;
	if (impl_ == nullptr) {
		return;
	}
	// A client cannot resize itself on Wayland; it states a size range and the compositor decides.
	if (impl_->toplevel != nullptr) {
		xdg_toplevel_set_min_size(impl_->toplevel, size.width, size.height);
		xdg_toplevel_set_max_size(impl_->toplevel, size.width, size.height);
	}
	if (impl_->eglWindow != nullptr) {
		wl_egl_window_resize(impl_->eglWindow, size.width, size.height, 0, 0);
	}
}

Position WaylandWindow::position() const
{
	// A Wayland client is never told where its surface is: that is the compositor's business.
	return Position { 0, 0 };
}

void WaylandWindow::move(const Position& position)
{
	state_.position = position;
}

void WaylandWindow::setTitle(std::string_view title)
{
	state_.title.assign(title);
	if (impl_ != nullptr && impl_->toplevel != nullptr) {
		xdg_toplevel_set_title(impl_->toplevel, state_.title.c_str());
	}
}

void WaylandWindow::show()
{
	state_.visible = true;
	if (impl_ != nullptr && impl_->surface != nullptr) {
		// Committing is what asks the compositor to map the surface; the renderer's first buffer is
		// what actually puts pixels in it.
		wl_surface_commit(impl_->surface);
		wl_display_flush(impl_->display);
	}
}

void WaylandWindow::hide()
{
	state_.visible = false;
	if (impl_ != nullptr && impl_->surface != nullptr) {
		// A null buffer plus a commit is the protocol's way to unmap a surface.
		wl_surface_attach(impl_->surface, nullptr, 0, 0);
		wl_surface_commit(impl_->surface);
		wl_display_flush(impl_->display);
	}
}

bool WaylandWindow::isVisible() const { return state_.visible; }

void WaylandWindow::setFullscreen(bool fullscreen)
{
	state_.fullscreen = fullscreen;
	if (impl_ == nullptr || impl_->toplevel == nullptr) {
		return;
	}
	if (fullscreen) {
		xdg_toplevel_set_fullscreen(impl_->toplevel, nullptr);
	} else {
		xdg_toplevel_unset_fullscreen(impl_->toplevel);
	}
}

bool WaylandWindow::isFullscreen() const { return state_.fullscreen; }

void WaylandWindow::setCursorVisible(bool visible)
{
	// The cursor is a surface the *client* sets through wl_pointer; this backend installs none, so
	// the compositor's own cursor stays. Recorded for the state's sake only.
	state_.cursorVisible = visible;
}

bool WaylandWindow::beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects)
{
	if (!isValid() || impl_->dragging || impl_->dataDevice == nullptr
			|| impl_->dataDeviceManager == nullptr || impl_->surface == nullptr)
		return false;
	impl_->dragPayload = payload;
	impl_->dataSource = wl_data_device_manager_create_data_source(impl_->dataDeviceManager);
	if (impl_->dataSource == nullptr)
		return false;
	wl_data_source_add_listener(impl_->dataSource, &Impl::dataSourceListener, impl_.get());
	for (const ClipboardPayload::Entry& entry : payload.entries) {
		const std::string mime = entry.format == ClipboardFormatText
			? "text/plain;charset=utf-8" : entry.format;
		wl_data_source_offer(impl_->dataSource, mime.c_str());
	}
	if (wl_proxy_get_version(reinterpret_cast<wl_proxy*>(impl_->dataSource)) >= 3) {
		std::uint32_t actions = 0;
		if ((allowedEffects & 1u) != 0)
			actions |= WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
		if ((allowedEffects & 2u) != 0)
			actions |= WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE;
		if (actions == 0)
			actions = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
		wl_data_source_set_actions(impl_->dataSource, actions);
	}
	impl_->dragging = true;
	wl_data_device_start_drag(impl_->dataDevice, impl_->dataSource, impl_->surface, nullptr,
			impl_->lastInputSerial);
	wl_display_flush(impl_->display);
	return true;
}

void WaylandWindow::setOwner(Window* owner)
{
	state_.owner = owner;
	if (!isValid() || impl_->toplevel == nullptr) {
		return;
	}
	auto* waylandOwner = dynamic_cast<WaylandWindow*>(owner);
	if (waylandOwner != nullptr && waylandOwner->impl_ != nullptr
			&& waylandOwner->impl_->toplevel != nullptr) {
		xdg_toplevel_set_parent(impl_->toplevel, waylandOwner->impl_->toplevel);
	} else {
		xdg_toplevel_set_parent(impl_->toplevel, nullptr);
	}
	wl_display_flush(impl_->display);
}

Window* WaylandWindow::owner() const
{
	return state_.owner;
}

void WaylandWindow::setModal(bool modal)
{
	state_.modal = modal;
}

bool WaylandWindow::isModal() const
{
	return state_.modal;
}

/// @brief The `Clipboard` adapter over `wl_data_device`: `set_selection` writes, the selection
///        offer (received through a pipe) reads.
class WaylandWindow::WaylandClipboard final : public Clipboard {
public:
	explicit WaylandClipboard(Impl* impl) : impl_(impl) {}

	ClipboardPayload read() override
	{
		ClipboardPayload payload;
		if (impl_ == nullptr || impl_->selectionOffer == nullptr || impl_->display == nullptr)
			return payload;
		// A fixed preference order: the richest representation the host knows.
		static constexpr const char* Requests[] = { "text/plain;charset=utf-8", "text/plain",
			"UTF8_STRING", "text/uri-list", "image/png" };
		for (const char* mime : Requests) {
			if (!impl_->hasSelectionMime(mime))
				continue;
			int fds[2] { -1, -1 };
			if (pipe(fds) != 0)
				break;
			wl_data_offer_receive(impl_->selectionOffer, mime, fds[1]);
			close(fds[1]);
			wl_display_flush(impl_->display);
			std::vector<std::uint8_t> bytes = readClipboardFd(impl_->display, fds[0]);
			if (bytes.empty())
				continue;
			const std::string name(mime);
			const std::string format = name == "text/plain;charset=utf-8" || name == "text/plain"
					|| name == "UTF8_STRING" ? std::string(ClipboardFormatText) : name;
			payload.setBytes(format, std::move(bytes));
			break;
		}
		return payload;
	}

	bool write(const ClipboardPayload& payload) override
	{
		if (impl_ == nullptr || impl_->dataDevice == nullptr || impl_->dataDeviceManager == nullptr)
			return false;
		if (impl_->selectionSource != nullptr) {
			wl_data_source_destroy(impl_->selectionSource);
			impl_->selectionSource = nullptr;
		}
		wl_data_source* source = wl_data_device_manager_create_data_source(impl_->dataDeviceManager);
		if (source == nullptr)
			return false;
		impl_->selectionSource = source;
		impl_->selectionPayload = payload;
		wl_data_source_add_listener(source, &Impl::selectionSourceListener, impl_);
		for (const ClipboardPayload::Entry& entry : payload.entries)
			wl_data_source_offer(source, mimeForFormat(entry.format).c_str());
		wl_data_device_set_selection(impl_->dataDevice, source, impl_->lastInputSerial);
		if (impl_->display != nullptr)
			wl_display_flush(impl_->display);
		return true;
	}

	void pump() override
	{
		if (impl_ != nullptr && impl_->display != nullptr) {
			wl_display_dispatch_pending(impl_->display);
			wl_display_flush(impl_->display);
		}
	}

private:
	Impl* impl_ = nullptr;
};

Clipboard* WaylandWindow::clipboard()
{
	if (impl_ == nullptr)
		return nullptr;
	if (!clipboard_)
		clipboard_ = std::make_unique<WaylandClipboard>(impl_.get());
	return clipboard_.get();
}

void WaylandWindow::setTextInputEnabled(bool enabled)
{
	state_.textInputEnabled = enabled;
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	if (impl_ != nullptr && impl_->textInput != nullptr) {
		if (enabled) {
			zwp_text_input_v3_enable(impl_->textInput);
			impl_->pendingPreedit.clear();
			impl_->pendingCommit.clear();
			impl_->preeditActive = false;
		} else {
			zwp_text_input_v3_disable(impl_->textInput);
			if (impl_->preeditActive) {
				impl_->preeditActive = false;
				impl_->queuePreedit({}, -1);
			}
		}
		zwp_text_input_v3_commit(impl_->textInput);
		if (impl_->display != nullptr)
			wl_display_flush(impl_->display);
	}
#endif
}

bool WaylandWindow::supportsTextComposition() const
{
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	return impl_ != nullptr && impl_->textInput != nullptr;
#else
	return false;
#endif
}

void WaylandWindow::setTextInputCursor(const TextInputCursor& cursor)
{
#if defined(MH_SEPHA_HAS_TEXT_INPUT)
	if (impl_ == nullptr || impl_->textInput == nullptr)
		return;
	const std::int32_t height = cursor.height > 0 ? cursor.height : 16;
	zwp_text_input_v3_set_cursor_rectangle(impl_->textInput, cursor.x, cursor.y, 1, height);
	zwp_text_input_v3_commit(impl_->textInput);
	if (impl_->display != nullptr)
		wl_display_flush(impl_->display);
#else
	(void)cursor;
#endif
}


void WaylandWindow::injectEvent(const Event& event)
{
	impl_->ready.push_back(event);
}

bool WaylandWindow::pollEvent(Event& event)
{
	if (impl_ == nullptr || impl_->display == nullptr) {
		return false;
	}
	if (impl_->ready.empty() && wl_display_dispatch_pending(impl_->display) < 0) {
		// The compositor went away: the only honest thing left is to report the window gone.
		state_.quitRequested = true;
		Event quit;
		quit.kind = EventKind::Quit;
		impl_->ready.push_back(quit);
	}
	if (impl_->ready.empty()) {
		return false;
	}
	event = impl_->ready.front();
	impl_->ready.pop_front();
	return true;
}

void WaylandWindow::waitForEvents(int timeoutMilliseconds)
{
	if (impl_ == nullptr || impl_->display == nullptr || !impl_->ready.empty()) {
		return;
	}
	// The documented Wayland read dance: dispatch what is queued, flush, then wait on the socket
	// with `prepare_read` held so another thread cannot steal the events.
	wl_display_dispatch_pending(impl_->display);
	wl_display_flush(impl_->display);
	pollfd descriptor {};
	descriptor.fd = wl_display_get_fd(impl_->display);
	descriptor.events = POLLIN;
	if (poll(&descriptor, 1, timeoutMilliseconds < 0 ? -1 : timeoutMilliseconds) <= 0) {
		return;
	}
	if (wl_display_prepare_read(impl_->display) == 0) {
		wl_display_read_events(impl_->display);
	} else {
		wl_display_cancel_read(impl_->display);
	}
	wl_display_dispatch_pending(impl_->display);
}

void WaylandWindow::requestClose()
{
	if (impl_ == nullptr) {
		return;
	}
	// The application-side close: no protocol request asks a compositor to close a window, so this
	// is the same Quit the compositor's own `xdg_toplevel.close` produces.
	state_.quitRequested = true;
	Event event;
	event.kind = EventKind::Quit;
	impl_->ready.push_back(event);
}

}
