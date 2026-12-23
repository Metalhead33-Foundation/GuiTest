#ifndef LTETEXTMEASURECACHE_HPP
#define LTETEXTMEASURECACHE_HPP
/**
 * @file LteTextMeasureCache.hpp
 * @brief The host's text-measure callback and a bounded cache in front of it.
 *
 * @section lte_text_measure_cache_callback The callback
 *
 * Measuring is the *host's* business, for the same reason painting is: a widget does not own a
 * font, and it must measure with exactly the face and size the painter will draw with or the box
 * it reserves is a guess. A widget that needs to fit text into a box - a column that must
 * ellipsize, a label that would like to size itself - asks the host through
 * @ref Lotte::Gui::TextMeasurer, and a host that has no fonts (a test) simply does not install one.
 *
 * @section lte_text_measure_cache_cache Why a cache
 *
 * A layout pass asks every measurable child for its preferred size, and a label's preferred size is
 * a call into the host's text layout. Doing that per frame for captions that did not change is the
 * same measurement repeated, so @ref Lotte::Gui::TextMeasureCache wraps a
 * @ref Lotte::Gui::TextMeasurer and remembers its answers.
 *
 * The cache key is the text and the attributes that can change its metrics - family name, pixel
 * size, effective weight and italic. Colour, underline and strikethrough are deliberately not part
 * of the key: they do not change how much room a line takes, so a theme that recolours a caption
 * must not invalidate its measurement.
 *
 * Eviction is by insertion order and bounded, so a cache cannot grow with the captions a game
 * generates; a capacity of zero turns caching off and forwards every call. A host installs
 * `cache.measurer()` where it used to install its own callback
 * (`Label::setTextMeasurer()`, `TextInput::setTextMeasurer()`), and the cache must outlive the
 * callback it hands out.
 *
 * @section lte_text_measure_cache_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | metrics input | `Text::TextAttributes` | a second style struct |
 * | key identity | `TextAttributes::effectiveWeight()` | re-resolving the bold flag here |
 * | the seam | the `TextMeasurer` alias that used to live in `LteLabel.hpp` | a second callback type |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>

namespace Lotte {
namespace Gui {

/**
 * @brief Callback that measures a line of text without painting it.
 * @param text UTF-8 source text.
 * @param attributes Styling the text would be laid out with.
 * @return Width and height the text occupies, in the same pixels the painter draws in.
 */
using TextMeasurer = std::function<glm::fvec2(const std::string&, const Text::TextAttributes&)>;

/**
 * @brief Remembers what a @ref TextMeasurer answered for a given text and style.
 */
class MH_LOTTE_API TextMeasureCache {
public:
	/**
	 * @brief Wraps @p measurer with a cache of @p capacity entries.
	 * @param measurer The host's measurement; empty answers zero.
	 * @param capacity Maximum number of remembered answers; zero disables caching.
	 */
	explicit TextMeasureCache(TextMeasurer measurer = {}, std::size_t capacity = 256);

	/**
	 * @brief Measures @p text, answering from the cache when the key is present.
	 * @param text UTF-8 source text.
	 * @param attributes Styling whose family, size, effective weight and italic form the key.
	 * @return The measured size; `{0, 0}` when no measurer was installed.
	 */
	glm::fvec2 measure(const std::string& text, const Text::TextAttributes& attributes);

	/**
	 * @brief A @ref TextMeasurer bound to this cache.
	 * @return A callable forwarding to @ref measure; the cache must outlive it.
	 */
	TextMeasurer measurer();

	/** @brief Forgets every entry and resets the hit/miss counters. */
	void clear() noexcept;
	/** @brief Changes the bound and trims the oldest entries when it shrank. */
	void setCapacity(std::size_t capacity);
	/** @brief Current bound on remembered entries. */
	std::size_t capacity() const noexcept { return capacity_; }
	/** @brief Number of remembered entries. */
	std::size_t size() const noexcept { return entries_.size(); }
	/** @brief Calls answered from the cache since construction or @ref clear. */
	std::size_t hits() const noexcept { return hitCount_; }
	/** @brief Calls that reached the wrapped measurer since construction or @ref clear. */
	std::size_t misses() const noexcept { return missCount_; }

private:
	/** @brief Everything that can change how much room a line of text takes. */
	struct Key {
		/** @brief UTF-8 source text. */
		std::string text;
		/** @brief Font family name. */
		std::string family;
		/** @brief Pixel size. */
		float size = 0.0f;
		/** @brief Effective weight, after the legacy bold flag is folded in. */
		std::uint16_t weight = 0;
		/** @brief Italic request. */
		bool italic = false;

		/** @brief Compares every key field. */
		bool operator==(const Key&) const = default;
	};
	/** @brief Hashes a @ref Key. */
	struct KeyHash {
		/** @brief Combined hash of the text and the numeric style fields. */
		std::size_t operator()(const Key& key) const noexcept;
	};

	/** @brief The wrapped measurement. */
	TextMeasurer source;
	/** @brief Remembered answers by key. */
	std::unordered_map<Key, glm::fvec2, KeyHash> entries_;
	/** @brief Keys in insertion order, oldest first, for bounded eviction. */
	std::deque<Key> order_;
	/** @brief Maximum entries; zero disables caching. */
	std::size_t capacity_ = 256;
	/** @brief Calls answered from the cache. */
	std::size_t hitCount_ = 0;
	/** @brief Calls that reached @ref source. */
	std::size_t missCount_ = 0;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETEXTMEASURECACHE_HPP
