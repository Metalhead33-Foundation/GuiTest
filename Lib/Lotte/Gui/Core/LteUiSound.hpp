#ifndef LTEUISOUND_HPP
#define LTEUISOUND_HPP
/**
 * @file LteUiSound.hpp
 * @brief Backend-neutral UI audio event routing over @ref Lotte::Gui::ThemeSoundRole.
 *
 * `Lib/Lotte` does not link an audio library. Widgets emit semantic cues
 * (`Hover`, `Click`, `Confirm`, `Cancel`, `Toggle`, `SliderTick`, `TabSwitch`,
 * `WindowOpen`, `WindowClose`, `Error`, `ItemPickup`, `ItemDrop`) through this
 * router, which resolves the cue identifier from the active @ref Lotte::Gui::Theme and
 * forwards the event to a host-installed @ref Lotte::Gui::UiSoundSink (for example
 * `Haruka` in `Sandbox` or a game).
 */

#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

class ErrorProvider;
class Widget;

/** @brief One semantic UI sound event emitted by @ref UiSoundRouter. */
struct UiSoundEvent {
	/** @brief Semantic role that triggered the cue. */
	ThemeSoundRole role = ThemeSoundRole::Click;
	/** @brief Cue identifier resolved from the active @ref Theme (may be empty). */
	std::string cueId;
	/** @brief Optional widget that originated the event. */
	const Widget* source = nullptr;
};

/** @brief Host callback receiving routed UI sound events. */
using UiSoundSink = std::function<void(const UiSoundEvent&)>;

/**
 * @brief Subscribes to widget signals and emits debounced @ref UiSoundEvent cues.
 *
 * Connection lifetimes are tracked per source pointer with `ScopedConnection` so
 * detaching a widget or destroying the router cleans up every hook cleanly.
 */
class MH_LOTTE_API UiSoundRouter {
public:
	UiSoundRouter();
	~UiSoundRouter();

	UiSoundRouter(const UiSoundRouter&) = delete;
	UiSoundRouter& operator=(const UiSoundRouter&) = delete;

	/** @brief Sets the theme consulted for cue identifiers (non-owning; may be null). */
	void setTheme(const Theme* theme) noexcept { activeTheme_ = theme; }
	/** @brief Active theme, or null. */
	const Theme* theme() const noexcept { return activeTheme_; }

	/** @brief Installs the host audio callback (empty disables delivery). */
	void setSink(UiSoundSink sink) { sink_ = std::move(sink); }

	/** @brief Mutes or unmutes all emitted sound events. */
	void setMuted(bool muted) noexcept { muted_ = muted; }
	/** @brief True when emission is currently muted. */
	bool isMuted() const noexcept { return muted_; }

	/** @brief Sets the per-role cooldown in seconds (`0` disables debouncing). */
	void setMinimumInterval(ThemeSoundRole role, float seconds) noexcept;
	/** @brief Returns the configured cooldown in seconds for @p role. */
	float minimumInterval(ThemeSoundRole role) const noexcept;

	/** @brief Advances internal role cooldown clocks. */
	void advance(float deltaSeconds) noexcept;

	/**
	 * @brief Emits @p role immediately if unmuted, past cooldown, and a sink is installed.
	 * @return `true` when delivered to the sink.
	 */
	bool emit(ThemeSoundRole role, const Widget* source = nullptr);

	/** @brief Recursively attaches sound hooks to @p widget and its visible/hidden children. */
	void attach(Widget& widget);
	/** @brief Attaches to an @ref ErrorProvider so new validation errors emit `Error`. */
	void attachErrorProvider(ErrorProvider& provider);
	/** @brief Disconnects every signal connection owned for @p source. */
	void detach(const void* source);
	/** @brief Disconnects all attached widgets and providers. */
	void clear();

	/** @brief Number of distinct source objects currently attached. */
	[[nodiscard]] std::size_t attachedCount() const noexcept { return connections_.size(); }

private:
	/** @brief Non-owning theme for cue lookup. */
	const Theme* activeTheme_ = nullptr;
	/** @brief Host audio sink. */
	UiSoundSink sink_;
	/** @brief Global mute flag. */
	bool muted_ = false;
	/** @brief Per-role minimum emission intervals in seconds. */
	std::array<float, static_cast<std::size_t>(ThemeSoundRole::Count)> minIntervals_ {};
	/** @brief Elapsed time since each role last emitted. */
	std::array<float, static_cast<std::size_t>(ThemeSoundRole::Count)> elapsed_ {};
	/** @brief Type-erased `ScopedConnection` lists keyed by source pointer. */
	std::unordered_map<const void*, std::vector<std::shared_ptr<void>>> connections_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEUISOUND_HPP
