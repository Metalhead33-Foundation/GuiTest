#ifndef SPHTEXTCOMPOSE_HPP
#define SPHTEXTCOMPOSE_HPP
/**
 * @file SphTextCompose.hpp
 * @brief Dead-key and compose-sequence handling shared by the X11 backends.
 *
 * Xlib gets a full XIM when the session offers one; the XCB backend does not link Xlib for
 * input, and a bare server such as Xvfb has no input-method server either. `xkbcommon-compose`
 * fills both gaps: it consumes the keysyms the keymap lookup already produced, keeps the
 * sequence in progress as a UTF-8 pre-edit, and yields the composed string on completion.
 * The backend emits the pre-edit as `TextEditingEvent` and the final string as `TextEvent`.
 *
 * The class is header-only and degrades to `available() == false` when xkbcommon is not part
 * of the build, so the rest of the backend compiles unchanged on every host.
 */
#include <Sepha/SphWindow.hpp>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#ifdef MH_SEPHA_HAS_XKBCOMMON
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>
#include <clocale>
#endif

namespace Sph {

/** @brief Result of feeding one keysym into the compose state machine. */
enum class ComposeStatus : std::uint8_t {
	Unavailable, /**< xkbcommon-compose is not compiled in or no table loaded. */
	Nothing,     /**< The key is not part of a sequence; the caller handles its text. */
	Composing,   /**< A sequence is in progress; @ref TextCompose::preedit has the pre-edit. */
	Composed,    /**< A sequence completed; @ref TextCompose::committed has the result. */
	Cancelled    /**< The sequence was cancelled; the caller should end the pre-edit. */
};

/** @brief Owns the xkbcommon compose context, table and state for one window. */
class TextCompose {
public:
	TextCompose() { initialise(); }
	~TextCompose() { destroy(); }
	TextCompose(const TextCompose&) = delete;
	TextCompose& operator=(const TextCompose&) = delete;
	TextCompose(TextCompose&&) = delete;
	TextCompose& operator=(TextCompose&&) = delete;

	/** @brief True when a compose table was loaded and sequencing can work. */
	bool available() const noexcept
	{
#ifdef MH_SEPHA_HAS_XKBCOMMON
		return state_ != nullptr;
#else
		return false;
#endif
	}

	/** @brief Current UTF-8 pre-edit while @ref ComposeStatus::Composing. */
	std::string_view preedit() const noexcept { return preedit_; }
	/** @brief UTF-8 result after @ref ComposeStatus::Composed. */
	std::string_view committed() const noexcept { return committed_; }

	/** @brief Drops any sequence in progress. */
	void reset() noexcept
	{
#ifdef MH_SEPHA_HAS_XKBCOMMON
		if (state_ != nullptr) {
			xkb_compose_state_reset(state_);
		}
#endif
		preedit_.clear();
		committed_.clear();
	}

	/**
	 * @brief Feeds one pressed keysym to the compose state machine.
	 * @param keysym X11/xkb keysym for the press.
	 * @return What the caller should do with the key.
	 */
	ComposeStatus feed(std::uint32_t keysym) noexcept
	{
#ifdef MH_SEPHA_HAS_XKBCOMMON
		if (state_ == nullptr) {
			return ComposeStatus::Unavailable;
		}
		committed_.clear();
		xkb_compose_state_feed(state_, static_cast<xkb_keysym_t>(keysym));
		const xkb_compose_status status = xkb_compose_state_get_status(state_);
		switch (status) {
			case XKB_COMPOSE_COMPOSING:
				appendPreedit(keysym);
				return ComposeStatus::Composing;
			case XKB_COMPOSE_COMPOSED: {
				char utf8[maxTextBytes * 4] = {};
				const int length = xkb_compose_state_get_utf8(state_, utf8,
									     sizeof(utf8));
				if (length > 0) {
					committed_.assign(utf8, static_cast<std::size_t>(length));
				}
				preedit_.clear();
				xkb_compose_state_reset(state_);
				return ComposeStatus::Composed;
			}
			case XKB_COMPOSE_CANCELLED:
				preedit_.clear();
				xkb_compose_state_reset(state_);
				return ComposeStatus::Cancelled;
			case XKB_COMPOSE_NOTHING:
			default:
				preedit_.clear();
				return ComposeStatus::Nothing;
		}
#else
		(void)keysym;
		return ComposeStatus::Unavailable;
#endif
	}

private:
#ifndef MH_SEPHA_HAS_XKBCOMMON
	void initialise() noexcept {}
	void destroy() noexcept {}
	void appendPreedit(std::uint32_t) noexcept {}
#else
	void initialise() noexcept
	{
		context_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
		if (context_ == nullptr) {
			return;
		}
		std::string locale;
		if (const char* current = std::setlocale(LC_CTYPE, nullptr);
		    current != nullptr && std::strcmp(current, "C") != 0
		    && std::strcmp(current, "POSIX") != 0) {
			locale = current;
		} else {
			for (const char* name : { "LC_ALL", "LC_CTYPE", "LANG" }) {
				if (const char* value = std::getenv(name); value != nullptr && *value != 0) {
					locale = value;
					break;
				}
			}
		}
		if (locale.empty()) {
			locale = "C";
		}
		table_ = xkb_compose_table_new_from_locale(context_, locale.c_str(),
							   XKB_COMPOSE_COMPILE_NO_FLAGS);
		if (table_ == nullptr && locale != "C") {
			table_ = xkb_compose_table_new_from_locale(context_, "C",
								   XKB_COMPOSE_COMPILE_NO_FLAGS);
		}
		if (table_ != nullptr) {
			state_ = xkb_compose_state_new(table_, XKB_COMPOSE_STATE_NO_FLAGS);
		}
	}

	void destroy() noexcept
	{
		if (state_ != nullptr) {
			xkb_compose_state_unref(state_);
			state_ = nullptr;
		}
		if (table_ != nullptr) {
			xkb_compose_table_unref(table_);
			table_ = nullptr;
		}
		if (context_ != nullptr) {
			xkb_context_unref(context_);
			context_ = nullptr;
		}
	}

	void appendPreedit(std::uint32_t keysym) noexcept
	{
		char utf8[8] = {};
		const int length = xkb_keysym_to_utf8(static_cast<xkb_keysym_t>(keysym), utf8,
						      sizeof(utf8));
		if (length > 0) {
			preedit_.append(utf8, static_cast<std::size_t>(length));
			return;
		}
		// A dead key has no direct UTF-8 mapping; show the spacing accent a user
		// recognises as the pending mark instead of dropping the pre-edit entirely.
		switch (keysym) {
			case XKB_KEY_dead_grave: preedit_ += "\x60"; break;
			case XKB_KEY_dead_acute: preedit_ += "\xC2\xB4"; break;
			case XKB_KEY_dead_circumflex: preedit_ += "^"; break;
			case XKB_KEY_dead_tilde: preedit_ += "~"; break;
			case XKB_KEY_dead_diaeresis: preedit_ += "\xC2\xA8"; break;
			case XKB_KEY_dead_macron: preedit_ += "\xC2\xAF"; break;
			case XKB_KEY_dead_breve: preedit_ += "\xCB\x98"; break;
			case XKB_KEY_dead_abovedot: preedit_ += "\xCB\x99"; break;
			case XKB_KEY_dead_abovering: preedit_ += "\xCB\x9A"; break;
			case XKB_KEY_dead_doubleacute: preedit_ += "\xCB\x9D"; break;
			case XKB_KEY_dead_caron: preedit_ += "\xCB\x87"; break;
			case XKB_KEY_dead_cedilla: preedit_ += "\xC2\xB8"; break;
			case XKB_KEY_dead_ogonek: preedit_ += "\xCB\x9B"; break;
			default: preedit_ += "\xE2\x97\x8C"; break; // U+25CC dotted circle
		}
	}

	xkb_context* context_ = nullptr;
	xkb_compose_table* table_ = nullptr;
	xkb_compose_state* state_ = nullptr;
#endif
	std::string preedit_;
	std::string committed_;
};

} // namespace Sph

#endif // SPHTEXTCOMPOSE_HPP
